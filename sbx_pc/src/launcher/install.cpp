#include "launcher/install.h"

#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "launcher/loose_data.h"
#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <system_error>

namespace launcher {

namespace {

constexpr size_t kBufferSize = 4 << 20;

std::filesystem::path ContentPath(const std::filesystem::path& game_folder,
                                  const std::string& content, const std::string& path) {
  return game_folder / PathFromUtf8(content) / PathFromUtf8(path);
}

int PriorityOf(std::span<const KnownBuild> builds, const std::string& id) {
  const KnownBuild* build = FindBuild(builds, id);
  return build ? build->priority : 1 << 30;
}

// Copies one file, hashing what it reads. Written beside the target first, then
// moved over it, so a stopped copy never leaves a half file under the real name.
// With `expected_sha1`, a file that doesn't match it is refused (the source is
// damaged or not the known disc's).
bool CopyFile(Source& source, const SourceFile& file, const std::filesystem::path& to,
              std::vector<uint8_t>& buffer, const Progress& progress, uint64_t& done,
              uint64_t total, std::string_view expected_sha1, std::string& hash,
              std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(to.parent_path(), ec);
  std::filesystem::path part = to;
  part += ".part";
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    if (!out) {
      error = "can't write " + Utf8(part);
      return false;
    }
    ContentHash content_hash;
    Sha1 disc_hash;
    for (uint64_t at = 0; at < file.size;) {
      if (progress.cancelled && progress.cancelled()) {
        out.close();
        std::filesystem::remove(part, ec);
        error = "stopped";
        return false;
      }
      const size_t take = size_t(std::min<uint64_t>(buffer.size(), file.size - at));
      if (!source.Read(file, at, {buffer.data(), take})) {
        out.close();
        std::filesystem::remove(part, ec);
        error = "can't read " + file.path + " from the " + std::string(source.Kind());
        return false;
      }
      content_hash.Update({buffer.data(), take});
      if (!expected_sha1.empty()) {
        disc_hash.Update({buffer.data(), take});
      }
      out.write(reinterpret_cast<const char*>(buffer.data()), std::streamsize(take));
      if (!out) {
        out.close();
        std::filesystem::remove(part, ec);
        error = "can't write " + Utf8(part) + " (disk full?)";
        return false;
      }
      at += take;
      done += take;
      if (progress.update) {
        progress.update(file.path, done, total);
      }
    }
    hash = ToHex(content_hash.Finish());
    if (!expected_sha1.empty() && ToHex(disc_hash.Finish()) != expected_sha1) {
      out.close();
      std::filesystem::remove(part, ec);
      error = file.path + " in the " + std::string(source.Kind()) +
              " doesn't match the disc (damaged or modified)";
      return false;
    }
  }
  std::filesystem::rename(part, to, ec);
  if (ec) {
    std::filesystem::remove(to, ec);
    std::filesystem::rename(part, to, ec);
  }
  if (ec) {
    error = "can't move " + Utf8(part) + " into place: " + ec.message();
    return false;
  }
  return true;
}

// Written beside the target, then moved over it.
bool WriteBytes(const std::filesystem::path& to, std::span<const uint8_t> data, std::string& error) {
  std::filesystem::path part = to;
  part += ".part";
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    if (!out) {
      error = "can't write " + Utf8(part) + " (disk full?)";
      return false;
    }
  }
  std::error_code ec;
  std::filesystem::rename(part, to, ec);
  if (ec) {
    std::filesystem::remove(to, ec);
    std::filesystem::rename(part, to, ec);
  }
  if (ec) {
    error = "can't move " + Utf8(part) + " into place: " + ec.message();
    return false;
  }
  return true;
}

}  // namespace

std::vector<InstallStep> PlanInstall(const Source& source, const KnownBuild& build,
                                     const InstallManifest& installed,
                                     std::span<const KnownBuild> builds) {
  std::vector<InstallStep> steps;
  for (const SourceFile& file : source.Files()) {
    Target target = PlaceFile(file.path, build);
    if (target.placement == Placement::kSkip) {
      continue;
    }
    if (target.placement == Placement::kShared) {
      const std::string owner = installed.GroupSource(target.group);
      if (!owner.empty() && owner != build.id && PriorityOf(builds, owner) <= build.priority) {
        continue;  // a build that wins is already installed
      }
    }
    steps.push_back({&file, std::move(target)});
  }
  std::sort(steps.begin(), steps.end(), [](const InstallStep& a, const InstallStep& b) {
    return a.target.path < b.target.path;
  });
  return steps;
}

