#include "say_text_wrap.h"

#include <cstring>
#include <string>
#include <vector>

#include <goldsrc/engine/video.h>
#include <vgui/ISurfaceNext.h>

#include "main.h"
#include "chat_wrap.h"
#include "say_text_line.h"
#include "chat_anim.h"
#include "hud/vgui_surface.h"

// windows.h turns the name into CreateFontA/W
#ifdef CreateFont
#undef CreateFont
#endif

namespace
{
    // The stock chat draws a line from x = 10 and wraps it 40 pixels before the right edge.
    constexpr int kLineStart = 10;
    constexpr int kRightMargin = 40;

    SayTextLine* SayTextLines()
    {
        return static_cast<SayTextLine*>(client()->g_sayTextLine);
    }

    // CHudVGUI2Print::m_hFont in the Steam client.dll
    constexpr int kPrintFontOffset = 0x14;

    // Gives the chat its own bold font. The scheme fonts stay untouched.
    void UseChatFont()
    {
#ifdef _WIN32
        static vgui2::HFont font = 0;
        static int font_screen_height = 0;

        vgui2::ISurface* surface = hud::FindVguiSurface(*eng()).surface;
        if (!surface || !gHUD->m_VGUI2Print)
        {
            return;
        }

        int screen_height = static_cast<int>(eng()->vid->height);
        if (!font || font_screen_height != screen_height)
        {
            int tall = screen_height / 50 > 15 ? screen_height / 50 : 15;
            vgui2::HFont created = surface->CreateFont();
            int flags = vgui2::ISurface::FONTFLAG_ANTIALIAS | vgui2::ISurface::FONTFLAG_DROPSHADOW;
            if (!surface->AddGlyphSetToFont(created, "Verdana", tall, 900, 0, 0, flags, 0, 0))
            {
                return;
            }
            font = created;
            font_screen_height = screen_height;
        }

        // Off while testing the join crash: kPrintFontOffset is not verified for this client.dll
        constexpr bool kApplyChatFont = false;
        if (kApplyChatFont)
        {
            *reinterpret_cast<vgui2::HFont*>(reinterpret_cast<char*>(gHUD->m_VGUI2Print) + kPrintFontOffset) = font;
        }
#endif
    }

    int CharWidth(wchar_t c)
    {
        // The animated chat draws with its own font, so it has to wrap by that font's widths
        int animated = ChatAnim_CharWidth(c);
        if (animated >= 0)
        {
            return animated;
        }

        wchar_t text[2] = {c, 0};
        int width = 0;
        int height = 0;
        client()->CHudVGUI2Print__GetStringSize(gHUD->m_VGUI2Print, text, &width, &height);
        return width;
    }

    int CountEmptyLines(const SayTextLine* lines)
    {
        int count = 0;
        for (int i = 0; i < kSayTextMaxLines; i++)
        {
            if (lines[i].m_line[0] == 0)
            {
                count++;
            }
        }
        return count;
    }

    // `line` has to be the newest line, with only empty ones after it.
    // Returns where the message starts now and how many lines it takes.
    std::pair<int, int> WrapLine(int line)
    {
        SayTextLine* lines = SayTextLines();

        // CHudSayText::Draw spaces the lines by line_height, and nothing else sets it
        int line_width = 0;
        client()->CHudVGUI2Print__GetStringSize(gHUD->m_VGUI2Print, lines[line].m_line, &line_width, client()->line_height);

        int screen_width = static_cast<int>(eng()->vid->width);

        std::vector<std::wstring> pieces =
            ChatWrap_Split(lines[line].m_line, screen_width - kLineStart - kRightMargin, CharWidth, kSayTextMaxLines);
        if (pieces.size() < 2)
        {
            return {line, 1};
        }

        // Scrolling drops the oldest message with its continuation lines, so `line` moves up but
        // never off the top: kSayTextMaxLines pieces fit once it is the first line.
        while (CountEmptyLines(lines) < (int)pieces.size() - 1)
        {
            line -= client()->ScrollTextUp.InvokeChained();
        }

        SayTextLine& head = lines[line];
        head.m_line[pieces[0].size()] = 0;
        client()->SayTextLine__Colorize(&head);

        for (size_t i = 1; i < pieces.size(); i++)
        {
            SayTextLine& next = lines[line + i];
            std::memcpy(next.m_line, pieces[i].c_str(), (pieces[i].size() + 1) * sizeof(wchar_t));
            next.m_clientIndex = head.m_clientIndex;
            next.m_teamColor = head.m_teamColor;
            client()->SayTextLine__Colorize(&next);

            // ScrollTextUp takes a line starting with a space for the continuation of the one above
            // and drops both together. The color code there is no longer needed once the line is
            // colorized, and no range starts at 0, so the space is not drawn.
            next.m_line[0] = L' ';
        }

        return {line, static_cast<int>(pieces.size())};
    }
} // namespace

void SayTextWrap_Subscribe(nitroapi::NitroApiInterface* nitro_api, std::vector<std::shared_ptr<nitroapi::Unsubscriber>>& unsub)
{
    unsub.emplace_back(
        nitro_api->GetClientData()->CHudSayText__EnsureTextFitsInOneLineAndWrapIfHaveTo |=
        [](goldsrc::cstrike::CHudSayText* const say_text, int line, const auto&) {
            const auto [first, count] = WrapLine(line);
            ChatAnim_OnMessage(say_text, first, count);
        }
    );
    ChatAnim_Subscribe(nitro_api, unsub);
}
