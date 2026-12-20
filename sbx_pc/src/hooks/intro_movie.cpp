// The intro movie (--intro_movie), and skipping the boot splash (--skip_splash).
//
// INTRO plays when the title's UI movie (file 22557) first starts. The front
// end is frozen while it plays: every main-loop pass is render-only and the
// game's audio is paused. A or Start skips it; the front end stays frozen until
// the button is let go, so the same press isn't the title's start.
//
// --skip_splash makes Splash::Run's hand-over to the title on its first tick.
// Only skipping the animation would leave UiMovie::Run going and the boot on
// black. The movie still loads and is deleted by the game as usual.

#include "hooks/intro_movie.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/guest_types.h"
#include "game/title_screen.h"
#include "guest.h"
#include "input/pads.h"
#include "movies/movie.h"
#include "movies/player.h"
#include "renderer/renderer.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

SBX_SETTING_BOOL(intro_movie, false, "Game", "Title",
                 "Plays the INTRO movie before the title screen.");
SBX_SETTING_BOOL(skip_splash, false, "Game", "Title", "Skips the Genki logo and warning.");
SBX_SETTING_DECLARE(bool, skip_cutscenes);  // hooks/title_screen.cpp
SBX_SETTING_DECLARE(bool, log_boot_modes);

namespace {

// The logo and "press start" (Null_logo, Null_start, logo00, logo01).
constexpr uint32_t kTitleMovieFile = 22557;
constexpr uint32_t kFrontEndStatePointer = 0x8280DE38;
constexpr uint16_t kSkipButtons = input::kA | input::kStart;
constexpr uint32_t kUsers = 4;

enum class Stage {
  kWaiting,    // before the title's movie (the logos and the warning)
  kPlaying,    // the intro
  kReleasing,  // the intro is over; frozen until A and Start are let go
  kDone,
};

std::filesystem::path g_data_root;

std::atomic<Stage> g_stage{Stage::kWaiting};
uint16_t g_held = 0;  // A and Start as last read (main thread)
bool g_first_read = true;

// The UI movies' files by key (main thread).
std::unordered_map<uint32_t, uint32_t> g_files;

// Made and ended on the main thread; the render thread keeps its own
// reference while it draws.
std::mutex g_mutex;
std::shared_ptr<movies::Player> g_player;
// Opened when the title's movie file is opened, so its first frame is decoded
// (clock stopped) by the time the title starts (main thread).
std::shared_ptr<movies::Player> g_ready;
std::filesystem::path g_ready_file;

bool Logging() {
  return SBX_GET(log_boot_modes) && g_stage.load() != Stage::kDone;
}

uint16_t ReadButtons() {
  uint16_t held = 0;
  for (uint32_t user = 0; user < kUsers; user++) {
    input::State state;
    if (input::GetState(user, 0, &state) == input::kSuccess) {
      held |= uint16_t(state.gamepad.buttons & kSkipButtons);
    }
  }
  return held;
}

// INTRO, any extension, case ignored: ADDON_DATA/LANGUAGE/<code>/MOVIE for the
// cutscenes' language, else PATCH_DATA/TXR/MOVIE.
std::filesystem::path FindIntro() {
  std::filesystem::path localized = movies::movie::FindLocalized(g_data_root, "INTRO");
  if (!localized.empty()) {
    return localized;
  }
  auto upper = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return char(std::toupper(c)); });
    return s;
  };
  std::error_code error;
  std::filesystem::path at = sbx::launch::LayerParent(g_data_root, "PATCH_DATA");
  for (const char* part : {"PATCH_DATA", "TXR", "MOVIE"}) {
    std::filesystem::path next;
    for (const auto& entry : std::filesystem::directory_iterator(at, error)) {
      if (entry.is_directory(error) && upper(entry.path().filename().string()) == part) {
        next = entry.path();
        break;
      }
    }
    if (next.empty()) {
      return {};
    }
    at = next;
  }
  std::vector<std::filesystem::path> found;
  for (const auto& entry : std::filesystem::directory_iterator(at, error)) {
    if (entry.is_regular_file(error) && upper(entry.path().stem().string()) == "INTRO") {
      found.push_back(entry.path());
    }
  }
  std::sort(found.begin(), found.end());
  return found.empty() ? std::filesystem::path() : found.front();
}

bool IntroWanted() { return SBX_GET(intro_movie) && !SBX_GET(skip_cutscenes); }

// Opens the intro into g_ready (its clock stopped); false when it can't play.
bool OpenIntro() {
  if (g_ready) {
    return true;
  }
  std::filesystem::path file = FindIntro();
  if (file.empty()) {
    SBX_LOG_ERROR("intro movie: no INTRO movie in the language's MOVIE folder or "
                  "PATCH_DATA/TXR/MOVIE; the title follows");
    return false;
  }
  std::string error;
  std::shared_ptr<movies::Player> player = movies::Player::Open(file, &error);
  if (!player) {
    SBX_LOG_ERROR("intro movie: {} {}; the title follows", file.string(), error);
    return false;
  }
  g_ready = std::move(player);
  g_ready_file = file;
  return true;
}