bool Install(Source& source, const Identified& identified, const std::filesystem::path& game_folder,
             std::span<const KnownBuild> builds, const InstallOptions& options,
             const Progress& progress, std::string& error) {
  const KnownBuild& build = *identified.build;
  const std::filesystem::path manifest_path = game_folder / "install.xml";
  InstallManifest manifest;
  if (!ReadInstallManifest(manifest_path, manifest, error)) {
    return false;
  }

  std::vector<InstallStep> steps = PlanInstall(source, build, manifest, builds);
  if (!options.only.empty()) {
    std::erase_if(steps, [&](const InstallStep& s) { return !options.only.contains(s.target.path); });
  }

  uint64_t total = 0;
  for (const InstallStep& step : steps) {
    total += step.file->size;
  }
  std::error_code ec;
  std::filesystem::create_directories(game_folder, ec);
  const std::filesystem::space_info space = std::filesystem::space(game_folder, ec);
  if (!ec && space.available < total + (64ull << 20)) {
    error = "not enough free space in " + Utf8(game_folder) + ": " +
            std::to_string(total >> 20) + " MB needed, " + std::to_string(space.available >> 20) +
            " MB free";
    return false;
  }

  // Shared groups this build takes over: the old build's files go first, so a
  // file only the old build had doesn't stay behind.
  if (options.only.empty()) {
    std::set<std::string> taken;
    for (const InstallStep& step : steps) {
      if (step.target.placement == Placement::kShared) {
        taken.insert(step.target.group);
      }
    }
    std::vector<InstalledFile> kept;
    for (const InstalledFile& file : manifest.files) {
      if (!file.group.empty() && taken.contains(file.group) && file.source != build.id) {
        std::filesystem::remove(ContentPath(game_folder, options.content, file.path), ec);
        continue;
      }
      kept.push_back(file);
    }
    manifest.files = std::move(kept);
  }

  if (!manifest.HasSource(std::string(build.id))) {
    manifest.sources.push_back({std::string(build.id)});
  }

  std::vector<uint8_t> buffer(kBufferSize);
  uint64_t done = 0;
  for (const InstallStep& step : steps) {
    std::string hash;
    const auto to = ContentPath(game_folder, options.content, step.target.path);
    std::string_view expected_sha1;
    if (!build.disc_files.empty()) {
      const DiscFileHash* known = FindDiscFile(build.disc_files, step.file->path);
      if (!known) {
        error = step.file->path + " isn't on the " + std::string(build.name) + " disc";
        std::string ignored;
        xml::WriteFile(manifest_path, WriteInstallManifest(manifest), ignored);
        return false;
      }
      expected_sha1 = known->sha1;
    }
    if (!CopyFile(source, *step.file, to, buffer, progress, done, total, expected_sha1, hash,
                  error)) {
      std::string ignored;
      xml::WriteFile(manifest_path, WriteInstallManifest(manifest), ignored);
      return false;
    }
    InstalledFile entry{step.target.path, step.file->size, hash, std::string(build.id),
                        step.target.group};
    if (InstalledFile* existing = manifest.FindFile(entry.path)) {
      *existing = std::move(entry);
    } else {
      manifest.files.push_back(std::move(entry));
    }
    // Written as it goes, so a stopped install still knows what it copied.
    if (!xml::WriteFile(manifest_path, WriteInstallManifest(manifest), error)) {
      return false;
    }
  }

  // What the executable gives (achievements, the image map, tables): made, not copied.
  bool wanted = options.only.empty();
  bool image = options.only.empty();
  for (const std::string& path : options.only) {
    const bool image_file = path.starts_with("IMAGE/") || path.starts_with(std::string(kImageTablesFolder) + "/");
    wanted = wanted || image_file || path.starts_with("ACHIEVEMENTS/");
    image = image || image_file;
  }
  // The image map and the tables are kept once: a build that comes first keeps them.
  const std::string image_owner = manifest.GroupSource(std::string(kImageGroup));
  if (!image_owner.empty() && image_owner != build.id && PriorityOf(builds, image_owner) <= build.priority) {
    image = false;
  }
  if (wanted) {
    GameDataOptions data_options;
    data_options.image = image;
    ImageTranslation translation;
    if (image && build.id != kImageBuild) {
      const auto path = ImageTranslationPath(game_folder / PathFromUtf8(options.content), build);
      std::ifstream in(path, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      // Without the install table: the tables through TABLES.xml's builds (tables mode).
      if (in || !text.empty()) {
        if (!ParseImageTranslation(text, translation, error)) {
          error = Utf8(path) + ": " + error;
          return false;
        }
        data_options.translation = &translation;
      }
    }
    std::vector<WrittenFile> made;
    if (!ExtractGameData(source, build, data_options, made, error)) {
      if (image && build.id != kImageBuild && !data_options.translation) {
        error = "can't install the tables from " + std::string(build.name) + " (sbx_image_source = tables): " + error +
                ". Install Shutokou Battle X's disc, or ship its install table REMAP/" + std::string(build.id) +
                "_image_map.tsv";
      }
      return false;
    }
    if (options.only.empty()) {
      // Taking the group over: the other build's files go first. Tables dumped
      // in another disc's layout (installs before the image map) go too.
      const std::string tables = std::string(kImageTablesFolder) + "/";
      std::erase_if(manifest.files, [&](const InstalledFile& f) {
        const bool taken = image && f.group == kImageGroup && f.source != build.id;
        const bool old_tables = f.path.starts_with("TABLES/") && !f.path.starts_with(tables);
        if (!taken && !old_tables) {
          return false;
        }
        std::filesystem::remove(ContentPath(game_folder, options.content, f.path), ec);
        return true;
      });
    }
    for (const WrittenFile& file : made) {
      if (!options.only.empty() && !options.only.contains(file.path)) {
        continue;
      }
      const auto to = ContentPath(game_folder, options.content, file.path);
      std::filesystem::create_directories(to.parent_path(), ec);
      if (!WriteBytes(to, file.data, error)) {
        return false;
      }
      ContentHash hash;
      hash.Update(file.data);
      InstalledFile entry{file.path, file.data.size(), ToHex(hash.Finish()), std::string(build.id), file.group};
      if (InstalledFile* existing = manifest.FindFile(entry.path)) {
        *existing = std::move(entry);
      } else {
        manifest.files.push_back(std::move(entry));
      }
    }
    if (!xml::WriteFile(manifest_path, WriteInstallManifest(manifest), error)) {
      return false;
    }
  }

  const std::filesystem::path game_path = game_folder / "game.xml";
  if (!std::filesystem::exists(game_path, ec)) {
    if (!xml::WriteFile(game_path, WriteGameManifest(DefaultGameManifest()), error)) {
      return false;
    }
  }
  return true;
}

bool Verify(const std::filesystem::path& game_folder, const std::string& content,
            const Progress& progress, std::vector<Problem>& problems, std::string& error) {
  const std::filesystem::path manifest_path = game_folder / "install.xml";
  std::error_code ec;
  if (!std::filesystem::exists(manifest_path, ec)) {
    error = "nothing installed in " + Utf8(game_folder) + " (no install.xml)";
    return false;
  }
  InstallManifest manifest;
  if (!ReadInstallManifest(manifest_path, manifest, error)) {
    return false;
  }
  uint64_t total = 0, done = 0;
  for (const InstalledFile& file : manifest.files) {
    total += file.size;
  }
  // Archives removed after their folder was unpacked whole (loose_data.h).
  std::set<std::string> removed;
  for (const bool crs : {false, true}) {
    for (std::string& path : loose::RemovedPacked(game_folder / PathFromUtf8(content), crs)) {
      removed.insert(std::move(path));
    }
  }
  std::vector<uint8_t> buffer(kBufferSize);
  for (const InstalledFile& file : manifest.files) {
    const auto path = ContentPath(game_folder, content, file.path);
    if (!std::filesystem::is_regular_file(path, ec)) {
      if (!removed.contains(file.path)) {
        problems.push_back({Problem::kMissing, file});
      }
      done += file.size;
      continue;
    }
    if (std::filesystem::file_size(path, ec) != file.size) {
      problems.push_back({Problem::kSize, file});
      done += file.size;
      continue;
    }
    std::ifstream in(path, std::ios::binary);
    ContentHash hash;
    for (uint64_t at = 0; at < file.size;) {
      if (progress.cancelled && progress.cancelled()) {
        error = "stopped";
        return false;
      }
      const size_t take = size_t(std::min<uint64_t>(buffer.size(), file.size - at));
      in.read(reinterpret_cast<char*>(buffer.data()), std::streamsize(take));
      if (!in) {
        break;
      }
      hash.Update({buffer.data(), take});
      at += take;
      done += take;
      if (progress.update) {
        progress.update(file.path, done, total);
      }
    }
    if (!in || ToHex(hash.Finish()) != file.hash) {
      problems.push_back({Problem::kHash, file});
    }
  }
  return true;
}

std::string_view ProblemText(Problem::Kind kind) {
  switch (kind) {
    case Problem::kMissing: return "missing";
    case Problem::kSize: return "wrong size";
    case Problem::kHash: return "changed";
  }
  return "";
}

namespace {

// Removes an installed file and the folders it leaves empty, up to the content folder.
void RemoveContentFile(const std::filesystem::path& game_folder, const std::string& content,
                       const std::string& path) {
  const std::filesystem::path root = game_folder / PathFromUtf8(content);
  std::filesystem::path file = ContentPath(game_folder, content, path);
  std::error_code ec;
  std::filesystem::remove(file, ec);
  for (std::filesystem::path folder = file.parent_path(); folder != root;
       folder = folder.parent_path()) {
    const std::filesystem::path inside = folder.lexically_relative(root);
    if (inside.empty() || *inside.begin() == ".." || !std::filesystem::is_directory(folder, ec) ||
        !std::filesystem::is_empty(folder, ec)) {
      break;
    }
    std::filesystem::remove(folder, ec);
  }
}

}  // namespace

std::string DiscLabel(std::string_view disc) {
  std::string label(disc);
  for (char& c : label) {
    c = char(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
  }
  return label;
}

UninstallPlan PlanUninstall(const InstallManifest& installed, std::string_view disc,
                            std::span<const KnownBuild> builds) {
  UninstallPlan plan;
  std::vector<const InstalledFile*> shared;
  for (const InstalledFile& file : installed.files) {
    if (file.source != disc) {
      continue;
    }
    if (file.group.empty()) {
      plan.remove.push_back(file);
    } else {
      plan.shared_groups.insert(file.group);
      shared.push_back(&file);
    }
  }
  for (const InstalledSource& source : installed.sources) {
    if (source.id == disc || plan.shared_groups.empty()) {
      continue;
    }
    if (plan.next_supplier.empty() ||
        PriorityOf(builds, source.id) < PriorityOf(builds, plan.next_supplier)) {
      plan.next_supplier = source.id;
    }
  }
  if (plan.next_supplier.empty()) {
    for (const InstalledFile* file : shared) {
      plan.remove.push_back(*file);
    }
  }
  return plan;
}

bool Uninstall(const std::filesystem::path& game_folder, std::string_view disc,
               std::span<const KnownBuild> builds, const std::string& content,
               const Replacement* replacement, const Progress& progress, std::string& error) {
  const std::filesystem::path manifest_path = game_folder / "install.xml";
  InstallManifest manifest;
  if (!ReadInstallManifest(manifest_path, manifest, error)) {
    return false;
  }
  if (!manifest.HasSource(std::string(disc))) {
    error = DiscLabel(disc) + " isn't installed";
    return false;
  }
  const UninstallPlan plan = PlanUninstall(manifest, disc, builds);

  // The shared files: copied from the next disc first, so the install keeps working.
  if (!plan.next_supplier.empty()) {
    if (!replacement || !replacement->source || !replacement->identified.build) {
      error = "the shared files are " + DiscLabel(disc) + "'s: uninstalling it needs the " +
              DiscLabel(plan.next_supplier) + " disc to copy them from";
      return false;
    }
    const KnownBuild& next = *replacement->identified.build;
    if (next.id != plan.next_supplier) {
      error = "that's the " + DiscLabel(next.id) + " disc; the shared files need the " +
              DiscLabel(plan.next_supplier) + " disc";
      return false;
    }
    std::vector<InstalledFile> old_shared;
    std::erase_if(manifest.files, [&](const InstalledFile& f) {
      if (f.source != disc || f.group.empty()) {
        return false;
      }
      old_shared.push_back(f);
      return true;
    });
    if (!xml::WriteFile(manifest_path, WriteInstallManifest(manifest), error)) {
      return false;
    }
    InstallOptions options;
    options.content = content;
    for (const InstalledFile& f : old_shared) {
      options.only.insert(f.path);
    }
    for (const InstallStep& step : PlanInstall(*replacement->source, next, manifest, builds)) {
      if (step.target.placement == Placement::kShared) {
        options.only.insert(step.target.path);
      }
    }
    const bool copied = Install(*replacement->source, replacement->identified, game_folder, builds,
                                options, progress, error);
    std::string read_error;
    if (!ReadInstallManifest(manifest_path, manifest, read_error)) {
      error = read_error;
      return false;
    }
    if (!copied) {
      // What wasn't replaced is still on disk: listed again as it was.
      for (const InstalledFile& f : old_shared) {
        if (!manifest.FindFile(f.path)) {
          manifest.files.push_back(f);
        }
      }
      std::string ignored;
      xml::WriteFile(manifest_path, WriteInstallManifest(manifest), ignored);
      return false;
    }
    for (const InstalledFile& f : old_shared) {
      if (!manifest.FindFile(f.path)) {
        RemoveContentFile(game_folder, content, f.path);
      }
    }
  }

  uint64_t total = 0, done = 0;
  for (const InstalledFile& f : manifest.files) {
    total += f.source == disc ? f.size : 0;
  }
  std::erase_if(manifest.files, [&](const InstalledFile& f) {
    if (f.source != disc) {
      return false;
    }
    RemoveContentFile(game_folder, content, f.path);
    done += f.size;
    if (progress.update) {
      progress.update(f.path, done, total);
    }
    return true;
  });
  manifest.RemoveSource(std::string(disc));
  return xml::WriteFile(manifest_path, WriteInstallManifest(manifest), error);
}

}  // namespace launcher
