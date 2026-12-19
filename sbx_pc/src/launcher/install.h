// Copying a game's content from a disc into a game folder, checking it later,
// and repairing what changed. Every copied file is hashed on the way and listed
// in the game folder's install.xml.

#pragma once

#include "launcher/identify.h"
#include "launcher/manifests.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher {

struct InstallStep {
  const SourceFile* file = nullptr;
  Target target;
};

struct Progress {
  // The file being worked on and the bytes done of all files so far.
  std::function<void(std::string_view file, uint64_t done, uint64_t total)> update;
  // Polled between reads; true stops the work (what's done stays done).
  std::function<bool()> cancelled;
};

struct InstallOptions {
  std::string content = "ASSETS";  // the content folder, relative to the game folder
  // Copy only these content paths (a repair). Empty: everything the plan has.
  std::set<std::string> only;
};

// What installing `build` would copy, given what's installed already: shared
// files only come from the build with the lowest priority.
std::vector<InstallStep> PlanInstall(const Source& source, const KnownBuild& build,
                                     const InstallManifest& installed,
                                     std::span<const KnownBuild> builds);

bool Install(Source& source, const Identified& identified, const std::filesystem::path& game_folder,
             std::span<const KnownBuild> builds, const InstallOptions& options,
             const Progress& progress, std::string& error);

struct Problem {
  enum Kind { kMissing, kSize, kHash } kind;
  InstalledFile file;
};

// Checks every file install.xml lists. False only if the check itself failed
// (no install.xml, cancelled); problems go in `problems`.
bool Verify(const std::filesystem::path& game_folder, const std::string& content,
            const Progress& progress, std::vector<Problem>& problems, std::string& error);

std::string_view ProblemText(Problem::Kind kind);

// What uninstalling one disc does: its own files go, and so do the shared
// files it supplied when no other disc is installed. When another disc is,
// the shared files must come from it first (the installed disc that comes
// first after this one).
struct UninstallPlan {
  std::vector<InstalledFile> remove;     // the disc's files that go
  std::set<std::string> shared_groups;   // shared groups the disc supplies
  std::string next_supplier;             // the disc to copy them from; empty if none
};

UninstallPlan PlanUninstall(const InstallManifest& installed, std::string_view disc,
                            std::span<const KnownBuild> builds);

// The disc that supplies the shared files next (`replacement` with what
// identified it) is needed when the plan names one; without it this fails,
// saying which disc it needs. Empty folders left behind are removed.
// install.xml is updated as it goes.
struct Replacement {
  Source* source = nullptr;
  Identified identified;
};

bool Uninstall(const std::filesystem::path& game_folder, std::string_view disc,
               std::span<const KnownBuild> builds, const std::string& content,
               const Replacement* replacement, const Progress& progress, std::string& error);

// "SBX", "ITC": a disc's short name, its id in capitals.
std::string DiscLabel(std::string_view disc);

}  // namespace launcher
