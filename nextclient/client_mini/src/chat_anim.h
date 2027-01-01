#pragma once

#include <memory>
#include <vector>

namespace nitroapi
{
    class NitroApiInterface;
    class Unsubscriber;
} // namespace nitroapi

namespace goldsrc::cstrike
{
    class CHudSayText;
} // namespace goldsrc::cstrike

// Replaces the drawing of the stock chat: messages pop up from below and older ones glide up.
// "cyber_chat_anim 0" brings the stock chat back.
void ChatAnim_Subscribe(nitroapi::NitroApiInterface* nitro_api, std::vector<std::shared_ptr<nitroapi::Unsubscriber>>& unsub);

// A message now occupies `count` lines of g_sayTextLine starting at `first`.
void ChatAnim_OnMessage(goldsrc::cstrike::CHudSayText* say_text, int first, int count);

// Width of a character in the animated chat's font, -1 while the stock chat is in use.
int ChatAnim_CharWidth(wchar_t c);

// Puts the stock drawing back. Call before client.dll goes away.
void ChatAnim_Shutdown();
