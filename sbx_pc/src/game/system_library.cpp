// The system library's service calls (see system_library.h), answered by SBX's
// own services: notifications, the system screens and achievements
// (src/system/). With --native_system off each runs the recompiled function.
//
// A request the player answers later (a message box with a request record)
// finishes on the system's request thread, a guest thread of SBX's kernel, as
// the console's system finishes it on its own: the record is pending (997)
// for the asking thread at once; on the request thread the system UI shows
// (its notification), 100 ms later the dialog waits for the player, the
// record is completed (result, extended error, length; its event set, its
// completion routine queued to the asking thread), and 100 ms after that the
// system UI closes. Without SBX's threads (the ReXApp build with
// --sbx_kernel_threads off) or the overlay, requests are answered at once.

#include "game/system_library.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/files.h"
#include "online/online.h"
#include "system/achievements.h"
#include "system/notifications.h"
#include "system/system_ui.h"

#ifdef SBX_KERNEL_IMPORTS
#include "guest/kernel/threads.h"
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

SBX_SETTING_BOOL(native_system, true, "Overrides", "System",
                 "System services: sign-in, notifications, system screens, achievements.");

namespace game::system_library {
namespace {

using guest::At;
using guest::Guest;
using guest::u16_be;

// A guest UTF-16 string as UTF-8, for the log.
std::string Text(uint32_t address) {
  std::string out;
  const u16_be* text = At<u16_be>(address);
  for (uint32_t i = 0; text != nullptr && text[i] != 0 && i < 1024; i++) {
    const uint32_t c = text[i];
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | (c >> 6));
      out += char(0x80 | (c & 0x3F));
    } else {
      out += char(0xE0 | (c >> 12));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    }
  }
  return out;
}

// SetEvent (sub_8259F898)
void SetEvent(Guest& g, uint32_t event) { g.Call(sub_8259F898, event); }

// ERROR_CANCELLED: the player backed out of a message box.
constexpr uint32_t kCancelled = 1223;
// XShowSigninUI's flag: only profiles that can play online.
constexpr uint32_t kOnlineProfiles = 2;

// The console's pause around a system dialog's completion.
void SystemPause() { std::this_thread::sleep_for(std::chrono::milliseconds(100)); }

// --- The system's request thread ---

using Job = std::function<void(Guest&)>;

struct Requests {
  std::mutex lock;
  std::condition_variable ready;
  std::deque<Job> jobs;
  int state = 0;  // 0 not made yet, 1 running, -1 can't be made
};

Requests& GetRequests() {
  static Requests& requests = *new Requests;  // Never destroyed: its thread runs to the end.
  return requests;
}

void RunRequests(PPCContext& ctx, uint8_t* base) {
  Guest g(ctx, base);
  Requests& requests = GetRequests();
  for (;;) {
    Job job;
    {
      std::unique_lock hold(requests.lock);
      requests.ready.wait(hold, [&] { return !requests.jobs.empty(); });
      job = std::move(requests.jobs.front());
      requests.jobs.pop_front();
    }
    job(g);
  }
}

bool StartRequestThread() {
#ifdef SBX_KERNEL_IMPORTS
  namespace threads = guest::kernel::threads;
  if (!threads::On() || guest::memory_base == nullptr) {
    return false;
  }
  threads::CreateParameters parameters;
  parameters.base = guest::memory_base;
  parameters.stack_size = 64 * 1024;
  parameters.host_entry = RunRequests;
  const threads::Created created = threads::Create(parameters);
  if (created.status != kSuccess) {
    SBX_LOG_ERROR("system: the request thread wasn't made (status {:08X}); system dialogs are "
                  "answered at once",
                  created.status);
    return false;
  }
  SBX_LOG_INFO("system: requests finish on guest thread {}", created.thread_id);
  return true;
#else
  return false;
#endif
}

// Runs `job` on the request thread. False when there's none.
bool Defer(Job job) {
  Requests& requests = GetRequests();
  {
    std::lock_guard hold(requests.lock);
    if (requests.state == 0) {
      requests.state = StartRequestThread() ? 1 : -1;
    }
    if (requests.state < 0) {
      return false;
    }
    requests.jobs.push_back(std::move(job));
  }
  requests.ready.notify_one();
  return true;
}

// Marks the request pending for the calling thread, as the system does for a
// request it finishes later.
void MarkPending(OverlappedRecord* request) {
  request->result = kIoPending;
  request->thread = files::CurrentThreadHandle();
}

