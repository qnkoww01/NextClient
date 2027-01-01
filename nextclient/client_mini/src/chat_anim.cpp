#include "chat_anim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <cstdio>
#include <cstring>
#include <string>

#include <goldsrc/cstrike/hud.h>
#include <goldsrc/cvar.h>
#include <goldsrc/engine/video.h>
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
    constexpr float kPopTime = 0.45f;    // seconds a new message takes to arrive
    constexpr float kFadeTime = 0.55f;   // seconds the oldest message takes to leave
    constexpr float kGlideSpeed = 12.0f; // how fast older lines move up
    constexpr int kLeft = 10;
    constexpr int kHudActiveFlag = 1;
#ifdef _WIN32
    // CHud::m_VGUI2Print - CHud::m_SayText in the Steam client.dll
    constexpr int kSayTextBeforePrint = 0x4104 - 0x3E30;
#endif

    struct Line
    {
        std::wstring text;
        double born{}; // 0: nothing to animate
        float y{};
        bool placed{};
    };

    Line g_lines[kSayTextMaxLines];
    int g_count = 0;
    double g_next_scroll = 0.0;
    double g_last_frame = 0.0;

    goldsrc::cstrike::CHudSayText* g_say_text = nullptr;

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

    // One line in cyber_chat.txt every time something changes
    void Log(const char* state)
    {
        static const char* last = "";
        if (std::strcmp(state, last) == 0)
        {
            return;
        }
        last = state;

        if (FILE* f = std::fopen("cyber_chat.txt", "a"))
        {
            std::fprintf(f, "%s\n", state);
            std::fclose(f);
        }
    }

    // The stock chat element, or null when it cannot be told for sure
    goldsrc::cstrike::CHudBase* StockElement()
    {
        void* element = g_say_text;
#ifdef _WIN32
        if (!element && gHUD && gHUD->m_VGUI2Print)
        {
            element = reinterpret_cast<char*>(gHUD->m_VGUI2Print) - kSayTextBeforePrint;
        }
#endif
        auto* base = static_cast<goldsrc::cstrike::CHudBase*>(element);
        // A HUD element carries only a few low flag bits: anything else is not one
        if (!base || (base->m_iFlags & ~0xF) != 0)
        {
            return nullptr;
        }
        return base;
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

    void DrawLine(vgui2::ISurface* surface, vgui2::HFont font, const SayTextLine& line, int y, int row_height, float alpha, int left)
    {
        int width = 0;
        ForEachPart(line, [&](const std::wstring& text, const float*) { width += TextWidth(surface, font, text); });
        if (width == 0)
        {
            return;
        }

        const int pad = row_height / 3;
        const int radius = std::max(3, row_height / 4);
        FillRounded(left, y, width + pad * 2 + 4, row_height - 2, radius, 12, 14, 18, static_cast<int>(150 * alpha));

        // A stripe in the sender's team color
        if (line.m_teamColor && line.m_clientIndex > 0)
        {
            FillRounded(
                left + 2, y + radius, 3, row_height - 2 - radius * 2, 1,
                static_cast<int>(line.m_teamColor[0] * 255), static_cast<int>(line.m_teamColor[1] * 255),
                static_cast<int>(line.m_teamColor[2] * 255), static_cast<int>(255 * alpha)
            );
        }

        int x = left + pad + 4;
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

    // Finds which lines are new by comparing with the last frame, so it does not matter who
    // wrote or scrolled them
    void Track(const SayTextLine* lines, double now, double lifetime)
    {
        std::wstring current[kSayTextMaxLines];
        int count = 0;
        while (count < kSayTextMaxLines && lines[count].m_line[0])
        {
            current[count].assign(lines[count].m_line, wcsnlen(lines[count].m_line, kSayTextMaxChars));
            count++;
        }

        // How many lines left at the top: the smallest number that makes the rest match
        int removed = 0;
        for (; removed < g_count; removed++)
        {
            const int kept = g_count - removed;
            if (kept > count)
            {
                continue;
            }
            bool same = true;
            for (int i = 0; i < kept && same; i++)
            {
                same = current[i] == g_lines[i + removed].text;
            }
            if (same)
            {
                break;
            }
        }

        const int kept = g_count - removed;
        for (int i = 0; i < kept; i++)
        {
            g_lines[i] = std::move(g_lines[i + removed]);
        }
        for (int i = kept; i < kSayTextMaxLines; i++)
        {
            g_lines[i] = i < count ? Line{current[i], now, 0.0f, false} : Line{};
        }

        // The oldest message gets its full time when it becomes the oldest one
        if (count > 0 && (g_count == 0 || removed > 0))
        {
            g_next_scroll = now + lifetime;
        }
        g_count = count;
    }

    // False while the stock chat has to stay
    bool Ready()
    {
        if (!Enabled())
        {
            Log("off: cyber_chat_anim 0");
            return false;
        }
        if (!StockElement())
        {
            Log("off: stock chat element not found");
            return false;
        }
        vgui2::ISurface* surface = Surface();
        if (!surface || !client()->g_sayTextLine)
        {
            Log("off: no vgui surface or chat lines");
            return false;
        }
        if (!Font(surface))
        {
            Log("off: font was not created");
            return false;
        }
        Log("on");
        return true;
    }
} // namespace

void ChatAnim_SetStockElement(goldsrc::cstrike::CHudSayText* say_text)
{
    g_say_text = say_text;
}

void ChatAnim_BeforeStockHud()
{
    if (Ready())
    {
        // The stock HUD only draws active elements; a new message sets the flag again
        StockElement()->m_iFlags &= ~kHudActiveFlag;
    }
}

void ChatAnim_Draw()
{
    if (!Ready())
    {
        return;
    }

    vgui2::ISurface* surface = Surface();
    vgui2::HFont font = Font(surface);
    SayTextLine* lines = SayTextLines();

    const double now = Now();
    const float dt = static_cast<float>(std::clamp(now - g_last_frame, 0.0, 0.1));
    g_last_frame = now;

    const double lifetime = std::max(CvarOr("hud_saytext_time", 5.0f), 2.0f);
    Track(lines, now, lifetime);

    // The stock drawing is what removes old messages, so it is up to us now
    if (g_count > 0 && g_next_scroll <= now)
    {
        client()->ScrollTextUp.InvokeChained();
        Track(lines, now, lifetime);
    }

    if (CvarOr("hud_saytext", 1.0f) == 0.0f || CvarOr("hud_draw", 1.0f) == 0.0f)
    {
        return;
    }

    const int screen_height = static_cast<int>(eng()->vid->height);
    const int row_height = surface->GetFontTall(font) + 8;
    // Spectators have a bar along the bottom
    const int bottom = screen_height - std::max(90, screen_height * (g_iUser1 ? 20 : 14) / 100);

    bool oldest = true; // the first line and its wrapped continuations
    for (int i = 0; i < g_count; i++)
    {
        if (i > 0 && lines[i].m_line[0] != L' ')
        {
            oldest = false;
        }

        Line& state = g_lines[i];
        const float target = static_cast<float>(bottom - (g_count - i) * row_height);
        if (!state.placed)
        {
            state.y = target;
            state.placed = true;
        }
        state.y += (target - state.y) * (1.0f - std::exp(-kGlideSpeed * dt));

        float alpha = 1.0f;
        float rise = 0.0f;
        int left = kLeft;
        const float age = static_cast<float>(now - state.born);
        if (age < kPopTime)
        {
            const float t = age / kPopTime;
            alpha = std::min(1.0f, t * 1.6f);
            rise = (1.0f - EaseOutBack(t)) * row_height * 2.2f;
        }
        const float remaining = static_cast<float>(g_next_scroll - now);
        if (oldest && remaining < kFadeTime)
        {
            const float gone = 1.0f - std::clamp(remaining / kFadeTime, 0.0f, 1.0f);
            alpha *= 1.0f - gone;
            left -= static_cast<int>(gone * gone * row_height * 4.0f);
        }

        DrawLine(surface, font, lines[i], static_cast<int>(std::lround(state.y + rise)), row_height, alpha, left);
    }
}

int ChatAnim_CharWidth(wchar_t c)
{
    if (!Enabled() || !StockElement())
    {
        return -1;
    }

    vgui2::ISurface* surface = Surface();
    vgui2::HFont font = surface ? Font(surface) : 0;
    return font ? surface->GetCharacterWidth(font, c) : -1;
}

void ChatAnim_PrintStatus()
{
    auto* element = StockElement();
    vgui2::ISurface* surface = Surface();
    gEngfuncs.Con_Printf(
        "chat anim: enabled=%d element=%d (from hook=%d) surface=%d font=%d lines=%d\n",
        Enabled() ? 1 : 0, element ? 1 : 0, g_say_text ? 1 : 0, surface ? 1 : 0,
        surface && Font(surface) ? 1 : 0, g_count
    );
}

void ChatAnim_Reset()
{
    g_say_text = nullptr;
    g_font = 0;
    g_count = 0;
    for (Line& line : g_lines)
    {
        line = Line{};
    }
}
