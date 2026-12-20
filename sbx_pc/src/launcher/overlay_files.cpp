// Loose archive files in a patch-style folder (see overlay_files.h).

#include "launcher/overlay_files.h"

#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <map>
#include <set>
#include <system_error>

namespace launcher::overlay {

namespace {

std::string Upper(std::string text) {
  for (char& c : text) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  return text;
}

std::string Shown(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

// A TOC's Path as backslash parts; nullopt if it leaves the folder or isn't
// printable ASCII.
std::optional<std::string> TocPath(const std::string& path) {
  std::string relative, part;
  auto flush = [&]() -> bool {
    if (part == "..") {
      return false;
    }
    if (!part.empty() && part != ".") {
      relative += (relative.empty() ? "" : "\\") + part;
    }
    part.clear();
    return true;
  };
  if (path.empty() || path[0] == '/' || path[0] == '\\') {
    return std::nullopt;
  }
  for (char c : path) {
    if (c < 0x20 || c > 0x7E || c == ':') {
      return std::nullopt;
    }
    if (c == '/' || c == '\\') {
      if (!flush()) {
        return std::nullopt;
      }
    } else {
      part.push_back(c);
    }
  }
  if (!flush() || relative.empty()) {
    return std::nullopt;
  }
  return relative;
}

struct TreeFile {
  std::filesystem::path file;
  std::string relative;  // backslashes
};

// Recursive, sorted by path without case. Skips dot names, non-ASCII names, a
// top-level MOVIE folder (a language's cutscenes, read by name elsewhere) and
// a top-level TXR folder (the packed archives beside DATA's loose tree, or
// PATCH_DATA's old layout, read as its own folder).
std::vector<TreeFile> FilesUnder(const std::filesystem::path& dir, const std::string& label,
                                 std::vector<std::string>& warnings) {
  std::vector<TreeFile> files;
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) {
    return files;
  }
  std::filesystem::recursive_directory_iterator it(dir, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    const auto name = AsciiName(it->path());
    const bool dot = name && !name->empty() && (*name)[0] == '.';
    if (it->is_directory(ec)) {
      if (!name || dot || (it.depth() == 0 && (Upper(*name) == "MOVIE" || Upper(*name) == "TXR"))) {
        if (!name) {
          warnings.push_back("skipped a folder in " + label + ": not an ASCII name");
        }
        it.disable_recursion_pending();
      }
      continue;
    }
    if (dot || !it->is_regular_file(ec)) {
      continue;
    }
    if (!name) {
      warnings.push_back("skipped a file in " + label + ": not an ASCII name");
      continue;
    }
    std::string relative;
    for (const auto& part : it->path().lexically_relative(dir)) {
      relative += (relative.empty() ? "" : "\\") + *AsciiName(part);
    }
    files.push_back({it->path(), relative});
  }
  std::sort(files.begin(), files.end(),
            [](const TreeFile& a, const TreeFile& b) { return Upper(a.relative) < Upper(b.relative); });
  return files;
}

}  // namespace

std::optional<uint32_t> ParseId(const std::string& name, bool crs, bool any) {
  const std::string stem = name.substr(0, name.find('.'));
  uint32_t n = 0;
  const auto [end, ec] = std::from_chars(stem.data(), stem.data() + stem.size(), n);
  if (stem.empty() || ec != std::errc() || end != stem.data() + stem.size()) {
    return std::nullopt;
  }
  if (any) {
    return n < kBuildCount + kBuildCrsCount ? std::optional(n) : std::nullopt;
  }
  if (!crs) {
    return n < kBuildCount ? std::optional(n) : std::nullopt;
  }
  if (n < kBuildCrsCount) {
    return kBuildCount + n;
  }
  if (n >= kBuildCount && n < kBuildCount + kBuildCrsCount) {
    return n;
  }
  return std::nullopt;
}

std::optional<std::string> AsciiName(const std::filesystem::path& file) {
  std::string name;
  const std::filesystem::path filename = file.filename();  // kept: native() refers into it
  for (auto c : filename.native()) {
    if (c < 0x20 || c > 0x7E) {
      return std::nullopt;
    }
    name.push_back(char(c));
  }
  return name;
}

std::filesystem::path Resolve(const std::filesystem::path& dir, std::string relative) {
  std::replace(relative.begin(), relative.end(), '\\', '/');
  if (relative.empty() || relative[0] == '/' || relative.find(':') != std::string::npos) {
    return {};
  }
  std::filesystem::path path = dir;
  size_t start = 0;
  while (start < relative.size()) {
    size_t end = relative.find('/', start);
    if (end == std::string::npos) {
      end = relative.size();
    }
    const std::string part = relative.substr(start, end - start);
    start = end + 1;
    if (part.empty() || part == ".") {
      continue;
    }
    if (part == "..") {
      return {};
    }
    std::error_code ec;
    if (std::filesystem::exists(path / PathFromUtf8(part), ec)) {
      path /= PathFromUtf8(part);
      continue;
    }
    std::filesystem::path found;
    std::filesystem::directory_iterator it(path, ec), stop;
    for (; !ec && it != stop; it.increment(ec)) {
      if (Upper(Utf8(it->path().filename())) == Upper(part)) {
        found = it->path();
        break;
      }
    }
    if (found.empty()) {
      return {};
    }
    path = found;
  }
  return path;
}

std::filesystem::path FileIn(const std::filesystem::path& dir, const std::string& name) {
  const std::filesystem::path p = Resolve(dir, name);
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) ? p : std::filesystem::path{};
}