// Completes a pending request from the request thread: result, extended error
// and length, the event set, the completion routine queued to the thread that
// asked (result, length, the record), as the console completes one.
void CompleteLater(Guest& g, OverlappedRecord* request, uint32_t result, uint32_t extended_error,
                   uint32_t length) {
  std::atomic_thread_fence(std::memory_order_release);  // The answer before the result.
  request->result = result;
  request->extended_error = extended_error;
  request->length = length;
  if (request->event != 0) {
    SetEvent(g, request->event);
  }
  if (request->completion_routine == 0) {
    return;
  }
#ifdef SBX_KERNEL_IMPORTS
  namespace threads = guest::kernel::threads;
  if (const threads::ThreadRef thread = threads::FromHandle(request->thread)) {
    threads::QueueUserCall(g.ctx, *thread, request->completion_routine, result, length,
                           guest::AddressOf(request));
    return;
  }
#endif
  SBX_LOG_WARN("system: the thread that asked (handle {:08X}) is gone: the request's completion "
               "routine 0x{:08X} isn't run",
               uint32_t(request->thread), uint32_t(request->completion_routine));
}

}  // namespace

void CompleteRequest(Guest& g, OverlappedRecord* request) {
  request->result = kSuccess;
  request->extended_error = kSuccess;
  request->length = 0;
  if (request->event != 0) {
    SetEvent(g, request->event);
  }
}

uint32_t CreateListener(uint64_t mask) { return sbx::notifications::CreateListener(mask, 0); }

bool NextNotification(uint32_t listener, uint32_t* id, uint32_t* data) {
  return sbx::notifications::GetNext(listener, 0, id, data);
}

uint32_t ShowSignIn(uint32_t, uint32_t flags) {
  // The local profile can't play online with online play off: said in a
  // dialog while the sign-in screen is shown, as the console's would ask for
  // an online profile.
  if ((flags & kOnlineProfiles) != 0 && !sbx::online::Enabled() && sbx::system_ui::CanAsk() &&
      Defer([](Guest&) {
        sbx::system_ui::NotifyShown(true);
        SystemPause();
        sbx::system_ui::Dialog dialog;
        dialog.title = "Online";
        dialog.text = "Online play is off. Choose an online mode in F4 > Online and restart.";
        dialog.buttons = {"OK", "Online settings"};
        if (sbx::system_ui::Ask(std::move(dialog)) == 1) {
          sbx::system_ui::RequestProfileCard();
        }
        SystemPause();
        sbx::system_ui::NotifyShown(false);
      })) {
    return kSuccess;
  }
  sbx::system_ui::ShowSignIn();
  return kSuccess;
}

uint32_t ShowFriends(uint32_t) { return kSuccess; }

uint32_t ShowPlayerReview(uint32_t, uint64_t) { return kSuccess; }

uint32_t ShowProfileCard(uint32_t, uint64_t) {
  sbx::system_ui::RequestProfileCard();
  return kSuccess;
}

uint32_t ShowMessageBox(Guest& g, uint32_t, uint32_t title, uint32_t text, uint32_t button_count,
                        uint32_t buttons, uint32_t focus, uint32_t, u32_be* answer,
                        OverlappedRecord* request) {
  sbx::system_ui::Dialog dialog;
  dialog.title = Text(title);
  dialog.text = Text(text);
  for (uint32_t i = 0; i < button_count && buttons != 0; i++) {
    dialog.buttons.push_back(Text(*guest::Element<u32_be>(buttons, i)));
  }
  dialog.focus = focus;
  if (!sbx::system_ui::CanAsk()) {
    *answer = sbx::system_ui::AnswerMessageBox(dialog.title, dialog.text, dialog.buttons, focus);
    if (request == nullptr) {
      return kSuccess;
    }
    CompleteRequest(g, request);
    return kIoPending;
  }
  if (request == nullptr) {
    // No record: the call waits for the answer.
    sbx::system_ui::NotifyShown(true);
    const uint32_t choice = sbx::system_ui::Ask(std::move(dialog));
    SystemPause();
    sbx::system_ui::NotifyShown(false);
    if (choice == sbx::system_ui::kCancelled) {
      return kCancelled;
    }
    *answer = choice;
    return kSuccess;
  }
  const uint32_t answer_address = guest::AddressOf(answer);
  const uint32_t request_address = guest::AddressOf(request);
  MarkPending(request);
  const bool deferred = Defer([dialog, answer_address, request_address](Guest& worker) mutable {
    sbx::system_ui::NotifyShown(true);
    SystemPause();
    const uint32_t choice = sbx::system_ui::Ask(std::move(dialog));
    const uint32_t result = choice == sbx::system_ui::kCancelled ? kCancelled : kSuccess;
    if (result == kSuccess) {
      *At<u32_be>(answer_address) = choice;
    }
    CompleteLater(worker, At<OverlappedRecord>(request_address), result, result, 0);
    SystemPause();
    sbx::system_ui::NotifyShown(false);
  });
  if (!deferred) {
    *answer = sbx::system_ui::AnswerMessageBox(dialog.title, dialog.text, dialog.buttons, focus);
    CompleteRequest(g, request);
  }
  return kIoPending;
}

