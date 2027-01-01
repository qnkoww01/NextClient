#include "chat_anim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>

#include <goldsrc/cvar.h>
#include <goldsrc/engine/video.h>
#include <nitro_utils/platform.h>
#include <vgui/ISurfaceNext.h>

#include "main.h"
#include "say_text_line.h"
#include "hud/vgui_surface.h"

// windows.h turns the name into CreateFontA/W
#ifdef CreateFont
#undef CreateFont
#endif

namespace
{
    constexpr float kPopTime = 0.32f;    // seconds a new message takes to arrive
    constexpr float kFadeTime = 0.40f;   // seconds the oldest message takes to leave
    constexpr float kGlideSpeed = 16.0f; // how fast older lines move up
    constexpr int kLeft = 10;

#ifdef _WIN32
    using DrawFn = int(__fastcall*)(void* self, void* edx, float time);
#else
    using DrawFn = int (*)(void* self, float time);
#endif

    struct Line
    {
        double born{}; // 0: nothing to animate
        float y{};
        bool placed{};
    };

    Line g_lines[kSayTextMaxLines];
    double g_next_scroll = 0.0;
    double g_last_frame = 0.0;

    void* g_death_notice = nullptr;
    void* g_say_text = nullptr;
    void** g_patched_slot = nullptr;
    DrawFn g_stock_draw = nullptr;

    vgui2::HFont g_font = 0;
    int g_font_screen_height = 0;

    double Now()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    float CvarOr(const char* name, float fallback)
    {
        goldsrc::cvar_t* cvar = gEngfuncs.pfnGetCvarPointer(name);
        return cvar ? cvar->value : fallback;
    }

    bool Enabled()
    {
        return CvarOr("cyber_chat_anim", 1.0f) != 0.0f;
    }

    SayTextLine* SayTextLines()
    {
        return static_cast<SayTextLine*>(client()->g_sayTextLine);
    }

    vgui2::ISurface* Surface()
    {
        return hud::FindVguiSurface(*eng()).surface;
    }

    // An anti-aliased font sized for the resolution; 0 if the system cannot make one
    vgui2::HFont Font(vgui2::ISurface* surface)
    {
        int screen_height = static_cast<int>(eng()->vid->height);
        if (!g_font || g_font_screen_height != screen_height)
        {
            int tall = std::max(15, screen_height / 48);
            vgui2::HFont created = surface->CreateFont();
            int flags = vgui2::ISurface::FONTFLAG_ANTIALIAS | vgui2::ISurface::FONTFLAG_DROPSHADOW;
            if (!surface->AddGlyphSetToFont(created, "Verdana", tall, 700, 0, 0, flags, 0, 0))
            {
                return 0;
            }
            g_font = created;
            g_font_screen_height = screen_height;
        }
        return g_font;
    }

    // Goes a little past 1 and settles: the "pop"
    float EaseOutBack(float t)
    {
        constexpr float s = 1.4f;
        float u = t - 1.0f;
        return 1.0f + (s + 1.0f) * u * u * u + s * u * u;
    }

    void FillRounded(int x, int y, int width, int height, int radius, int r, int g, int b, int a)
    {
        if (a <= 0)
        {
            return;
        }

        for (int row = 0; row < radius; row++)
        {
            float dy = radius - row - 0.5f;
            int inset = static_cast<int>(radius - std::sqrt(radius * radius - dy * dy) + 0.5f);
            gEngfuncs.pfnFillRGBABlend(x + inset, y + row, width - inset * 2, 1, r, g, b, a);
            gEngfuncs.pfnFillRGBABlend(x + inset, y + height - 1 - row, width - inset * 2, 1, r, g, b, a);
        }
        gEngfuncs.pfnFillRGBABlend(x, y + radius, width, height - radius * 2, r, g, b, a);
    }

    // The printable characters of line.m_line[start, end)
    std::wstring Printable(const SayTextLine& line, int start, int end)
    {
        std::wstring text;
        for (int i = std::max(start, 0); i < end && i < kSayTextMaxChars && line.m_line[i]; i++)
        {
            if (line.m_line[i] >= L' ')
            {
                text += line.m_line[i];
            }
        }
        return text;
    }

    int TextWidth(vgui2::ISurface* surface, vgui2::HFont font, const std::wstring& text)
    {
        int width = 0;
        int height = 0;
        surface->GetTextSize(font, text.c_str(), width, height);
        return width;
    }

