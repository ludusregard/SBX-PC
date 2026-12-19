"""Anchored edits cut.py makes after folding (cut.py step 5): (file, old text, new text, why).

Each old text must be in its file exactly once; when it isn't (the file changed since this list was
written), cut.py lists the patch in manual.md and leaves the file alone. Texts are LF; cut.py keeps
each file's CRLF.
"""

PATCHES = [
    # The guest context and the declarations of SBX's functions in generated/'s place.
    ('sbx_pc/src/guest.h',
     '// to `base`. Guest functions are called through their generated sub_XXXXXXXX\n'
     '// names, with arguments in ctx registers as the PowerPC ABI expects.\n',
     '// to `base`. Guest functions are SBX\'s native adapters, named sub_XXXXXXXX\n'
     '// after their address, with arguments in ctx registers as the PowerPC ABI\n'
     '// expects (guest/context.h; their declarations: guest/functions.h).\n',
     'guest.h: what the guest functions are now'),
    ('sbx_pc/src/guest.h',
     '#include "generated/default/sbx_funcs.h"\n',
     '#include "guest/functions.h"\n',
     'guest.h: SBX\'s context and declarations, not generated/'),

    # The retired settings (C0 D4): accepted and ignored with a warning for one release.
    ('sbx_pc/src/base/settings.h',
     '// SBX_ and the name in capitals.\n',
     '// Whether `name` is a setting removed at the cut (base/retired_settings.inc):\n'
     '// logs a warning that it is ignored (once a name) and returns true.\n'
     'bool Retired(std::string_view name, std::string_view where);\n'
     '\n'
     '// SBX_ and the name in capitals.\n',
     'settings.h: Retired()'),
    ('sbx_pc/src/base/settings.cpp',
     'std::vector<size_t> ApplyCommandLine(std::span<const std::string> args) {\n',
     'namespace {\n'
     '\n'
     'struct RetiredSetting {\n'
     '  std::string_view name;\n'
     '  std::string_view value;  // what SBX PC always does now\n'
     '};\n'
     '\n'
     '#define SBX_RETIRED_SETTING(name, value) {#name, value},\n'
     'constexpr RetiredSetting kRetired[] = {\n'
     '#include "base/retired_settings.inc"\n'
     '};\n'
     '#undef SBX_RETIRED_SETTING\n'
     '\n'
     '}  // namespace\n'
     '\n'
     'bool Retired(std::string_view name, std::string_view where) {\n'
     '  for (const RetiredSetting& retired : kRetired) {\n'
     '    if (retired.name == name) {\n'
     '      SBX_LOG_WARN("settings: {} ({}) was removed with ReXGlue: SBX PC always runs as with {} = {}; "\n'
     '                   "ignored (this release only: remove it)",\n'
     '                   name, where, name, retired.value);\n'
     '      return true;\n'
     '    }\n'
     '  }\n'
     '  return false;\n'
     '}\n'
     '\n'
     'std::vector<size_t> ApplyCommandLine(std::span<const std::string> args) {\n',
     'settings.cpp: the retired table and Retired()'),
    ('sbx_pc/src/base/settings.cpp',
     '      if (negated && negated->type() == SettingType::kBool) {\n'
     '        negated->SetText("false", SettingSource::kCommandLine);\n'
     '        used.push_back(i);\n'
     '      }\n'
     '      continue;\n'
     '    }\n'
     '    if (!setting) {\n'
     '      continue;  // ReXGlue\'s, or nobody\'s: passed on\n'
     '    }\n',
     '      if (negated && negated->type() == SettingType::kBool) {\n'
     '        negated->SetText("false", SettingSource::kCommandLine);\n'
     '        used.push_back(i);\n'
     '      } else if (!negated && Retired(name.substr(3), "command line")) {\n'
     '        used.push_back(i);\n'
     '      }\n'
     '      continue;\n'
     '    }\n'
     '    if (!setting) {\n'
     '      if (Retired(name, "command line")) {\n'
     '        used.push_back(i);\n'
     '        // A value after it (--name false) goes with it.\n'
     '        if (!value && i + 1 < args.size() && !args[i + 1].starts_with("--")) {\n'
     '          used.push_back(++i);\n'
     '        }\n'
     '      }\n'
     '      continue;  // nobody\'s: passed on\n'
     '    }\n',
     'settings.cpp: retired names on the command line'),
    ('sbx_pc/src/base/settings_file.cpp',
     '    if (!setting) {\n'
     '      continue;  // one of ReXGlue\'s cvars or an old name\n'
     '    }\n',
     '    if (!setting) {\n'
     '      sbx::settings::Retired(key->name, path.filename().string());\n'
     '      continue;  // a removed setting, or nobody\'s\n'
     '    }\n',
     'settings_file.cpp: retired names in sbx.toml'),

    # Time: SBX's clock (guest/kernel/clock.h), not the SDK's.
    ('sbx_pc/src/game/threads_system.cpp',
     'uint64_t TimeBase() { return rex::chrono::Clock::QueryGuestTickCount(); }\n',
     'uint64_t TimeBase() { return guest::kernel::clock::TimeBase(); }\n',
     'threads_system.cpp: TimeBase from SBX\'s clock'),
    ('sbx_pc/src/game/threads_system.cpp',
     '#include <rex/chrono/clock.h>\n',
     '#include "guest/kernel/clock.h"\n',
     'threads_system.cpp: SBX\'s clock header'),

    # The measure build is gone (SBX_MEASURE).
    ('sbx_pc/src/app/main.cpp',
     '  measure::Start();\n',
     '',
     'app/main.cpp: no measures'),
    # Every setting SBX's own main() forced on is gone: so is the forcing.
    ('sbx_pc/src/app/main.cpp',
     '// What step 6 needs: every import, thread, handle and page the game uses\n'
     "// answered by SBX, the main thread SBX's, the title in SBX's memory, the\n"
     "// audio mixer on an SBX thread, SBX's input and the system calls ReXGlue's\n"
     '// XAM answered.\n'
     'struct Forced {\n'
     '  const char* name;\n'
     '  const char* value;\n'
     '};\n'
     'constexpr Forced kForced[] = {\n'
     '    {"sbx_kernel_helpers", "true"}, {"sbx_kernel_sync", "true"},\n'
     '    {"sbx_kernel_tls", "true"},     {"sbx_kernel_threads", "true"},\n'
     '    {"sbx_kernel_handles", "true"}, {"native_files", "true"},\n'
     '    {"sbx_start_up", "true"},       {"native_start_up", "true"},\n'
     '    {"sbx_image_map", "on"},        {"sbx_memory", "true"},\n'
     '    {"sbx_audio_output", "true"},   {"sbx_input", "true"},\n'
     '    {"sbx_system_offline", "true"},\n'
     '};\n'
     '\n',
     '',
     'app/main.cpp: the forced settings table'),
    ('sbx_pc/src/app/main.cpp',
     '  app::ForceSettings();\n',
     '',
     'app/main.cpp: no settings to force'),
    # Vulkan's headers from thirdparty/Vulkan-Headers, with the defines the SDK's header gave.
    ('sbx_pc/src/renderer/vulkan/vulkan_functions.h',
     '// Through the SDK\'s Vulkan header, so every Vulkan include in the build\n'
     '// agrees on its defines (no prototypes, beta extensions, Wayland and XCB):\n'
     '// the shader translator\'s headers use the C++ bindings.\n'
     '#include <rex/ui/vulkan/api.h>\n',
     '// No prototypes (Vulkan is loaded at run time) and the beta extensions:\n'
     '// every Vulkan include in the build agrees (cmake/thirdparty.cmake defines\n'
     '// them for the whole engine too).\n'
     '#ifndef VK_NO_PROTOTYPES\n'
     '#define VK_NO_PROTOTYPES\n'
     '#endif\n'
     '#ifndef VK_ENABLE_BETA_EXTENSIONS\n'
     '#define VK_ENABLE_BETA_EXTENSIONS\n'
     '#endif\n'
     '#include <vulkan/vulkan.h>\n',
     'vulkan_functions.h: Vulkan-Headers, not the SDK\'s header'),
    # The vector unit's flush-to-zero scope: SBX's float mode's host calls.
    ('sbx_pc/src/game/matrix_math.cpp',
     '  using Fpscr = rex::ppc::FPSCRRegister;\n'
     '  FlushToZero() : saved_(Fpscr::Platform::getcsr()) {\n'
     '    Fpscr::Platform::setcsr(saved_ | uint32_t(Fpscr::FlushMask));\n'
     '  }\n'
     '  ~FlushToZero() { Fpscr::Platform::setcsr(saved_); }\n',
     '  using Fpscr = guest::FloatMode;\n'
     '  FlushToZero() : saved_(Fpscr::getcsr()) {\n'
     '    Fpscr::setcsr(saved_ | uint32_t(Fpscr::kFlushMask));\n'
     '  }\n'
     '  ~FlushToZero() { Fpscr::setcsr(saved_); }\n',
     'matrix_math.cpp: flush to zero on guest::FloatMode'),
]