void ShowDiscError() {
  // The calling thread waits here; the read error screen's thread keeps
  // presenting, so the overlay draws the dialog.
  sbx::system_ui::NotifyShown(true);
  sbx::system_ui::Dialog dialog;
  dialog.title = "Read error";
  dialog.text = "The game's files can't be read. Check the game's install in the launcher.";
  dialog.buttons = {"Quit"};
  dialog.can_cancel = false;
  sbx::system_ui::Ask(std::move(dialog));
  sbx::system_ui::Quit("the game data can't be read (a disc read error)");
}

void LaunchNewImage(uint32_t, uint32_t) { sbx::system_ui::Quit("the game asked for the dashboard"); }

uint32_t WriteAchievements(Guest& g, uint32_t count, const AchievementUnlock* unlocks,
                           OverlappedRecord* request) {
  for (uint32_t i = 0; i < count; i++) {
    sbx::achievements::Unlock(unlocks[i].id);
  }
  if (request != nullptr) {
    CompleteRequest(g, request);
    return kIoPending;
  }
  // GetLastError (sub_822948E8), as the original reads it after a request
  // with no record.
  return g.Call(sub_822948E8) != 0 ? kFunctionFailed : kSuccess;
}

// The executable doesn't have the PAL-50-incompatible privilege, so the
// console's video settings are never looked at.
bool CheckPal50() { return false; }

}  // namespace game::system_library

namespace {

using game::OverlappedRecord;
using guest::At;
using guest::Guest;
namespace library = game::system_library;

bool On() { return SBX_GET(native_system); }

}  // namespace

#define SBX_SYSTEM_FALLBACK(name) \
  REX_FUNC_PROLOGUE();            \
  if (!On()) {                    \
    __imp__##name(ctx, base);     \
    return;                       \
  }                               \
  Guest g(ctx, base);

// XNotifyCreateListener
extern "C" REX_FUNC(sub_82292CF8) {
  SBX_SYSTEM_FALLBACK(sub_82292CF8)
  ctx.r3.u64 = library::CreateListener(ctx.r3.u64);
}

// XShowSigninUI
extern "C" REX_FUNC(sub_82292D00) {
  SBX_SYSTEM_FALLBACK(sub_82292D00)
  ctx.r3.u64 = library::ShowSignIn(ctx.r3.u32, ctx.r4.u32);
}

// XShowFriendsUI
extern "C" REX_FUNC(sub_82292D08) {
  SBX_SYSTEM_FALLBACK(sub_82292D08)
  ctx.r3.u64 = library::ShowFriends(ctx.r3.u32);
}

// XShowGamerCardUI
extern "C" REX_FUNC(sub_82292D10) {
  SBX_SYSTEM_FALLBACK(sub_82292D10)
  ctx.r3.u64 = library::ShowProfileCard(ctx.r3.u32, ctx.r4.u64);
}

// XShowPlayerReviewUI
extern "C" REX_FUNC(sub_82292D18) {
  SBX_SYSTEM_FALLBACK(sub_82292D18)
  ctx.r3.u64 = library::ShowPlayerReview(ctx.r3.u32, ctx.r4.u64);
}

// XShowMessageBoxUI: the ninth argument (the request) is on the caller's stack.
extern "C" REX_FUNC(sub_82292D28) {
  SBX_SYSTEM_FALLBACK(sub_82292D28)
  const uint32_t request = *At<guest::u32_be>(ctx.r1.u32 + 84);
  ctx.r3.u64 = library::ShowMessageBox(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                       ctx.r7.u32, ctx.r8.u32, ctx.r9.u32,
                                       At<guest::u32_be>(ctx.r10.u32), At<OverlappedRecord>(request));
}

// XShowDirtyDiscErrorUI, then XLaunchNewImage to the dashboard
extern "C" REX_FUNC(sub_82292D50) {
  SBX_SYSTEM_FALLBACK(sub_82292D50)
  library::ShowDiscError();
}

// XLaunchNewImage
extern "C" REX_FUNC(sub_82294228) {
  SBX_SYSTEM_FALLBACK(sub_82294228)
  library::LaunchNewImage(ctx.r3.u32, ctx.r4.u32);
}

// XUserWriteAchievements
extern "C" REX_FUNC(sub_82292898) {
  SBX_SYSTEM_FALLBACK(sub_82292898)
  ctx.r3.u64 = library::WriteAchievements(g, ctx.r3.u32, At<game::AchievementUnlock>(ctx.r4.u32),
                                          At<OverlappedRecord>(ctx.r5.u32));
}

// CheckPal50 (the boot's)
extern "C" REX_FUNC(sub_822944F8) {
  SBX_SYSTEM_FALLBACK(sub_822944F8)
  ctx.r3.u64 = library::CheckPal50() ? 1 : 0;
}
