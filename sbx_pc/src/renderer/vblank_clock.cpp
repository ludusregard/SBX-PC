#include "renderer/vblank_clock.h"

#include "base/log.h"
#include "subtick/frame_pacer.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace renderer::vblank_clock {

#ifdef _WIN32

namespace {

using Clock = std::chrono::steady_clock;

// The display driver's vertical blank wait (gdi32's D3DKMT calls, the
// public kernel-mode thunk structures), looked up at run time.
using KmtHandle = UINT;
struct KmtOpenAdapterFromHdc {
  HDC hdc;
  KmtHandle adapter;
  LUID adapter_luid;
  UINT source;
};
struct KmtCloseAdapter {
  KmtHandle adapter;
};
struct KmtWaitForVerticalBlankEvent {
  KmtHandle adapter;
  KmtHandle device;
  UINT source;
};
using OpenAdapterFromHdc = LONG(APIENTRY*)(KmtOpenAdapterFromHdc*);
using CloseAdapter = LONG(APIENTRY*)(const KmtCloseAdapter*);
using WaitForVerticalBlankEvent = LONG(APIENTRY*)(const KmtWaitForVerticalBlankEvent*);

std::atomic<HWND> g_window{nullptr};
std::atomic<float> g_refresh{0.0f};
std::once_flag g_started;

void Run() {
  HMODULE gdi = LoadLibraryW(L"gdi32.dll");
  auto open = gdi ? reinterpret_cast<OpenAdapterFromHdc>(
                        GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc"))
                  : nullptr;
  auto close =
      gdi ? reinterpret_cast<CloseAdapter>(GetProcAddress(gdi, "D3DKMTCloseAdapter")) : nullptr;
  auto wait = gdi ? reinterpret_cast<WaitForVerticalBlankEvent>(
                        GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent"))
                  : nullptr;
  if (!open || !close || !wait) {
    SBX_LOG_WARN("renderer: vblank clock: no vertical blank wait in gdi32; frames keep the "
                 "pacer's own clock");
    return;
  }
  HMONITOR monitor = nullptr;
  KmtWaitForVerticalBlankEvent target{};
  bool opened = false;
  // The last 32 times between blanks, and the steady estimate of the last.
  std::array<int64_t, 32> intervals{};
  size_t interval_count = 0;
  Clock::time_point last{}, estimate{};
  bool logged = false, logged_off_rate = false;
  uint32_t failures = 0;
  for (;;) {
    HWND window = g_window.load(std::memory_order_relaxed);
    HMONITOR now_on = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
    if (!opened || now_on != monitor) {
      if (opened) {
        KmtCloseAdapter closing{target.adapter};
        close(&closing);
        opened = false;
      }
      monitor = now_on;
      interval_count = 0;
      last = estimate = {};
      MONITORINFOEXW info{};
      info.cbSize = sizeof(info);
      HDC dc = GetMonitorInfoW(monitor, &info) ? CreateDCW(info.szDevice, nullptr, nullptr, nullptr)
                                               : nullptr;
      KmtOpenAdapterFromHdc adapter{};
      adapter.hdc = dc;
      opened = dc && open(&adapter) == 0;
      if (dc) {
        DeleteDC(dc);
      }
      if (!opened) {
        if (failures++ == 0) {
          SBX_LOG_WARN("renderer: vblank clock: can't open the display's adapter; retrying");
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
        continue;
      }
      target = {adapter.adapter, 0, adapter.source};
    }
    if (wait(&target) != 0) {
      if (failures++ == 0) {
        SBX_LOG_WARN("renderer: vblank clock: the vertical blank wait failed; retrying");
      }
      KmtCloseAdapter closing{target.adapter};
      close(&closing);
      opened = false;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    const Clock::time_point now = Clock::now();
    if (last != Clock::time_point{}) {
      intervals[interval_count++ % intervals.size()] = (now - last).count();
    }
    last = now;
    const float hz = g_refresh.load(std::memory_order_relaxed);
    if (hz <= 0.0f || interval_count < 8) {
      continue;
    }
    // The median time between blanks; none noted when it isn't the
    // display's rate (variable refresh, blanks missed or doubled), so the
    // pacer's times go stale and it keeps its own clock.
    std::array<int64_t, 32> sorted = intervals;
    const size_t n = std::min(interval_count, sorted.size());
    std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.begin() + n);
    const int64_t period = sorted[n / 2];
    const int64_t expected =
        std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz))
            .count();
    if (period <= 0 || std::abs(period - expected) > expected / 20) {
      if (!logged_off_rate && interval_count >= intervals.size()) {
        logged_off_rate = true;
        SBX_LOG_INFO("renderer: vblank clock: the display's refreshes are {:.3f} ms apart, not "
                     "its {:.3f} Hz (variable refresh?); frames keep the pacer's own clock",
                     std::chrono::duration<double, std::milli>(Clock::duration(period)).count(),
                     hz);
      }
      continue;
    }
    // A steady estimate: the thread wakes a little after each blank, by a
    // varying amount.
    if (estimate == Clock::time_point{}) {
      estimate = now;
    } else {
      const int64_t blanks = std::max<int64_t>(((now - estimate).count() + period / 2) / period, 1);
      const Clock::time_point predicted = estimate + Clock::duration(blanks * period);
      const int64_t error = (now - predicted).count();
      estimate = std::abs(error) < period / 4 ? predicted + Clock::duration(error / 8) : now;
    }
    subtick::GetFramePacer().NoteVblank(estimate, Clock::duration(period));
    if (!logged) {
      logged = true;
      SBX_LOG_INFO("renderer: vblank clock: the display's refreshes {:.3f} ms apart",
                   std::chrono::duration<double, std::milli>(Clock::duration(period)).count());
    }
  }
}

}  // namespace

void Follow(SDL_Window* window, float refresh_hz, bool wanted) {
  HWND hwnd = window ? static_cast<HWND>(SDL_GetPointerProperty(
                           SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                           nullptr))
                     : nullptr;
  g_window.store(hwnd, std::memory_order_relaxed);
  g_refresh.store(refresh_hz, std::memory_order_relaxed);
  if (wanted) {
    // Runs until the game closes; it touches only atomics and the pacer.
    std::call_once(g_started, [] { std::thread(Run).detach(); });
  }
}

#else

void Follow(SDL_Window*, float, bool) {}

#endif

}  // namespace renderer::vblank_clock