# ---------------------------------------------------------------- the SDK halves (C12)
# The parts of SBX's kernel, memory, audio, input and overlay files that only served ReXGlue's
# runtime (its handles, its import answers, its window, its cvars). In the build with SBX's own
# main() each already answered false, null or stopped; here they go. What still names an import
# SBX can't answer becomes guest::kernel::Unanswered (cut.py's stop_sdk_imports).

PATCHES += [
    # --- thread_imports.cpp: every handle SBX's; no notes for objects ReXGlue held.
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''// Every call on one of SBX's objects (by handle, by object, or the current
// thread's pseudo handle on an SBX thread) is SBX's. With --sbx_kernel_handles
// SBX's table also holds the game's events and timers, and a handle no table
// holds gets ReXGlue's answer for a dead handle from SBX; the objects
// ReXGlue still holds (its own threads, and with the handles group off the
// events, timers and its XAM and file handles) go to ReXGlue as before.
''',
     '''// SBX's table holds every object the game makes (threads, events, timers); a
// handle it doesn't hold gets the kernel's answer for a dead handle. A call on
// an object SBX doesn't hold (by object, or the current thread's pseudo handle
// on a thread SBX didn't make) stops the game (Unanswered).
''',
     'thread_imports.cpp: what the file answers'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '#include "guest/kernel/threads.h"\n',
     '#include "guest/kernel/threads.h"\n#include "guest/kernel/title.h"\n',
     'thread_imports.cpp: the object types from title.h'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''// Whether the handle is SBX's to answer: in SBX's range (even when it's no
// longer live), the pseudo handle on one of SBX's threads, or with the
// handles group on any handle ReXGlue's table doesn't hold (its answer for a
// dead handle).
bool SbxHandle(uint32_t handle) {
  if (handles::IsSbxHandle(handle) ||
      (handle == handles::kCurrentThreadHandle && threads::Current() != nullptr)) {
    return true;
  }
  if (!Answers(Group::kHandles) || handle == handles::kCurrentThreadHandle) {
    return false;
  }
  return handle == handles::kCurrentProcessHandle || !handle_link::SdkHolds(handle);
}
''',
     '''// Whether the handle is SBX's to answer: every handle (one SBX's table
// doesn't hold gets the answer for a dead handle) but the current thread's
// pseudo handle on a thread SBX didn't make.
bool SbxHandle(uint32_t handle) {
  if (handles::IsSbxHandle(handle)) {
    return true;
  }
  return handle != handles::kCurrentThreadHandle || threads::Current() != nullptr;
}
''',
     'thread_imports.cpp: SbxHandle without ReXGlue\'s table'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''    case handles::Kind::kEvent: return handle_link::EventObjectType();
    case handles::Kind::kTimer: return handle_link::TimerObjectType();
''',
     '''    case handles::Kind::kEvent: return title::EventObjectType();
    case handles::Kind::kTimer: return title::TimerObjectType();
''',
     'thread_imports.cpp: the object types from title.h'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''// A ReXGlue answer on an object ReXGlue still holds, called from one of SBX's
// threads with the handles group on: said once per import.
void NoteSdkObject(const char* import, const PPCContext& ctx) {
  if (Answers(Group::kHandles) && threads::Current() != nullptr) {
    handle_link::NoteSdkAnswer(import, uint32_t(ctx.lr));
  }
}

''',
     '',
     'thread_imports.cpp: NoteSdkObject'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '    NoteSdkObject("NtClose", ctx);\n', '', 'thread_imports.cpp: NtClose\'s note'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '    NoteSdkObject("ObReferenceObjectByHandle", ctx);\n', '',
     'thread_imports.cpp: ObReferenceObjectByHandle\'s note'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '    NoteSdkObject("ObDereferenceObject", ctx);\n', '',
     'thread_imports.cpp: ObDereferenceObject\'s note'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '    NoteSdkObject("NtDuplicateObject", ctx);\n', '',
     'thread_imports.cpp: NtDuplicateObject\'s note'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''    NoteSdkObject("NtWaitForSingleObjectEx", ctx);
    if (PrepareSdkWait(ctx.r5, "NtWaitForSingleObjectEx")) {
      ctx.r3.u64 = kStatusUserApc;
      return;
    }
''',
     '',
     'thread_imports.cpp: NtWaitForSingleObjectEx\'s note and ReXGlue\'s wait'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '// its count, as ReXGlue\'s table does.\n',
     '// its count, as the kernel\'s table does.\n',
     'thread_imports.cpp: NtDuplicateObject\'s comment'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''// XamLoaderTerminateTitle (): doesn't return. ReXGlue ends its own threads;
// called on one of SBX's, that thread ends too (ReXGlue's answer would
// return there). With SBX's own main() the title's end ends the program, as
// ReXGlue's app quit when its main thread ended.
''',
     '''// XamLoaderTerminateTitle (): doesn't return. The title's end ends the
// program; called on one of SBX's threads, that thread ends too.
''',
     'thread_imports.cpp: XamLoaderTerminateTitle\'s comment'),
    ('sbx_pc/src/guest/kernel/thread_imports.cpp',
     '''  app::Quit();
  if (threads::Current() != nullptr) {
    SBX_LOG_INFO("kernel: the title ends (XamLoaderTerminateTitle from 0x{:08X})",
                 uint32_t(ctx.lr));
    threads::ExitCurrent(0);
''',
     '''  app::Quit();
  if (threads::Current() != nullptr) {
    threads::ExitCurrent(0);
''',
     'thread_imports.cpp: XamLoaderTerminateTitle logs once'),

    # --- event_imports.cpp: no handle is ReXGlue's.
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '// ObReferenceObjectByHandle). The answers are ReXGlue\'s:\n',
     '// ObReferenceObjectByHandle). The answers:\n',
     'event_imports.cpp: the answers'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '''// A handle ReXGlue's table still holds goes to ReXGlue; any other handle gets
// STATUS_INVALID_HANDLE, as ReXGlue answers a dead one.
''',
     '''// A handle that isn't a live object of the call's kind gets
// STATUS_INVALID_HANDLE.
''',
     'event_imports.cpp: handles SBX doesn\'t hold'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '#include "guest/kernel/threads.h"\n',
     '#include "guest/kernel/threads.h"\n#include "guest/kernel/title.h"\n',
     'event_imports.cpp: the object types from title.h'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '  event->block = AllocateObject(sizeof(DispatcherHeader), handle_link::EventObjectType());\n',
     '  event->block = AllocateObject(sizeof(DispatcherHeader), title::EventObjectType());\n',
     'event_imports.cpp: the event type from title.h'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     'handle_link::TimerObjectType()',
     'title::TimerObjectType()',
     'event_imports.cpp: the timer type from title.h'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '// A new object\'s block, zeroed (as ReXGlue\'s kernel makes its objects), with\n',
     '// A new object\'s block, zeroed (as the kernel makes its objects), with\n',
     'event_imports.cpp: AllocateObject\'s comment'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '''// Whether ReXGlue answers a call by handle: it holds the object. Said once
// per import when it happens on one of SBX's threads.
bool ToSdk(uint32_t handle, const char* import, const PPCContext& ctx) {
  if (handles::IsSbxHandle(handle) || !handle_link::SdkHolds(handle)) {
    return false;
  }
  if (threads::Current() != nullptr) {
    handle_link::NoteSdkAnswer(import, uint32_t(ctx.lr));
  }
  return true;
}

''',
     '',
     'event_imports.cpp: ToSdk (ReXGlue held no handle)'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '// Opens a named object of `kind` as ReXGlue does: one more count on its\n',
     '// Opens a named object of `kind` as the kernel does: one more count on its\n',
     'event_imports.cpp: OpenNamed\'s comment'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '''  if (ToSdk(handle, "NtSetEvent", ctx)) {
    static constinit SdkImport sdk{"NtSetEvent"};
    sdk.Get()(ctx, base);
    return;
  }
''',
     '',
     'event_imports.cpp: NtSetEvent\'s ReXGlue half'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '''  if (ToSdk(handle, "NtClearEvent", ctx)) {
    static constinit SdkImport sdk{"NtClearEvent"};
    sdk.Get()(ctx, base);
    return;
  }
''',
     '',
     'event_imports.cpp: NtClearEvent\'s ReXGlue half'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '''  if (ToSdk(handle, "NtSetTimerEx", ctx)) {
    static constinit SdkImport sdk{"NtSetTimerEx"};
    sdk.Get()(ctx, base);
    return;
  }
''',
     '',
     'event_imports.cpp: NtSetTimerEx\'s ReXGlue half'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '''  if (ToSdk(handle, "NtCancelTimer", ctx)) {
    static constinit SdkImport sdk{"NtCancelTimer"};
    sdk.Get()(ctx, base);
    return;
  }
''',
     '',
     'event_imports.cpp: NtCancelTimer\'s ReXGlue half'),
    ('sbx_pc/src/guest/kernel/event_imports.cpp',
     '    SBX_LOG_ERROR("kernel: NtSetTimerEx with a routine from a thread ReXGlue made (0x{:08X}); "\n',
     '    SBX_LOG_ERROR("kernel: NtSetTimerEx with a routine from a thread SBX didn\'t make (0x{:08X}); "\n',
     'event_imports.cpp: the routine\'s thread'),

    # --- sync.h / sync.cpp: no waits are ReXGlue's.
    ('sbx_pc/src/guest/kernel/sync.h',
     '''// What stays ReXGlue's in this group: every wait or call by handle on
// anything but SBX's threads (NtWaitForSingleObjectEx and the Nt*Event calls:
// ReXGlue's XAM and file calls complete requests by setting events through
// its handle table), waits on ReXGlue's own thread objects, and alertable
// waits and delays on threads ReXGlue made (queued calls are its per-thread
// queue there). With --sbx_kernel_threads on, SBX's thread objects are
// waitable here too (signalled when the thread ends), and alertable waits and
// delays on SBX's threads run their queued calls (threads.h). With
// --sbx_kernel_handles on, the events and timers the game makes by handle
// are SBX's (handles.h) and waited on here.
''',
     '''// SBX's thread objects are waitable here too (signalled when the thread
// ends), and alertable waits and delays on SBX's threads run their queued
// calls (threads.h). The events and timers the game makes by handle are SBX's
// (handles.h) and waited on here.
''',
     'sync.h: what the group holds'),
    ('sbx_pc/src/guest/kernel/sync.h',
     '''// Whether an import's alertable wait on SBX's objects is alertable: on SBX's
// threads; on ReXGlue's the first is logged and the wait isn't (ReXGlue's
// queued calls are its own).
bool AlertableWait(const char* import, uint32_t alertable);
// Before ReXGlue's wait on one of its own objects (`alertable` the import's
// register): on SBX's threads ReXGlue can't run the queued calls, so those
// already queued run now (true: the answer is STATUS_USER_APC) or the wait
// goes to ReXGlue unalertable (the first is logged).
bool PrepareSdkWait(PPCRegister& alertable, const char* import);
''',
     '''// Whether an import's alertable wait on SBX's objects is alertable: on SBX's
// threads; on any other the first is logged and the wait isn't (it has no
// queued calls).
bool AlertableWait(const char* import, uint32_t alertable);
''',
     'sync.h: PrepareSdkWait'),
    ('sbx_pc/src/guest/kernel/sync.cpp',
     '''    case kThreadObject: return true && threads::FromObject(object) != nullptr;
    // Only SBX's timers have an object in guest memory (ReXGlue's are host
    // timers).
    case kNotificationTimer:
    case kSynchronizationTimer: return Answers(Group::kHandles);
''',
     '''    case kThreadObject: return threads::FromObject(object) != nullptr;
    case kNotificationTimer:
    case kSynchronizationTimer: return true;
''',
     'sync.cpp: IsSyncObject without the groups'),
    ('sbx_pc/src/guest/kernel/sync.cpp',
     '''// Alertable waits on SBX's objects from a thread ReXGlue made can't run
// ReXGlue's queued calls; nothing in SBX makes one, so the first is logged and
// the wait goes on unalertable. On SBX's own threads they're alertable.
''',
     '''// An alertable wait from a thread SBX didn't make (nothing in SBX makes one)
// has no queued calls to run: the first is logged and the wait goes on
// unalertable. On SBX's own threads they're alertable.
''',
     'sync.cpp: AlertableWait\'s comment'),
    ('sbx_pc/src/guest/kernel/sync.cpp',
     '''// ReXGlue's wait on its own object from one of SBX's threads: ReXGlue can't run
// this thread's queued calls (its alertable path wants its own thread), so the
// calls already queued run first and ReXGlue's wait isn't alertable. `alertable`
// is the import's alertable register; true when the calls ran (the answer is
// STATUS_USER_APC).
bool PrepareSdkWait(PPCRegister& alertable, const char* import) {
  threads::Thread* self = threads::Current();
  if (self == nullptr || alertable.u32 == 0) {
    return false;
  }
  if (threads::HasUserCalls(*self)) {
    threads::RunUserCalls(*self);
    return true;
  }
  static std::atomic<bool> noted{false};
  if (!noted.exchange(true)) {
    SBX_LOG_WARN("kernel: alertable {} on a ReXGlue object from an SBX thread: waited without "
                 "queued calls",
                 import);
  }
  alertable.u64 = 0;
  return false;
}

''',
     '',
     'sync.cpp: PrepareSdkWait'),
    ('sbx_pc/src/guest/kernel/sync.cpp',
     '''  if (!IsSyncObject(object)) {
    // One of ReXGlue's threads (or another object of its).
    if (PrepareSdkWait(ctx.r6, "KeWaitForSingleObject")) {
      ctx.r3.u64 = kStatusUserApc;
      return;
    }
    static constinit SdkImport sdk{"KeWaitForSingleObject"};
    sdk.Get()(ctx, base);
    return;
  }
''',
     '''  if (!IsSyncObject(object)) {
    Unanswered("KeWaitForSingleObject", ctx);
  }
''',
     'sync.cpp: KeWaitForSingleObject on an object SBX doesn\'t hold'),
    ('sbx_pc/src/guest/kernel/sync.cpp',
     '''  if (ours == 0) {
    if (PrepareSdkWait(ctx.r8, "KeWaitForMultipleObjects")) {
      ctx.r3.u64 = kStatusUserApc;
      return;
    }
    static constinit SdkImport sdk{"KeWaitForMultipleObjects"};
    sdk.Get()(ctx, base);
    return;
  }
  if (ours != count) {
    SBX_LOG_ERROR("kernel: KeWaitForMultipleObjects from 0x{:08X} mixes SBX's objects with "
                  "ReXGlue's threads; the game can't go on",
                  uint32_t(ctx.lr));
    std::abort();
  }
''',
     '''  if (ours != count) {
    Unanswered("KeWaitForMultipleObjects", ctx);
  }
''',
     'sync.cpp: KeWaitForMultipleObjects on objects SBX doesn\'t hold'),
    ('sbx_pc/src/guest/kernel/sync.cpp',
     '// runs the thread\'s queued calls: SBX\'s on SBX\'s threads, else ReXGlue\'s.\n',
     '// runs the thread\'s queued calls (from a thread SBX didn\'t make, it stops).\n',
     'sync.cpp: KeDelayExecutionThread\'s comment'),

    # --- threads.h / threads.cpp: SBX's call table is the only dispatch; no group switch.
    ('sbx_pc/src/guest/kernel/threads.h',
     '''//   process's thread list (ReXGlue's title process while ReXGlue still makes
//   threads of its own). The start routine runs through SBX's call table
//   where it has an entry, else ReXGlue's function table.
''',
     '''//   process's thread list. The start routine runs through SBX's call table.
''',
     'threads.h: the start routine'),
    ('sbx_pc/src/guest/kernel/threads.h',
     '''//
// While ReXGlue is linked each thread also carries ReXGlue's per-thread state
// (thread_link.h), so ReXGlue's answers that still run find its registers.
''',
     '',
     'threads.h: no per-thread state of ReXGlue\'s'),
    ('sbx_pc/src/guest/kernel/threads.h',
     '''// Whether SBX makes and answers the threads (the setting, with sync and TLS
// on; read once).
bool On();

''',
     '',
     'threads.h: On() (always, after the cut)'),
    ('sbx_pc/src/guest/kernel/threads.cpp',
     '''bool On() { return Answers(Group::kThreads); }

''',
     '',
     'threads.cpp: On() (always, after the cut)'),
    ('sbx_pc/src/guest/kernel/threads.cpp',
     '''// Through SBX's call table where it has the address, else ReXGlue's table.
''',
     '''// Through SBX's call table.
''',
     'threads.cpp: CallGuest\'s comment'),
    ('sbx_pc/src/guest/kernel/threads.cpp',
     '''  if (PPCFunc* function = thread_link::SdkFunction(address)) {
    function(ctx, base);
    return;
  }
''',
     '',
     'threads.cpp: no function table after the image'),

    # --- title.h / title.cpp: no function table (guest::CallIndirect reads the call table).
    ('sbx_pc/src/guest/kernel/title.h',
     '''// The title in SBX's guest memory (--sbx_memory, the cut's step 5): the
// image from the image map (ASSETS/IMAGE/SBX.image), the kernel's variables
// the image imports, the module record, the title and system processes, and
// the function table the generated code's indirect calls read. With it, every
// guest thread runs on SBX's memory and ReXGlue's is left to ReXGlue.
''',
     '''// The title in SBX's guest memory: the image from the image map
// (ASSETS/IMAGE/SBX.image), the kernel's variables the image imports, the
// module record, and the title and system processes.
''',
     'title.h: what the title is'),
    ('sbx_pc/src/guest/kernel/title.h',
     '''// Makes SBX's guest memory and puts the title in it, before any guest code
// runs (the image is loaded by ReXGlue and the game hasn't started). With
// --sbx_memory off, or its needs unmet, or anything missing, it logs why and
// the game stays on ReXGlue's memory. True when the game runs on SBX's.
''',
     '''// Makes SBX's guest memory and puts the title in it, before any guest code
// runs. Anything missing is logged and stops the game.
''',
     'title.h: Start'),
    ('sbx_pc/src/guest/kernel/title.h',
     '''// The function table's function for a code address (any function the game
// can call by address, the import thunks among them), or null: none there,
// or SBX's memory isn't made.
PPCFunc* TableFunction(uint32_t address);

''',
     '',
     'title.h: TableFunction'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '''constexpr uint32_t kThunkReserve = uint32_t(REX_THUNK_RESERVE_SIZE);
// The function table the indirect calls read: a host pointer per 4 bytes of
// code, right after the image (REX_LOOKUP_FUNC).
constexpr uint32_t kFunctionTable = kImageBase + kImageSize;
constexpr uint32_t kFunctionTableBytes = (kCodeSize + kThunkReserve) * 2;
''',
     '',
     'title.cpp: the function table\'s place'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '''  if (!MapImage(memory, map) || !FillFunctionTable(memory)) {
''',
     '''  if (!MapImage(memory, map)) {
''',
     'title.cpp: no function table to fill'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '''// The image's thread local slots: from the image map's header fields when it
// has them (key 0x00020104), else as ReXGlue's loader read them from
// default.xex (none without ReXGlue's runtime: an older map, logged).
''',
     '''// The image's thread local slots: from the image map's header fields (key
// 0x00020104); false for a map that has none (an older launcher's).
''',
     'title.cpp: ImageTls\'s comment'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '      continue;  // a function: the generated code calls SBX\'s or ReXGlue\'s answer by name\n',
     '      continue;  // a function: the game calls SBX\'s answer by name (__imp__<Name>)\n',
     'title.cpp: BindVariables\' comment'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '''  // Nothing else knows the title's thread local slots without ReXGlue's
  // loader: a map made before the launcher wrote them is refused here.
''',
     '''  // Nothing else knows the title's thread local slots: a map made before the
  // launcher wrote them is refused here.
''',
     'title.cpp: the slots\' comment'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '''    std::abort();
    SBX_LOG_ERROR("memory: the game stays on ReXGlue's memory (sbx_memory refused)");
    return false;
  }
''',
     '''    std::abort();
  }
''',
     'title.cpp: Start\'s line after the stop'),
    ('sbx_pc/src/guest/kernel/title.cpp',
     '''PPCFunc* TableFunction(uint32_t address) {
  Memory* memory = SbxMemory();
  if (memory == nullptr || address - kCodeBase >= kCodeSize + kThunkReserve || address % 4 != 0) {
    return nullptr;
  }
  PPCFunc* function = nullptr;
  std::memcpy(&function, memory->Translate(kFunctionTable) + uint64_t(address - kCodeBase) * 2,
              sizeof(function));
  return function;
}

''',
     '',
     'title.cpp: TableFunction'),

    # --- the audio output's driver: SBX's call table is the only dispatch.
    ('sbx_pc/src/audio/output_driver.cpp',
     '''// The render driver imports: XAudio's driver object (native_audio.cpp) and
// XAudio's mixer (the category volume calls) reach them. With the setting on
// SBX answers each as ReXGlue v0.10.0 does (xboxkrnl_audio.cpp): the same
''',
     '''// The render driver imports: XAudio's driver object and XAudio's mixer (the
// category volume calls) reach them. SBX answers each as ReXGlue v0.10.0 did
// (xboxkrnl_audio.cpp): the same
''',
     'output_driver.cpp: SBX\'s answers only'),
    ('sbx_pc/src/audio/output_driver.cpp',
     '''// STATUS_UNSUCCESSFUL. With the setting off ReXGlue answers, found once by
// name (the kernel imports' way, guest/kernel/imports.h).
''',
     '''// STATUS_UNSUCCESSFUL.
''',
     'output_driver.cpp: no answer of ReXGlue\'s'),
    ('sbx_pc/src/audio/output_driver.cpp',
     '''// A client's mixer, through SBX's call table where it has the address, else
// ReXGlue's function table.
''',
     '''// A client's mixer, through SBX's call table.
''',
     'output_driver.cpp: CallMixer\'s comment'),
    ('sbx_pc/src/audio/output_driver.cpp',
     '''  if (PPCFunc* function = guest::kernel::thread_link::SdkFunction(callback)) {
    function(ctx, base);
    return;
  }
''',
     '',
     'output_driver.cpp: no function table after the image'),
    ('sbx_pc/src/audio/output_driver.cpp',
     '''// Defines __imp__<name>: SBX's answer with the setting on, ReXGlue's
// otherwise; the measure build counts the call first (as SBX_KERNEL_IMPORT).
''',
     '''// Defines __imp__<name>: SBX's answer (as SBX_KERNEL_IMPORT).
''',
     'output_driver.cpp: the import macro\'s comment'),

    # --- the memory layer: SBX's page tables only.
    ('sbx_pc/src/game/memory_pages.cpp',
     '''// The rules are the console's (memory_page_ops.h), over the guest memory the
// game runs in: SBX's page tables with --sbx_memory (guest/memory.h), else
// ReXGlue's. Either way pages ours and the remaining direct kernel calls'
// (the graphics library's MmFreePhysicalMemory) are the same pages.
''',
     '''// The rules are the console's (memory_page_ops.h), over SBX's page tables
// (guest/memory.h).
''',
     'memory_pages.cpp: SBX\'s page tables'),
    ('sbx_pc/src/game/memory_pages.cpp',
     'using page_ops::SdkSpace;\n',
     '',
     'memory_pages.cpp: no SdkSpace'),
    ('sbx_pc/src/game/memory.h',
     '''namespace rex::memory {
class Memory;
}

''',
     '',
     'memory.h: the SDK\'s memory class'),
    ('sbx_pc/src/game/memory.h',
     '''// The SDK's guest memory (memory_system.cpp).
rex::memory::Memory* GuestMemory();

''',
     '',
     'memory.h: GuestMemory()'),
    ('sbx_pc/src/game/memory.h',
     '''// audio layer's buffers and handles): SBX's with --sbx_memory, else the
// SDK's system heap. 0 when there's none.
''',
     '''// audio layer's buffers and handles): SBX's system heap. 0 when there's none.
''',
     'memory.h: the system blocks'),
    ('sbx_pc/src/game/memory_page_ops.h',
     '// tables: SBX\'s (guest/memory.h, with --sbx_memory) or ReXGlue\'s. A `Space`\n',
     '// tables: SBX\'s (guest/memory.h). A `Space`\n',
     'memory_page_ops.h: SBX\'s page tables'),

    # --- car_voices.cpp: SBX's threads only; the host output called directly.
    ('sbx_pc/src/game/car_voices.cpp',
     '#include "audio/voices/voice_mixer.h"\n',
     '#include "audio/output.h"\n#include "audio/voices/voice_mixer.h"\n',
     'car_voices.cpp: the output'),
    ('sbx_pc/src/game/car_voices.cpp',
     '''// The C runtime's math for the reverb, on the calling thread's context (the
// game thread when the submix is made, the audio thread when a preset is
// taken; both are the SDK's threads). A thread without one gets a scratch
// context: the reverb's math reaches the runtime's error paths only for
// presets the game doesn't have.
PPCContext& MathContext() {
  // SBX's threads (ReXGlue's ThreadState isn't bound on them).
  if (auto* thread = guest::kernel::threads::Current()) {
    return guest::kernel::threads::ContextOf(*thread);
  }
  if (auto* state = rex::runtime::ThreadState::Get()) {
    return *state->context();
  }
''',
     '''// The C runtime's math for the reverb, on the calling thread's context (the
// game thread when the submix is made, the audio thread when a preset is
// taken; both SBX's threads). A thread without one gets a scratch context:
// the reverb's math reaches the runtime's error paths only for presets the
// game doesn't have.
PPCContext& MathContext() {
  if (auto* thread = guest::kernel::threads::Current()) {
    return guest::kernel::threads::ContextOf(*thread);
  }
''',
     'car_voices.cpp: SBX\'s thread context only'),
    ('sbx_pc/src/game/car_voices.cpp',
     '  const bool started = native_audio::StartHostOutput();\n',
     '  const bool started = audio::Output::Get().StartHostOutput();\n',
     'car_voices.cpp: the host output'),

    # --- the intro movie: skipped through SBX's input.
    ('sbx_pc/src/hooks/intro_movie.h',
     '''namespace rex::system {
class IInputSystem;
}

''',
     '',
     'intro_movie.h: no SDK input system'),
    ('sbx_pc/src/hooks/intro_movie.h',
     '''// Start-up (SbxApp::OnPostSetup).
void IntroMovie_Setup(const std::filesystem::path& data_root, rex::system::IInputSystem* input);
''',
     '''// Start-up (app/main.cpp).
void IntroMovie_Setup(const std::filesystem::path& data_root);
''',
     'intro_movie.h: Setup without an input system'),
    ('sbx_pc/src/hooks/intro_movie.cpp',
     '''#include <rex/input/input.h>
#include <rex/input/input_system.h>

''',
     '',
     'intro_movie.cpp: no SDK input'),
    ('sbx_pc/src/hooks/intro_movie.cpp',
     'constexpr uint16_t kSkipButtons = rex::input::X_INPUT_GAMEPAD_A | rex::input::X_INPUT_GAMEPAD_START;\n',
     'constexpr uint16_t kSkipButtons = input::kA | input::kStart;\n',
     'intro_movie.cpp: the skip buttons from input/pads.h'),
    ('sbx_pc/src/hooks/intro_movie.cpp',
     'rex::input::InputSystem* g_input = nullptr;\n',
     '',
     'intro_movie.cpp: no SDK input system'),
    ('sbx_pc/src/hooks/intro_movie.cpp',
     '''void IntroMovie_Setup(const std::filesystem::path& data_root, rex::system::IInputSystem* input) {
  g_data_root = data_root;
  // The SDK's default input system (rex::input::CreateDefaultInputSystem);
  // none with --sbx_input, whose input is read directly.
  g_input = static_cast<rex::input::InputSystem*>(input);
}
''',
     '''void IntroMovie_Setup(const std::filesystem::path& data_root) { g_data_root = data_root; }
''',
     'intro_movie.cpp: Setup without an input system'),
    # The display address through the GPU's register window (the GPU gone): the PC has no
    # window; the store went nowhere before the cut (the register stand-in) and goes now.
    ('sbx_pc/src/renderer/device_present.cpp',
     '// The display\'s surface address register through the GPU\'s register window\n'
     '// (written by the processor when the GPU is gone).\n'
     'constexpr uint32_t kDisplaySurfaceAddressWindow = 0x7FC86110;\n',
     '',
     'device_present.cpp: no register window'),
    ('sbx_pc/src/renderer/device_present.cpp',
     '    d.display_address = swap_address;\n'
     '    if ((d.flags_10929 & device_flags_10929::kNoGpu) != 0) {\n'
     '      // The GPU is gone: the processor sets it through the register window.\n'
     '      uint8_t* base = g.base;\n'
     '      REX_MM_STORE_U32(kDisplaySurfaceAddressWindow, address);\n'
     '    }\n',
     '    d.display_address = swap_address;\n'
     '    // With the GPU gone the library also writes it through the GPU\'s register\n'
     '    // window, which the PC doesn\'t have.\n',
     'device_present.cpp: no register window store'),
    # The program is SBX's own main() only: its header comments.
    ('sbx_pc/src/app/main.cpp',
     '// SBX PC\'s entry point when built with the CMake option SBX_OWN_MAIN (the\n'
     '// cut\'s step 6, docs/native-code.md "SBX\'s own main()"): no ReXGlue app,\n'
     '// runtime, kernel or function dispatcher is made. In order:\n',
     '// SBX PC\'s entry point. In order:\n',
     'app/main.cpp: the only entry point'),
    ('sbx_pc/src/app/main.cpp',
     '// - the settings this build needs forced on (each logged): SBX\'s kernel,\n'
     '//   memory, start-up, audio output, input and system answers;\n',
     '',
     'app/main.cpp: no forced settings'),
    ('sbx_pc/src/app/main.cpp',
     '// The ReXGlue library is still linked until the cut; what of it still runs is\n'
     '// listed in docs/native-code.md.\n',
     '',
     'app/main.cpp: no ReXGlue library'),
    ('sbx_pc/src/app/app.h',
     '// SBX PC\'s own program (app/main.cpp), built with the CMake option\n'
     '// SBX_OWN_MAIN (the cut\'s step 6): SBX\'s main(), with no ReXGlue app or\n'
     '// runtime made. What other files ask of it.\n',
     '// SBX PC\'s program (app/main.cpp): what other files ask of it.\n',
     'app/app.h: the only program'),
    ('sbx_pc/src/app/main.cpp',
     '  hooks::IntroMovie_Setup(assets, nullptr);\n',
     '  hooks::IntroMovie_Setup(assets);\n',
     'app/main.cpp: the intro\'s set-up'),

    # --- the window: SBX's own, titled by the app (app_window.* removed).
    ('sbx_pc/src/renderer/window.cpp',
     '#include "renderer/window.h"\n',
     '#include "renderer/window.h"\n\n#include "app/app.h"\n',
     'window.cpp: the app\'s window title'),
    ('sbx_pc/src/renderer/window.cpp',
     '  AppWindow_AdoptOurWindow(setup->window);\n',
     '  SDL_SetWindowTitle(setup->window, app::WindowTitle().c_str());\n',
     'window.cpp: the title app_window.cpp set'),
    ('sbx_pc/src/renderer/window.cpp',
     '''// The SDK's; ours follows it.
// The name and place ReXGlue's cvar had; base/log_sdk.cpp hands it on to the SDK.
''',
     '',
     'window.cpp: fullscreen is SBX\'s alone'),

    # --- the F4 overlay: SBX's settings only (no ReXGlue tab, no SDK cvars).
    ('sbx_pc/src/renderer/overlay.cpp',
     '''// ReXGlue's init-only cvars: saved and used from the next start.
std::map<std::string, std::string> g_next_start;
''',
     '',
     'overlay.cpp: no init-only cvars'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''constexpr std::array<const char*, 6> kTabs = {"Graphics", "Game",    "Overrides",
                                              "Logging",  "ReXGlue", "Renderer"};
''',
     '''constexpr std::array<const char*, 5> kTabs = {"Graphics", "Game", "Overrides", "Logging",
                                              "Renderer"};
''',
     'overlay.cpp: no ReXGlue tab'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''// One of our settings (base/settings.h) or one of ReXGlue's cvars (base/log_sdk.h).
struct Row {
  sbx::SettingBase* ours = nullptr;
  std::shared_ptr<const base::SdkFlag> sdk;
  Place place;
};

std::string_view RowName(const Row& row) {
  return row.ours ? row.ours->name() : std::string_view(row.sdk->name);
}

std::string_view RowDescription(const Row& row) {
  return row.ours ? row.ours->description() : std::string_view(row.sdk->description);
}

std::string RowDefault(const Row& row) {
  return row.ours ? row.ours->DefaultText() : row.sdk->default_value;
}

std::string RowValue(const Row& row) {
  if (row.ours) {
    return row.ours->ValueText();
  }
  return row.sdk->value ? row.sdk->value() : std::string();
}
''',
     '''// One of our settings (base/settings.h).
struct Row {
  sbx::SettingBase* ours = nullptr;
  Place place;
};

std::string_view RowName(const Row& row) { return row.ours->name(); }

std::string_view RowDescription(const Row& row) { return row.ours->description(); }

std::string RowDefault(const Row& row) { return row.ours->DefaultText(); }

std::string RowValue(const Row& row) { return row.ours->ValueText(); }
''',
     'overlay.cpp: rows are SBX\'s settings'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''// ReXGlue cvars our code reads, shown with ours. The rest go in the ReXGlue tab.
const std::map<std::string, Place, std::less<>>& SdkPlaces() {
  static const std::map<std::string, Place, std::less<>> kPlaces = {
      {"fullscreen", {"Graphics", "Window"}},
      {"audio_maxqframes", {"Game", "Audio"}},
      {"audio_mute", {"Game", "Audio"}},
      {"dump_shaders", {"Logging", "Renderer"}},
      {"log_bgm", {"Logging", "Game"}},
  };
  return kPlaces;
}

// ReXGlue cvars read once at startup whose lifecycle doesn't say so.
const std::set<std::string, std::less<>>& SdkStartOnly() {
  static const std::set<std::string, std::less<>> kStartOnly = {
      "gpu_plugin", "overlay_font"};
  return kStartOnly;
}

Place PlaceSdkFlag(const base::SdkFlag& entry) {
  if (auto it = SdkPlaces().find(entry.name); it != SdkPlaces().end()) {
    return it->second;
  }
  // Parts our renderer and audio replace: these change nothing, so hidden.
  static const std::set<std::string> kUnused = {
      "UI/Window", "Display",    "UI/Presenter", "UI/Vulkan", "UI/D3D12",
      "GPU",       "GPU/Vulkan", "GPU/D3D12",    "GPU/Shader", "Audio",
  };
  if (kUnused.count(entry.category)) {
    return {};
  }
  if (entry.category == "SBX") {
    // Ours, still defined through the SDK.
    return {"Game", "Other"};
  }
  return {"ReXGlue", entry.category};
}

// Ours, then ReXGlue's. Commands and SDK cvars named like ours are left out.
std::vector<Row> AllRows() {
''',
     '''std::vector<Row> AllRows() {
''',
     'overlay.cpp: no SDK cvars'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''  for (base::SdkFlag& entry : base::SdkFlags()) {
    if (sbx::settings::Find(entry.name)) {
      continue;
    }
    Place place = PlaceSdkFlag(entry);
    if (place.tab.empty()) {
      continue;
    }
    Row& row = rows.emplace_back();
    row.sdk = std::make_shared<const base::SdkFlag>(std::move(entry));
    row.place = std::move(place);
  }
  return rows;
}

bool AppliesOnRestart(const Row& row) {
  if (row.ours) {
    return row.ours->restart();
  }
  return SdkStartOnly().count(row.sdk->name) || row.sdk->restart;
}

bool InitOnly(const Row& row) {
  return row.sdk && row.sdk->init_only;
}

// Launch options win over the file.
bool FromLaunchOption(const Row& row) {
  sbx::SettingSource source = row.ours ? row.ours->source() : row.sdk->source;
  return source == sbx::SettingSource::kCommandLine ||
         source == sbx::SettingSource::kEnvironment;
}

// Init-only SDK cvars keep it for the next start; the rest are set now.
void Apply(const Row& row, const std::string& value) {
  std::string name(RowName(row));
  if (row.ours) {
    if (!row.ours->SetText(value, sbx::SettingSource::kRuntime)) {
      SBX_LOG_WARN("settings: {} = {} wasn't accepted", name, value);
      return;
    }
  } else if (InitOnly(row)) {
    std::string current = row.sdk->value ? row.sdk->value() : std::string();
    if (value == current) {
      g_next_start.erase(name);
    } else {
      g_next_start[name] = value;
    }
  } else if (!base::SetSdkFlag(name, value)) {
    SBX_LOG_WARN("settings: {} = {} wasn't accepted", name, value);
    return;
  }
  g_changed.insert(name);
  g_unsaved = true;
}
''',
     '''  return rows;
}

bool AppliesOnRestart(const Row& row) { return row.ours->restart(); }

// Launch options win over the file.
bool FromLaunchOption(const Row& row) {
  sbx::SettingSource source = row.ours->source();
  return source == sbx::SettingSource::kCommandLine ||
         source == sbx::SettingSource::kEnvironment;
}

void Apply(const Row& row, const std::string& value) {
  std::string name(RowName(row));
  if (!row.ours->SetText(value, sbx::SettingSource::kRuntime)) {
    SBX_LOG_WARN("settings: {} = {} wasn't accepted", name, value);
    return;
  }
  g_changed.insert(name);
  g_unsaved = true;
}
''',
     'overlay.cpp: no SDK cvars to apply'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''sbx::SettingType RowType(const Row& row) {
  return row.ours ? row.ours->type() : row.sdk->type;
}
''',
     '''sbx::SettingType RowType(const Row& row) { return row.ours->type(); }
''',
     'overlay.cpp: RowType'),
    # The settings split: ReXGlue's Input and Kernel groups are Game > Input and Game > Console
    # after the cut (cut.py's SETTING_PLACES); they stay the player's.
    ('sbx_pc/src/base/settings_scope.h',
     '    return group == "Title" || group == "Cars" || group == "Saves" || group == "Language" ||\n'
     '           group == "Audio" || group == "Achievements";\n',
     '    return group == "Title" || group == "Cars" || group == "Saves" || group == "Language" ||\n'
     '           group == "Audio" || group == "Achievements" || group == "Input" ||\n'
     '           group.starts_with("Input/") || group == "Console";\n',
     'settings_scope.h: Game > Input and Console the player\'s'),
    ('sbx_pc/src/base/settings_scope.h',
     '  if (tab == "ReXGlue") {\n'
     '    // Input and its subgroups (key binds); the console\'s language and country.\n'
     '    return group == "Input" || group.starts_with("Input/") || group == "Kernel";\n'
     '  }\n',
     '',
     'settings_scope.h: no ReXGlue tab'),
    ('sbx_pc/src/base/setting_choices.cpp',
     '  // ReXGlue\'s allowed values when log_level was its cvar.\n',
     '',
     'setting_choices.cpp: log_level\'s choices'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''  bool restart = AppliesOnRestart(row);
  bool init_only = InitOnly(row);
  auto next = g_next_start.find(name);
  bool pending = next != g_next_start.end();
''',
     '''  bool restart = AppliesOnRestart(row);
''',
     'overlay.cpp: FlagRow without init-only cvars'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''    ImGui::TextColored(kWarning, "%s%s", name.c_str(),
                       pending    ? " (next start)"
                       : init_only ? " (startup only)"
                                   : " (restart)");
''',
     '''    ImGui::TextColored(kWarning, "%s (restart)", name.c_str());
''',
     'overlay.cpp: FlagRow\'s restart mark'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''    if (init_only) {
      tip += "\\nRead once at startup: a change here is saved for the next start.";
    }
''',
     '',
     'overlay.cpp: FlagRow\'s init-only tip'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '  std::string value = pending ? next->second : RowValue(row);\n',
     '  std::string value = RowValue(row);\n',
     'overlay.cpp: FlagRow\'s value'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''        if (row.sdk && row.sdk->min) {
          number = std::max(number, int(*row.sdk->min));
        }
        if (row.sdk && row.sdk->max) {
          number = std::min(number, int(*row.sdk->max));
        }
''',
     '',
     'overlay.cpp: the SDK cvars\' limits'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''      if (row.sdk && !row.sdk->allowed.empty()) {
        if (ImGui::BeginCombo("##v", value.c_str())) {
          for (const std::string& option : row.sdk->allowed) {
            if (ImGui::Selectable(option.c_str(), option == value)) {
              Apply(row, option);
            }
          }
          ImGui::EndCombo();
        }
        break;
      }
''',
     '',
     'overlay.cpp: the SDK cvars\' choices'),
    ('sbx_pc/src/renderer/overlay.cpp',
     '''    auto next = g_next_start.find(name);
    std::string value = next != g_next_start.end() ? next->second : RowValue(row);
''',
     '''    std::string value = RowValue(row);
''',
     'overlay.cpp: SaveSettings without init-only cvars'),

    # --- the settings that were the SDK's cvars: SBX's alone (cut.py's move_settings moves them).
    ('sbx_pc/src/base/log.h',
     '''// line, at the level of the log_level setting (log.cpp). While ReXGlue is
// linked it names and opens the file and its own lines are forwarded into
// ours (log_sdk.cpp); nothing here uses the SDK.
''',
     '''// line, at the level of the log_level setting (log.cpp).
''',
     'log.h: no SDK log'),
    ('sbx_pc/src/base/log.cpp',
     '// The name and place ReXGlue\'s cvar had; log_sdk.cpp hands it on to the SDK.\n',
     '',
     'log.cpp: log_level is SBX\'s alone'),
    ('sbx_pc/src/base/settings.h',
     '''// A source never replaces a value a higher one set. These are not ReXGlue
// cvars: main.cpp filters them off the command line before ReXGlue's parser
// sees it, and base/log_sdk.cpp hands the value of one named like a ReXGlue
// cvar on to the SDK. See docs/native-code.md.
''',
     '''// A source never replaces a value a higher one set. See docs/native-code.md.
''',
     'settings.h: no SDK cvars'),
    ('sbx_pc/src/base/settings.h',
     '''// The command line, then the environment. Called once, before ReXGlue sees
// the command line.
''',
     '''// The command line, then the environment. Called once, at start.
''',
     'settings.h: ApplyLaunchOptions\' comment'),
    ('sbx_pc/src/input/keyboard.cpp',
     '''// The names and places ReXGlue's cvars had; base/log_sdk.cpp hands them on to
// the SDK, whose input system reads them while --sbx_input is off.
''',
     '''// The names the SDK's cvars had (old settings files keep working).
''',
     'keyboard.cpp: the input settings are SBX\'s alone'),
    ('sbx_pc/src/input/pads.cpp',
     '''// The names and places ReXGlue's cvars had; base/log_sdk.cpp hands them on to
// the SDK, whose input system reads them while --sbx_input is off.
''',
     '''// The names the SDK's cvars had (old settings files keep working).
''',
     'pads.cpp: the input settings are SBX\'s alone'),
    ('sbx_pc/src/audio/output.cpp',
     '''// The names and places ReXGlue's cvars had; base/log_sdk.cpp hands them on to
// the SDK too (its audio system read audio_maxqframes).
''',
     '''// The names the SDK's cvars had (old settings files keep working).
''',
     'output.cpp: the audio settings are SBX\'s alone'),
    ('sbx_pc/src/audio/output.cpp',
     '''// The argument word lives in the kernel's own heap, as the SDK kept it (the game's
// memory: ReXGlue's or SBX's with sbx_memory).
''',
     '''// The argument word lives in the kernel's own heap (SBX's memory), as the SDK
// kept it.
''',
     'output.cpp: the argument word\'s memory'),
    ('sbx_pc/src/guest/kernel/helpers.cpp',
     '''// The console settings the game asks for (ExGetXConfigSetting, XGetLanguage);
// handed on to ReXGlue's settings of the same name while it's linked.
''',
     '''// The console settings the game asks for (ExGetXConfigSetting, XGetLanguage).
''',
     'helpers.cpp: the console settings are SBX\'s alone'),
]