    // Calls draw(text, color) for every colored part of the line
    template<class TDraw>
    void ForEachPart(const SayTextLine& line, TDraw&& draw)
    {
        if (line.m_textRanges.Count() == 0)
        {
            draw(Printable(line, 0, kSayTextMaxChars), nullptr);
            return;
        }

        for (int i = 0; i < line.m_textRanges.Count(); i++)
        {
            const TextRange& range = line.m_textRanges[i];
            draw(Printable(line, range.start, range.end), range.color);
        }
    }

    void DrawLine(vgui2::ISurface* surface, vgui2::HFont font, const SayTextLine& line, int y, int row_height, float alpha)
    {
        int width = 0;
        ForEachPart(line, [&](const std::wstring& text, const float*) { width += TextWidth(surface, font, text); });
        if (width == 0)
        {
            return;
        }

        const int pad = row_height / 3;
        const int radius = std::max(3, row_height / 4);
        FillRounded(kLeft, y, width + pad * 2 + 4, row_height - 2, radius, 12, 14, 18, static_cast<int>(150 * alpha));

        // A stripe in the sender's team color
        if (line.m_teamColor && line.m_clientIndex > 0)
        {
            FillRounded(
                kLeft + 2, y + radius, 3, row_height - 2 - radius * 2, 1,
                static_cast<int>(line.m_teamColor[0] * 255), static_cast<int>(line.m_teamColor[1] * 255),
                static_cast<int>(line.m_teamColor[2] * 255), static_cast<int>(255 * alpha)
            );
        }

        int x = kLeft + pad + 4;
        const int text_y = y + (row_height - 2 - surface->GetFontTall(font)) / 2;
        surface->DrawSetTextFont(font);
        ForEachPart(line, [&](const std::wstring& text, const float* color) {
            if (text.empty())
            {
                return;
            }

            int r = 255, g = 180, b = 30;
            if (color)
            {
                r = static_cast<int>(color[0] * 255);
                g = static_cast<int>(color[1] * 255);
                b = static_cast<int>(color[2] * 255);
            }
            surface->DrawSetTextPos(x, text_y);
            surface->DrawSetTextColor(r, g, b, static_cast<int>(255 * alpha));
            surface->DrawPrintText(text.c_str(), static_cast<int>(text.size()));
            x += TextWidth(surface, font, text);
        });
        // Text is batched; send it before the next line's background goes on top
        surface->DrawFlushText();
    }

    // False when there is nothing to draw with
    bool DrawChat()
    {
        vgui2::ISurface* surface = Surface();
        vgui2::HFont font = surface ? Font(surface) : 0;
        SayTextLine* lines = SayTextLines();
        if (!font || !lines)
        {
            return false;
        }

        if (CvarOr("hud_saytext", 1.0f) == 0.0f)
        {
            return true;
        }

        const double now = Now();
        const float dt = static_cast<float>(std::clamp(now - g_last_frame, 0.0, 0.1));
        g_last_frame = now;

        // The stock drawing is what removes old messages, so it is up to us now
        const double lifetime = std::max(CvarOr("hud_saytext_time", 5.0f), 1.0f);
        g_next_scroll = std::min(g_next_scroll, now + lifetime);
        if (g_next_scroll <= now && lines[0].m_line[0])
        {
            g_next_scroll = now + lifetime;
            client()->ScrollTextUp.InvokeChained();
        }

        int count = 0;
        while (count < kSayTextMaxLines && lines[count].m_line[0])
        {
            count++;
        }

        const int screen_height = static_cast<int>(eng()->vid->height);
        const int row_height = surface->GetFontTall(font) + 8;
        // Spectators have a bar along the bottom
        const int bottom = screen_height - std::max(90, screen_height * (g_iUser1 ? 20 : 14) / 100);

        bool oldest = true; // lines[0] and its wrapped continuations
        for (int i = 0; i < count; i++)
        {
            if (i > 0 && lines[i].m_line[0] != L' ')
            {
                oldest = false;
            }

            Line& state = g_lines[i];
            const float target = static_cast<float>(bottom - (count - i) * row_height);
            if (!state.placed)
            {
                state.y = target;
                state.placed = true;
            }
            state.y += (target - state.y) * (1.0f - std::exp(-kGlideSpeed * dt));

            float alpha = 1.0f;
            float rise = 0.0f;
            const float age = state.born > 0.0 ? static_cast<float>(now - state.born) : kPopTime;
            if (age < kPopTime)
            {
                const float t = age / kPopTime;
                alpha = std::min(1.0f, t * 1.8f);
                rise = (1.0f - EaseOutBack(t)) * row_height * 1.4f;
            }
            if (oldest)
            {
                alpha *= std::clamp(static_cast<float>(g_next_scroll - now) / kFadeTime, 0.0f, 1.0f);
            }

            DrawLine(surface, font, lines[i], static_cast<int>(std::lround(state.y + rise)), row_height, alpha);
        }
        return true;
    }

#ifdef _WIN32
    int __fastcall DrawHook(void* self, void* edx, float time)
    {
        if (Enabled() && DrawChat())
        {
            return 1;
        }
        return g_stock_draw(self, edx, time);
    }
#else
    int DrawHook(void* self, float time)
    {
        if (Enabled() && DrawChat())
        {
            return 1;
        }
        return g_stock_draw(self, time);
    }
#endif

