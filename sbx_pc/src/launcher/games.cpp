#include "launcher/games.h"

#include "launcher/game_data.h"
#include "launcher/paths.h"

#include <algorithm>
#include <future>
#include <memory>
#include <system_error>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace launcher {

std::vector<GameFolder> ListGames(const std::filesystem::path& root) {
  std::vector<GameFolder> games;
  std::error_code ec;
  for (auto it = std::filesystem::directory_iterator(root, ec);
       !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    if (!it->is_directory(ec) || name.empty() || name[0] == '_' ||
        !std::filesystem::exists(it->path() / "game.xml", ec)) {
      continue;
    }
    GameFolder game;
    game.folder = it->path();
    if (ReadGameManifest(game.folder / "game.xml", game.game, game.error)) {
      std::string ignored;
      ReadInstallManifest(game.folder / "install.xml", game.install, ignored);
    }
    games.push_back(std::move(game));
  }
  std::sort(games.begin(), games.end(),
            [](const GameFolder& a, const GameFolder& b) { return a.folder < b.folder; });
  return games;
}

std::vector<std::string> EngineArguments(const GameFolder& game, const LaunchOptions& options) {
  std::vector<std::string> args = {"--game-root=" + Utf8(game.folder),
                                   "--assets=" + Utf8(game.folder / game.game.content)};
  std::error_code ec;
  for (const char* layer : {"PATCH_DATA", "ADDON_DATA"}) {
    if (std::filesystem::is_directory(game.folder / layer, ec)) {
      args.push_back("--content=" + Utf8(game.folder / layer));
    }
  }
  args.push_back("--mod-list=" + Utf8(ModListFile(game)));
  if (!options.course_source.empty()) {
    args.push_back("--course-source=" + options.course_source);
  }
  if (!options.settings.empty()) {
    args.push_back("--settings=" + Utf8(options.settings));
  }
  if (!options.profile.empty()) {
    args.push_back("--profile=" + Utf8(options.profile));
  }
  return args;
}

std::filesystem::path AddonDataFolder(const GameFolder& game) {
  std::error_code ec;
  if (std::filesystem::is_directory(game.folder / "ADDON_DATA", ec)) {
    return game.folder / "ADDON_DATA";
  }
  return game.folder / PathFromUtf8(game.game.content) / "ADDON_DATA";
}

std::filesystem::path ModListFile(const GameFolder& game) {
  return (game.folder / PathFromUtf8(game.game.engine)).parent_path() / "mods.xml";
}

mods::Paths ModPaths(const GameFolder& game) {
  return {AddonDataFolder(game), ModListFile(game), game.folder / "TABLES.xml",
          game.folder / PathFromUtf8(game.game.content) / PathFromUtf8(kImageTablesFolder)};
}

namespace {

bool StartProcess(const GameFolder& game, const std::vector<std::string>& args,
                  std::function<void(int exit_code)> done, std::string& error) {
  const std::filesystem::path exe = game.folder / PathFromUtf8(game.game.engine);
  std::error_code ec;
  if (!std::filesystem::exists(exe, ec)) {
    error = "the engine " + Utf8(exe) + " isn't there";
    return false;
  }
#ifdef _WIN32
  std::wstring line = L"\"" + exe.wstring() + L"\"";
  for (const std::string& a : args) {
    line += L" \"" + PathFromUtf8(a).wstring() + L"\"";
  }
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                      game.folder.c_str(), &startup, &process)) {
    error = "the engine didn't start (error " + std::to_string(GetLastError()) + ")";
    return false;
  }
  CloseHandle(process.hThread);
  std::thread([process, done = std::move(done)] {
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    if (done) {
      done(int(code));
    }
  }).detach();
#else
  std::vector<std::string> all = {exe.string()};
  all.insert(all.end(), args.begin(), args.end());
  std::vector<char*> argv;
  for (std::string& a : all) {
    argv.push_back(a.data());
  }
  argv.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addchdir_np(&actions, game.folder.c_str());
  pid_t pid = 0;
  const int result = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (result != 0) {
    error = "the engine didn't start (error " + std::to_string(result) + ")";
    return false;
  }
  std::thread([pid, done = std::move(done)] {
    int status = 0;
    waitpid(pid, &status, 0);
    if (done) {
      done(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
    }
  }).detach();
#endif
  return true;
}

}  // namespace

bool StartEngine(const GameFolder& game, const LaunchOptions& options,
                 std::function<void(int exit_code)> done, std::string& error) {
  return StartProcess(game, EngineArguments(game, options), std::move(done), error);
}

int RunEngine(const GameFolder& game, const std::vector<std::string>& args, std::string& error) {
  auto exited = std::make_shared<std::promise<int>>();
  std::future<int> code = exited->get_future();
  if (!StartProcess(game, args, [exited](int exit_code) { exited->set_value(exit_code); }, error)) {
    return -1;
  }
  return code.get();
}

}  // namespace launcher
