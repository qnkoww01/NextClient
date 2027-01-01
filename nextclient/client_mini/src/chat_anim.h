#pragma once

namespace goldsrc::cstrike
{
    class CHudSayText;
} // namespace goldsrc::cstrike

// Draws the chat instead of the stock client: messages pop up from below, older ones glide up
// and leave to the left. "cyber_chat_anim 0" brings the stock chat back, "cyber_chat_status"
// prints what the replacement sees.

// The stock chat element, as handed out by its own code
void ChatAnim_SetStockElement(goldsrc::cstrike::CHudSayText* say_text);

// Call before the stock HUD is drawn: switches the stock chat off
void ChatAnim_BeforeStockHud();

// Call after the stock HUD is drawn
void ChatAnim_Draw();

// Width of a character in the animated chat's font, -1 while the stock chat is in use
int ChatAnim_CharWidth(wchar_t c);

void ChatAnim_PrintStatus();

// Forgets everything that belongs to client.dll
void ChatAnim_Reset();