std::vector<std::filesystem::path> TocTree(const std::filesystem::path& root, const std::filesystem::path& first,
                                           const std::string& label, std::vector<std::string>& warnings) {
  std::vector<std::filesystem::path> out;
  std::set<std::filesystem::path> seen;
  auto shown = [&](const std::filesystem::path& p) {
    return label + "/" + GenericUtf8(p.lexically_relative(root));
  };
  auto visit = [&](auto& self, const std::filesystem::path& file, int depth) -> void {
    std::error_code ec;
    const std::filesystem::path key = std::filesystem::weakly_canonical(file, ec);
    if (!seen.insert(ec ? file : key).second) {
      return;
    }
    out.push_back(file);
    if (depth >= 16) {
      warnings.push_back(shown(file) + ": TOCs nested 16 deep; the ones it names aren't read");
      return;
    }
    std::string text;
    xml::ReadFile(file, text);
    for (const xml::Element& e : xml::Elements(text, "Toc")) {
      const std::string path = xml::Attribute(e.head, "Path");
      const std::filesystem::path next = FileIn(file.parent_path(), path);
      if (next.empty()) {
        warnings.push_back(shown(file) + ": <Toc Path=\"" + path + "\"> isn't a file in its folder; skipped");
        continue;
      }
      self(self, next, depth + 1);
    }
  };
  if (!first.empty()) {
    visit(visit, first, 0);
  }
  return out;
}

FolderScan ScanArchiveFolder(const std::filesystem::path& dir, const std::string& master, const std::string& label,
                             bool crs) {
  FolderScan scan;
  std::set<std::string> listed;  // the TOCs' paths, upper case
  std::map<uint32_t, size_t> by_id;  // id -> its entry in scan.files
  auto add = [&](uint32_t id, const std::filesystem::path& file, const std::string& relative) {
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(file, ec);
    if (ec || size > UINT32_MAX) {
      scan.warnings.push_back("skipped " + label + "/" + Shown(relative) + ": can't read its size");
      return false;
    }
    const auto same = by_id.find(id);
    if (same != by_id.end()) {
      scan.warnings.push_back("skipped " + label + "/" + Shown(relative) + ": id " + std::to_string(id) +
                              " is already given by " + Shown(scan.files[same->second].relative));
      return false;
    }
    by_id.emplace(id, scan.files.size());
    scan.files.push_back({id, uint32_t(size), file, relative});
    return true;
  };

  // The TOCs' lines first.
  const std::filesystem::path master_file = FileIn(dir, master + ".xml");
  if (master_file.empty()) {
    if (!FileIn(dir, "TOC.xml").empty()) {
      scan.warnings.push_back(label + "/TOC.xml isn't read any more: its lines go in " + master + ".xml");
    }
  } else {
    scan.tocs = TocTree(dir, master_file, label, scan.warnings);
  }
  for (const std::filesystem::path& toc : scan.tocs) {
    const std::string shown = label + "/" + GenericUtf8(toc.lexically_relative(dir));
    std::string text;
    xml::ReadFile(toc, text);
    if (text.find("<TOC") == std::string::npos) {
      scan.warnings.push_back(shown + " has no <TOC> element; ignored");
      continue;
    }
    std::string prefix;
    for (const auto& part : toc.parent_path().lexically_relative(dir)) {
      if (part != ".") {
        prefix += Utf8(part) + "\\";
      }
    }
    for (const xml::Element& e : xml::Elements(text, "File")) {
      const std::string id_text = xml::Attribute(e.head, "Id");
      const std::string path_text = xml::Attribute(e.head, "Path");
      const auto id = ParseId(id_text, crs);
      const auto relative = TocPath(path_text);
      if (!id || !relative) {
        scan.warnings.push_back(shown + ": skipped <File Id=\"" + id_text + "\" Path=\"" + path_text +
                                "\">: " + (!id ? "not an archive id" : "not a path in the folder"));
        continue;
      }
      const std::string entry = prefix + *relative;
      std::filesystem::path file = dir;
      for (size_t at = 0; at <= entry.size();) {
        const size_t cut = std::min(entry.find('\\', at), entry.size());
        file /= entry.substr(at, cut - at);
        at = cut + 1;
      }
      std::error_code ec;
      if (!std::filesystem::is_regular_file(file, ec)) {
        scan.warnings.push_back(label + "'s TOCs: id " + std::to_string(*id) + ": " + Shown(entry) + " not found");
        continue;
      }
      listed.insert(Upper(entry));
      scan.by_toc += add(*id, file, entry);
    }
  }

  // Then the files named by id.
  for (const TreeFile& f : FilesUnder(dir, label, scan.warnings)) {
    const std::string extension = Upper(f.file.extension().string());
    if (listed.count(Upper(f.relative)) || extension == ".XML" || extension == ".DDS" || extension == ".TSV") {
      continue;
    }
    const auto id = ParseId(*AsciiName(f.file), crs);
    if (!id) {
      scan.warnings.push_back("skipped " + label + "/" + Shown(f.relative) + ": not an archive id, and not in a TOC");
      continue;
    }
    add(*id, f.file, f.relative);
  }
  return scan;
}

}  // namespace launcher::overlay