void StartIntro() {
  if (!OpenIntro()) {
    g_stage = Stage::kDone;
    return;
  }
  std::shared_ptr<movies::Player> player = std::move(g_ready);
  const std::filesystem::path file = g_ready_file;
  SBX_LOG_INFO("intro movie: {} ({}) plays before the title", file.string(), player->Codecs());
  player->Start();
  movies::SetSounding(player.get());
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_player = std::move(player);
  }
  g_stage = Stage::kPlaying;
}

void EndIntro(bool skipped) {
  movies::SetSounding(nullptr);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_player.reset();
  }
  g_stage = Stage::kReleasing;
  SBX_LOG_INFO("intro movie: {}", skipped ? "skipped" : "over");
}

}  // namespace

namespace hooks {

void IntroMovie_Setup(const std::filesystem::path& data_root) { g_data_root = data_root; }

void IntroMovie_OnUiMovieOpened(uint32_t key, uint32_t file) {
  g_files[key] = file;
  if (Logging()) {
    SBX_LOG_INFO("boot modes: UI movie key {} opened with file {}", key, file);
  }
  // The intro opened ahead, so the title's first tick can hand straight over.
  if (file == kTitleMovieFile && g_stage.load() == Stage::kWaiting && IntroWanted()) {
    OpenIntro();
  }
}

void IntroMovie_OnUiMovieStarted(uint32_t key) {
  auto it = g_files.find(key);
  uint32_t file = it == g_files.end() ? 0 : it->second;
  if (Logging()) {
    SBX_LOG_INFO("boot modes: UI movie key {} (file {}) started", key, file);
  }
  if (file != kTitleMovieFile || g_stage.load() != Stage::kWaiting) {
    return;
  }
  if (IntroWanted()) {
    StartIntro();
  } else {
    g_ready.reset();
    g_stage = Stage::kDone;
  }
}

void IntroMovie_OnPass() {
  Stage stage = g_stage.load();
  if (stage != Stage::kPlaying && stage != Stage::kReleasing) {
    return;
  }
  uint16_t held = ReadButtons();
  uint16_t pressed = g_first_read ? 0 : uint16_t(held & ~g_held);
  g_held = held;
  g_first_read = false;
  if (stage == Stage::kPlaying) {
    bool ended;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      ended = !g_player || g_player->Ended();
    }
    if (pressed || ended) {
      EndIntro(!ended);
    }
  } else if (!held) {
    g_stage = Stage::kDone;
  }
}

bool IntroMovie_HoldsGame() {
  Stage stage = g_stage.load();
  return stage == Stage::kPlaying || stage == Stage::kReleasing;
}

void IntroMovie_Draw(uint8_t* base, uint32_t device) {
  if (g_stage.load() != Stage::kPlaying) {
    return;
  }
  std::shared_ptr<movies::Player> player;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    player = g_player;
  }
  if (!player) {
    return;
  }
  if (const movies::Frame* frame = player->CurrentFrame()) {
    renderer::Renderer_DrawMovie(base, device, frame->width, frame->height, frame->y.data(),
                                 frame->u.data(), frame->v.data());
  } else {
    // No frame decoded yet: black, not the frozen title behind it.
    static const std::vector<uint8_t> black_y(16 * 16, 0), black_uv(8 * 8, 128);
    renderer::Renderer_DrawMovie(base, device, 16, 16, black_y.data(), black_uv.data(),
                                 black_uv.data());
  }
}

bool IntroMovie_HoldsGameAudio() {
  return IntroMovie_HoldsGame();
}

}  // namespace hooks

void hooks::SplashRun(guest::Guest& g, uint32_t step) {
  PPCContext& ctx = g.ctx;
  uint8_t* base = g.base;
  ctx.r3.u64 = step;
  if (!SBX_GET(skip_splash)) {
    game::SplashRun(g, guest::At<guest::u32_be>(step));
    return;
  }
  static bool logged = false;
  if (!logged) {
    logged = true;
    SBX_LOG_INFO("intro movie: the boot splash (Genki logo, warning) skipped (--skip_splash)");
  }
  const uint32_t state = guest::LoadU32(base, kFrontEndStatePointer);
  guest::StoreU32(base, state + 8, uint32_t(-1));
  guest::StoreU32(base, state + 12, 5);
  guest::StoreU32(base, ctx.r3.u32, 0);
}

// Splash::Run (sub_8221EC18): r3 the splash step (+0: its animation started).
// The hand-over: [0x8280DE38] +8 = -1, +12 = 5, and the step's +0 cleared.
extern "C" GUEST_FUNC(sub_8221EC18) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::SplashRun(g, ctx.r3.u32);
}
