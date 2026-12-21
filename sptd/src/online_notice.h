// An online notice (sptd::online::Notice) drawn in the game's window, in place of the one showing; an empty heading
// only takes that one away. Any thread.
#pragma once

#include <cstdint>
#include <string>

namespace rex::ui {
class IUISystem;
}

namespace sptd {
void ShowOnlineNotice(rex::ui::IUISystem& ui, const std::string& heading, const std::string& body);

// The pad belongs to the notice while one shows (hooks_input.cpp): the game sees no buttons, and A, B or Start closes
// it. Swallowing goes on until every button is let go, so the closing press never reaches the game.
bool OnlineNoticeSwallowsPad();
// A pad press while swallowing: A/B/Start (0x1000/0x2000/0x0010) close the notice. `buttons` 0 ends the swallowing
// once no notice shows.
void OnlineNoticePad(uint16_t buttons);
// A keystroke while swallowing (the menus read keystrokes): VK_PAD_A, B or START going down closes the notice.
void OnlineNoticeKey(uint16_t vk, bool down);
}
