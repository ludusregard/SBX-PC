// The overlay's system side (overlay.cpp calls these on the render thread):
// the system dialogs (system/system_ui.h) and the achievements' pop-ups and
// list (system/achievements.h).

#pragma once

namespace renderer::overlay::system {

// Something of the system's to draw: an open dialog or an achievement pop-up.
bool Visible();

// A dialog takes the keyboard and mouse (and player 1's pads).
bool TakesInput();

// Draws the pop-up and the front dialog, inside the frame.
void Draw();

// F4's Achievements tab.
void AchievementsTab();

}  // namespace renderer::overlay::system
