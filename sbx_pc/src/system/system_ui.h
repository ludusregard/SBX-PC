// SBX's answers to the game's system screens: sign-in, message boxes, the
// profile card, the disc error and leaving to the dashboard. One local profile
// is always signed in, so the sign-in screen has nothing to ask.
//
// System dialogs (a message box, the disc error) are drawn by the overlay
// (renderer/overlay_system.cpp) over the game: the asking thread waits for
// the player's answer. The game's input reads neutral while one is open.
//
// Any thread.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sbx::system_ui {

// The sign-in screen: shown and closed at once (the system UI notifications,
// as the console sends them).
void ShowSignIn();

// The system UI notification (shown 1, closed 0), as the console sends it
// around a system dialog.
void NotifyShown(bool shown);

// A message box answered at once with `focus` (no dialog: no overlay to draw
// it, or no thread to wait on). The texts are logged.
uint32_t AnswerMessageBox(const std::string& title, const std::string& text,
                          const std::vector<std::string>& buttons, uint32_t focus);

// --- System dialogs ---

struct Dialog {
  std::string title;
  std::string text;
  std::vector<std::string> buttons;  // "OK" if none.
  uint32_t focus = 0;                // The button picked first.
  bool can_cancel = true;            // Back (B, Escape) closes it unanswered.
};

// Ask's answer when the player backed out.
constexpr uint32_t kCancelled = 0xFFFFFFFF;

// Shows `dialog` and waits for the player: the button's index or kCancelled.
// Answered with the focused button (logged) when the overlay doesn't draw
// dialogs, or stops drawing this one for 5 seconds (nothing is presented).
// Never on the render thread.
uint32_t Ask(Dialog dialog);

// Whether Ask shows a dialog (the overlay draws them), else it answers at once.
bool CanAsk();

// Any thread: a dialog is open (the game's input reads neutral).
bool DialogOpen();

// The overlay's side (render thread).
struct OpenDialog {
  uint64_t id = 0;
  Dialog dialog;
};
// Whether the overlay draws dialogs (it's up). Off: open dialogs are answered
// with their focused button.
void SetDrawn(bool drawn);
// The dialog to draw this frame (the oldest open one), if any.
std::optional<OpenDialog> FrontDialog();
// The player's answer to dialog `id`.
void Answer(uint64_t id, uint32_t choice);

// --- Notices ---

// A short message of SBX's over the game for a few seconds (why a time isn't
// ranked, why a replay or a lobby refuses an addon car); logged. Any thread.
void ShowNotice(const std::string& title, const std::string& text);
// The overlay's side: the oldest notice not yet shown.
struct Notice {
  std::string title, text;
};
std::optional<Notice> TakeNotice();

// The profile card: opens F4's Online settings (the profile name and region).
// The overlay takes the request on its next frame.
void RequestProfileCard();
bool TakeProfileCardRequest();

// The game can't go on (a disc read error) or asks for the dashboard: the
// process ends.
[[noreturn]] void Quit(const char* reason);

}  // namespace sbx::system_ui
