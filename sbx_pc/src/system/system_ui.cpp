// SBX's answers to the game's system screens (see system_ui.h).

#include "system/system_ui.h"

#include "base/log.h"
#include "system/notifications.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>

namespace sbx::system_ui {
namespace {

using Clock = std::chrono::steady_clock;

// A dialog not drawn for this long is answered with its focused button.
constexpr auto kNotDrawnLimit = std::chrono::seconds(5);

std::atomic<bool> g_profile_card_requested{false};

struct Pending {
  uint64_t id = 0;
  Dialog dialog;
  Clock::time_point last_drawn;  // Its showing, until first drawn.
  bool answered = false;
  uint32_t choice = 0;
};

struct Dialogs {
  std::mutex lock;
  std::condition_variable changed;
  std::deque<std::shared_ptr<Pending>> open;
  uint64_t next_id = 1;
  bool drawn = false;
};

Dialogs& GetDialogs() {
  static Dialogs& dialogs = *new Dialogs;  // Never destroyed: threads may wait at exit.
  return dialogs;
}

std::atomic<int> g_open_count{0};

std::string ButtonName(const Dialog& dialog, uint32_t choice) {
  if (choice == kCancelled) {
    return "cancelled";
  }
  return choice < dialog.buttons.size() ? dialog.buttons[choice] : std::to_string(choice);
}

}  // namespace

void ShowSignIn() {
  notifications::Broadcast(notifications::kSystemUi, 1);
  notifications::Broadcast(notifications::kSystemUi, 0);
}

void NotifyShown(bool shown) { notifications::Broadcast(notifications::kSystemUi, shown ? 1 : 0); }

uint32_t AnswerMessageBox(const std::string& title, const std::string& text,
                          const std::vector<std::string>& buttons, uint32_t focus) {
  notifications::Broadcast(notifications::kSystemUi, 1);
  SBX_LOG_INFO("system: message box \"{}\": \"{}\", answered {}", title, text,
               focus < buttons.size() ? buttons[focus] : std::to_string(focus));
  notifications::Broadcast(notifications::kSystemUi, 0);
  return focus;
}

bool CanAsk() {
  Dialogs& dialogs = GetDialogs();
  std::lock_guard hold(dialogs.lock);
  return dialogs.drawn;
}

uint32_t Ask(Dialog dialog) {
  if (dialog.buttons.empty()) {
    dialog.buttons.push_back("OK");
  }
  if (dialog.focus >= dialog.buttons.size()) {
    dialog.focus = 0;
  }
  Dialogs& dialogs = GetDialogs();
  std::unique_lock hold(dialogs.lock);
  if (!dialogs.drawn) {
    SBX_LOG_INFO("system: dialog \"{}\": \"{}\" answered {} (no overlay to show it)",
                 dialog.title, dialog.text, ButtonName(dialog, dialog.focus));
    return dialog.focus;
  }
  auto pending = std::make_shared<Pending>();
  pending->id = dialogs.next_id++;
  pending->dialog = std::move(dialog);
  pending->last_drawn = Clock::now();
  dialogs.open.push_back(pending);
  g_open_count.fetch_add(1);
  SBX_LOG_INFO("system: dialog \"{}\": \"{}\"", pending->dialog.title, pending->dialog.text);
  while (!pending->answered) {
    dialogs.changed.wait_for(hold, std::chrono::seconds(1));
    if (!pending->answered && (!dialogs.drawn || Clock::now() - pending->last_drawn > kNotDrawnLimit)) {
      pending->answered = true;
      pending->choice = pending->dialog.focus;
      SBX_LOG_WARN("system: dialog \"{}\" isn't drawn (nothing is presented); answered {}",
                   pending->dialog.title, ButtonName(pending->dialog, pending->choice));
    }
  }
  dialogs.open.erase(std::find(dialogs.open.begin(), dialogs.open.end(), pending));
  g_open_count.fetch_sub(1);
  SBX_LOG_INFO("system: dialog \"{}\" answered {}", pending->dialog.title,
               ButtonName(pending->dialog, pending->choice));
  return pending->choice;
}

bool DialogOpen() { return g_open_count.load() != 0; }

void SetDrawn(bool drawn) {
  Dialogs& dialogs = GetDialogs();
  {
    std::lock_guard hold(dialogs.lock);
    dialogs.drawn = drawn;
  }
  dialogs.changed.notify_all();
}

std::optional<OpenDialog> FrontDialog() {
  Dialogs& dialogs = GetDialogs();
  std::lock_guard hold(dialogs.lock);
  for (const std::shared_ptr<Pending>& pending : dialogs.open) {
    if (!pending->answered) {
      pending->last_drawn = Clock::now();
      return OpenDialog{pending->id, pending->dialog};
    }
  }
  return std::nullopt;
}

void Answer(uint64_t id, uint32_t choice) {
  Dialogs& dialogs = GetDialogs();
  {
    std::lock_guard hold(dialogs.lock);
    for (const std::shared_ptr<Pending>& pending : dialogs.open) {
      if (pending->id == id && !pending->answered) {
        pending->answered = true;
        pending->choice =
            choice == kCancelled || choice < pending->dialog.buttons.size() ? choice : 0;
      }
    }
  }
  dialogs.changed.notify_all();
}

void RequestProfileCard() { g_profile_card_requested = true; }

bool TakeProfileCardRequest() { return g_profile_card_requested.exchange(false); }

void Quit(const char* reason) {
  SBX_LOG_ERROR("system: {}; quitting", reason);
  std::fflush(nullptr);
  std::_Exit(0);
}

namespace {
std::mutex g_notice_mutex;
std::deque<Notice> g_notices;
}  // namespace

void ShowNotice(const std::string& title, const std::string& text) {
  SBX_LOG_INFO("notice: {}: {}", title, text);
  std::lock_guard lock(g_notice_mutex);
  if (g_notices.size() < 8) {
    g_notices.push_back({title, text});
  }
}

std::optional<Notice> TakeNotice() {
  std::lock_guard lock(g_notice_mutex);
  if (g_notices.empty()) {
    return std::nullopt;
  }
  Notice notice = std::move(g_notices.front());
  g_notices.pop_front();
  return notice;
}

}  // namespace sbx::system_ui
