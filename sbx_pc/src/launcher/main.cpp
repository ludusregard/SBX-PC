// The launcher. With no arguments it opens its window (window.cpp); these
// commands do the same work from a command line, and the tests run them.
//
//   sbx --identify <disc image or folder>
//   sbx --install  <disc image or folder> [--game <folder>]
//   sbx --verify   [--game <folder>]
//   sbx --repair   <disc image or folder> [--game <folder>]
//   sbx --dump-tables [--game <folder>]             the tables again, no disc needed
//   sbx --uninstall <disc> [--from <disc image or folder>] [--game <folder>]
//   sbx --write-expected <file> [--game <folder>]   hashes only, for tests
//   sbx --expect   <file> [--game <folder>]
//
// The game folder defaults to SBX next to the launcher.

#include "launcher/identify.h"
#include "launcher/install.h"
#include "launcher/manifests.h"
#include "launcher/paths.h"
#include "launcher/table_dump.h"
#ifdef SBX_LAUNCHER_WINDOW
#include "launcher/window.h"
#endif
#include "launcher/xml.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace launcher;

namespace {

fs::path ExecutableFolder(const fs::path& argv0) {
#ifdef _WIN32
  wchar_t path[MAX_PATH * 4];
  const DWORD length = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  if (length > 0 && length < std::size(path)) {
    return fs::path(path).parent_path();
  }
#else
  std::error_code ec;
  const fs::path self = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) {
    return self.parent_path();
  }
#endif
  return fs::absolute(argv0).parent_path();
}

std::string Display(const fs::path& path) { return Utf8(path); }

void PrintProgress(std::string_view file, uint64_t done, uint64_t total) {
  static auto last = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::milliseconds(500) && done != total) {
    return;
  }
  last = now;
  std::printf("\r  %5.1f%%  %.*s%*s", total ? 100.0 * double(done) / double(total) : 100.0,
              int(std::min<size_t>(file.size(), 60)), file.data(),
              int(60 - std::min<size_t>(file.size(), 60)), "");
  std::fflush(stdout);
}

std::unique_ptr<Source> OpenAndIdentify(const fs::path& location, Identified& identified) {
  std::string error;
  auto source = OpenSource(location, error);
  if (!source) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return nullptr;
  }
  if (!Identify(*source, KnownBuilds(), identified, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return nullptr;
  }
  const XexIdentity& x = identified.executable;
  std::printf("%s (%s): title %08X, media %08X, version %u, region %08X%s\n",
              std::string(identified.build->name).c_str(), std::string(source->Kind()).c_str(),
              x.title_id, x.media_id, x.version, x.region,
              x.encrypted ? "" : ", executable not encrypted");
  return source;
}

int CmdIdentify(const fs::path& location) {
  Identified identified;
  return OpenAndIdentify(location, identified) ? 0 : 1;
}

int CmdInstall(const fs::path& location, const fs::path& game, const std::set<std::string>& only) {
  Identified identified;
  auto source = OpenAndIdentify(location, identified);
  if (!source) {
    return 1;
  }
  std::string schema_error;
  if (!LoadTableSchema(game, schema_error)) {
    std::fprintf(stderr, "error: %s\n", schema_error.c_str());
    return 1;
  }
  InstallOptions options;
  options.only = only;
  Progress progress;
  progress.update = PrintProgress;
  std::string error;
  const bool ok = Install(*source, identified, game, KnownBuilds(), options, progress, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Installed %s into %s\n", std::string(identified.build->name).c_str(),
              Display(game).c_str());
  return 0;
}