    void WriteSlot(void** slot, void* value)
    {
        nitro_utils::SetProtect(slot, sizeof(void*), nitro_utils::ProtectMode::PROTECT_RWE);
        *slot = value;
        nitro_utils::SetProtect(slot, sizeof(void*), nitro_utils::ProtectMode::PROTECT_RE);
    }

    // Swaps Draw in CHudSayText's virtual table. Which entry is Draw is not guessed: it is the
    // one that holds CHudDeathNotice::Draw, a known address, in the death notices' table.
    void Install()
    {
        if (g_patched_slot || !g_death_notice || !g_say_text)
        {
            return;
        }

        auto* hook = client()->CHudDeathNotice__Draw.GetHook();
        if (!hook)
        {
            return;
        }
        const auto known = (std::uintptr_t)hook->GetOriginalFunctionAddress();

        void** known_table = *static_cast<void***>(g_death_notice);
        void** say_table = *static_cast<void***>(g_say_text);
        for (int i = 0; i < 8; i++)
        {
            if ((std::uintptr_t)known_table[i] == known)
            {
                g_stock_draw = reinterpret_cast<DrawFn>(say_table[i]);
                g_patched_slot = &say_table[i];
                WriteSlot(g_patched_slot, reinterpret_cast<void*>(&DrawHook));
                gEngfuncs.Con_DPrintf("ChatAnim: installed (slot %d)\n", i);
                return;
            }
        }
    }
} // namespace

void ChatAnim_Subscribe(nitroapi::NitroApiInterface* nitro_api, std::vector<std::shared_ptr<nitroapi::Unsubscriber>>& unsub)
{
    unsub.emplace_back(
        nitro_api->GetClientData()->CHudDeathNotice__Draw += [](goldsrc::cstrike::CHudDeathNotice* self, float, int) {
            g_death_notice = self;
            Install();
        }
    );

    // Lines move up: their animation state has to move with them
    unsub.emplace_back(
        nitro_api->GetClientData()->ScrollTextUp += [](int removed) {
            if (removed <= 0)
            {
                return;
            }
            for (int i = 0; i < kSayTextMaxLines; i++)
            {
                g_lines[i] = i + removed < kSayTextMaxLines ? g_lines[i + removed] : Line{};
            }
        }
    );
}

void ChatAnim_OnMessage(goldsrc::cstrike::CHudSayText* say_text, int first, int count)
{
    const double now = Now();
    if (first == 0)
    {
        g_next_scroll = now + std::max(CvarOr("hud_saytext_time", 5.0f), 1.0f);
    }

    for (int i = std::max(first, 0); i < first + count && i < kSayTextMaxLines; i++)
    {
        g_lines[i] = Line{now, 0.0f, false};
    }

    g_say_text = say_text;
    Install();
}

int ChatAnim_CharWidth(wchar_t c)
{
    if (!g_patched_slot || !Enabled())
    {
        return -1;
    }

    vgui2::ISurface* surface = Surface();
    vgui2::HFont font = surface ? Font(surface) : 0;
    return font ? surface->GetCharacterWidth(font, c) : -1;
}

void ChatAnim_Shutdown()
{
    if (g_patched_slot)
    {
        WriteSlot(g_patched_slot, reinterpret_cast<void*>(g_stock_draw));
        g_patched_slot = nullptr;
    }
    g_death_notice = nullptr;
    g_say_text = nullptr;
    g_font = 0;
}