int CmdVerify(const fs::path& game, std::vector<Problem>* out = nullptr) {
  Progress progress;
  progress.update = PrintProgress;
  std::vector<Problem> problems;
  std::string error;
  const bool ok = Verify(game, "ASSETS", progress, problems, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  for (const Problem& p : problems) {
    std::printf("  %s: %s\n", std::string(ProblemText(p.kind)).c_str(), p.file.path.c_str());
  }
  if (problems.empty()) {
    std::printf("All files check out.\n");
  } else {
    std::printf("%zu files need repair.\n", problems.size());
  }
  // Tables TABLES.xml names that the install doesn't have yet.
  const std::vector<std::string> undumped = UndumpedTables(game);
  for (const std::string& path : undumped) {
    std::printf("  not dumped: %s\n", path.c_str());
  }
  if (!undumped.empty()) {
    std::printf("%zu tables not dumped yet: run sbx --dump-tables.\n", undumped.size());
  }
  const bool clean = problems.empty() && undumped.empty();
  if (out) {
    *out = std::move(problems);
    return 0;  // the caller decides
  }
  return clean ? 0 : 1;
}

int CmdDumpTables(const fs::path& game) {
  TableRedump result;
  std::string error;
  if (!RedumpTables(game, "ASSETS", false, result, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  for (const std::string& path : result.kept) {
    std::printf("  kept (edited): %s\n", path.c_str());
  }
  std::printf("Dumped %zu tables into %s\n", result.written.size(),
              Display(game / "ASSETS" / "TABLES").c_str());
  return 0;
}

int CmdRepair(const fs::path& location, const fs::path& game) {
  // Tables a newer schema names are made from the installed image: no disc needed.
  if (!UndumpedTables(game).empty() && CmdDumpTables(game) != 0) {
    return 1;
  }
  std::vector<Problem> problems;
  if (CmdVerify(game, &problems) != 0) {
    return 1;
  }
  if (problems.empty()) {
    return 0;
  }
  Identified identified;
  auto source = OpenAndIdentify(location, identified);
  if (!source) {
    return 1;
  }
  std::set<std::string> only;
  for (const Problem& p : problems) {
    if (p.file.source == identified.build->id) {
      only.insert(p.file.path);
    }
  }
  if (only.size() != problems.size()) {
    std::printf("%zu files came from another disc; repair those from it.\n",
                problems.size() - only.size());
  }
  if (only.empty()) {
    return 1;
  }
  return CmdInstall(location, game, only);
}

// `from`: the disc that supplies the shared files next, when `disc` supplies them now.
int CmdUninstall(const std::string& disc, const std::optional<fs::path>& from, const fs::path& game) {
  std::string id = disc;
  for (char& c : id) {
    c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  }
  Replacement replacement;
  std::unique_ptr<Source> source;
  std::string error;
  if (from) {
    source = OpenAndIdentify(*from, replacement.identified);
    if (!source) {
      return 1;
    }
    if (!LoadTableSchema(game, error)) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      return 1;
    }
    replacement.source = source.get();
  }
  Progress progress;
  progress.update = PrintProgress;
  const bool ok = Uninstall(game, id, KnownBuilds(), "ASSETS", from ? &replacement : nullptr, progress, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    if (!from && error.find("needs the") != std::string::npos) {
      std::fprintf(stderr, "  sbx --uninstall %s --from <disc image or folder>\n", id.c_str());
    }
    return 1;
  }
  std::printf("Uninstalled %s from %s\n", DiscLabel(id).c_str(), Display(game).c_str());
  return 0;
}

// Path, size and hash of every installed file: what a test install must match.
int CmdWriteExpected(const fs::path& file, const fs::path& game) {
  InstallManifest manifest;
  std::string error;
  if (!ReadInstallManifest(game / "install.xml", manifest, error) || manifest.files.empty()) {
    std::fprintf(stderr, "error: %s\n", error.empty() ? "nothing installed" : error.c_str());
    return 1;
  }
  manifest.sources.clear();  // the files only
  if (!xml::WriteFile(file, WriteInstallManifest(manifest), error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Wrote %zu files' hashes to %s\n", manifest.files.size(), Display(file).c_str());
  return 0;
}

int CmdExpect(const fs::path& file, const fs::path& game) {
  InstallManifest expected, actual;
  std::string error;
  if (!ReadInstallManifest(file, expected, error) || expected.files.empty() ||
      !ReadInstallManifest(game / "install.xml", actual, error)) {
    std::fprintf(stderr, "error: %s\n", error.empty() ? "no expected files" : error.c_str());
    return 1;
  }
  int failures = 0;
  std::map<std::string, const InstalledFile*> have;
  for (const InstalledFile& f : actual.files) {
    have[f.path] = &f;
  }
  for (const InstalledFile& want : expected.files) {
    const auto it = have.find(want.path);
    if (it == have.end()) {
      std::printf("  not installed: %s\n", want.path.c_str());
      ++failures;
      continue;
    }
    if (it->second->size != want.size || it->second->hash != want.hash ||
        it->second->source != want.source) {
      std::printf("  differs: %s\n", want.path.c_str());
      ++failures;
    }
    have.erase(it);
  }
  for (const auto& [path, f] : have) {
    std::printf("  not expected: %s\n", path.c_str());
    ++failures;
  }
  std::vector<Problem> problems;
  if (CmdVerify(game, &problems) != 0 || !problems.empty()) {
    ++failures;
  }
  if (failures) {
    std::printf("FAILED: %d differences from %s\n", failures, Display(file).c_str());
    return 1;
  }
  std::printf("Install matches %s\n", Display(file).c_str());
  return 0;
}

int Usage() {
  std::fprintf(stderr,
               "usage:\n"
               "  sbx --identify <disc image or folder>\n"
               "  sbx --install <disc image or folder> [--game <folder>]\n"
               "  sbx --verify [--game <folder>]\n"
               "  sbx --repair <disc image or folder> [--game <folder>]\n"
               "  sbx --dump-tables [--game <folder>]\n"
               "  sbx --uninstall <disc: sbx or itc> [--from <disc image or folder>] [--game <folder>]\n"
               "  sbx --write-expected <file> [--game <folder>]\n"
               "  sbx --expect <file> [--game <folder>]\n");
  return 2;
}

int Run(const std::vector<fs::path>& args) {
#ifdef SBX_LAUNCHER_WINDOW
  if (args.size() <= 1) {
    return RunWindow(ExecutableFolder(args.empty() ? fs::path() : args[0]));
  }
#endif
  std::string command;
  std::optional<fs::path> operand, from;
  fs::path game = ExecutableFolder(args.empty() ? fs::path() : args[0]) / "SBX";
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string arg = Utf8(args[i]);
    if (arg == "--game" && i + 1 < args.size()) {
      game = args[++i];
    } else if (arg == "--from" && i + 1 < args.size()) {
      from = args[++i];
    } else if (arg.starts_with("--") && command.empty()) {
      command = arg;
      if (command != "--verify" && command != "--dump-tables") {
        if (i + 1 >= args.size()) {
          return Usage();
        }
        operand = args[++i];
      }
    } else {
      return Usage();
    }
  }
  if (command == "--identify") return CmdIdentify(*operand);
  if (command == "--install") return CmdInstall(*operand, game, {});
  if (command == "--verify") return CmdVerify(game);
  if (command == "--repair") return CmdRepair(*operand, game);
  if (command == "--dump-tables") return CmdDumpTables(game);
  if (command == "--uninstall") return CmdUninstall(Utf8(*operand), from, game);
  if (command == "--write-expected") return CmdWriteExpected(*operand, game);
  if (command == "--expect") return CmdExpect(*operand, game);
  return Usage();
}

}  // namespace

#ifdef _WIN32
// A window program (no console of its own); the command line writes to the
// console it was started from.
int wmain(int argc, wchar_t** argv) {
  if (argc > 1 && AttachConsole(ATTACH_PARENT_PROCESS)) {
    std::freopen("CONOUT$", "w", stdout);
    std::freopen("CONOUT$", "w", stderr);
  }
  SetConsoleOutputCP(CP_UTF8);
  std::vector<fs::path> args(argv, argv + argc);
  return Run(args);
}
#else
int main(int argc, char** argv) {
  std::vector<fs::path> args(argv, argv + argc);
  return Run(args);
}
#endif
