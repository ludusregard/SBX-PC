#include "launcher/manifests.h"

#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <charconv>
#include <system_error>

namespace launcher {

namespace {

uint64_t ToNumber(const std::string& text) {
  uint64_t value = 0;
  std::from_chars(text.data(), text.data() + text.size(), value);
  return value;
}

}  // namespace

bool ReadGameManifest(const std::filesystem::path& file, GameManifest& game, std::string& error) {
  std::string text;
  if (!xml::ReadFile(file, text)) {
    error = "can't read " + Utf8(file);
    return false;
  }
  const auto roots = xml::Elements(text, "Game");
  if (roots.empty()) {
    error = Utf8(file) + " has no <Game>";
    return false;
  }
  const xml::Element& root = roots.front();
  game = {};
  game.id = xml::Attribute(root.head, "Id");
  game.name = xml::Attribute(root.head, "Name");
  game.engine = xml::Attribute(root.head, "Engine");
  const std::string content = xml::Attribute(root.head, "Content");
  if (!content.empty()) {
    game.content = content;
  }
  game.schema = int(ToNumber(xml::Attribute(root.head, "Schema")));
  for (const xml::Element& needs : xml::Elements(root.body, "Disc")) {
    game.discs.push_back(xml::Attribute(needs.head, "Id"));
  }
  if (game.id.empty() || game.engine.empty()) {
    error = Utf8(file) + ": <Game> needs Id and Engine";
    return false;
  }
  return true;
}

std::string WriteGameManifest(const GameManifest& game) {
  std::string out = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
  out += "<!-- A game folder for the launcher: the engine it starts and the content it reads. -->\n";
  out += "<Game" + xml::Attr("Id", game.id) + xml::Attr("Name", game.name) +
         xml::Attr("Engine", game.engine) + xml::Attr("Content", game.content) +
         xml::Attr("Schema", std::to_string(game.schema)) + ">\n";
  for (const std::string& disc : game.discs) {
    out += "  <Disc" + xml::Attr("Id", disc) + "/>\n";
  }
  out += "</Game>\n";
  return out;
}

GameManifest DefaultGameManifest() {
  GameManifest game;
  game.id = "sbx";
  game.name = "Shutokou Battle X";
#ifdef _WIN32
  game.engine = "sbx_pc.exe";
#else
  game.engine = "sbx_pc";
#endif
  game.discs = {"sbx", "itc"};
  return game;
}

InstalledFile* InstallManifest::FindFile(const std::string& path) {
  for (InstalledFile& file : files) {
    if (file.path == path) {
      return &file;
    }
  }
  return nullptr;
}

std::string InstallManifest::GroupSource(const std::string& group) const {
  for (const InstalledFile& file : files) {
    if (file.group == group) {
      return file.source;
    }
  }
  return {};
}

bool InstallManifest::HasSource(const std::string& id) const {
  return std::any_of(sources.begin(), sources.end(),
                     [&](const InstalledSource& s) { return s.id == id; });
}

void InstallManifest::RemoveSource(const std::string& id) {
  std::erase_if(sources, [&](const InstalledSource& s) { return s.id == id; });
}

bool ReadInstallManifest(const std::filesystem::path& file, InstallManifest& manifest,
                         std::string& error) {
  manifest = {};
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) {
    return true;
  }
  std::string text;
  if (!xml::ReadFile(file, text)) {
    error = "can't read " + Utf8(file);
    return false;
  }
  const auto roots = xml::Elements(text, "Install");
  if (roots.empty()) {
    error = Utf8(file) + " has no <Install>";
    return false;
  }
  manifest.version = int(ToNumber(xml::Attribute(roots.front().head, "Version")));
  const std::string& body = roots.front().body;
  for (const xml::Element& e : xml::Elements(body, "Source")) {
    manifest.sources.push_back({xml::Attribute(e.head, "Id")});
  }
  for (const xml::Element& e : xml::Elements(body, "File")) {
    InstalledFile f;
    f.path = xml::Attribute(e.head, "Path");
    f.size = ToNumber(xml::Attribute(e.head, "Size"));
    f.hash = xml::Attribute(e.head, "Hash");
    f.source = xml::Attribute(e.head, "Source");
    f.group = xml::Attribute(e.head, "Group");
    manifest.files.push_back(std::move(f));
  }
  return true;
}

std::string WriteInstallManifest(const InstallManifest& manifest) {
  std::vector<const InstalledFile*> files;
  for (const InstalledFile& f : manifest.files) {
    files.push_back(&f);
  }
  std::sort(files.begin(), files.end(),
            [](const InstalledFile* a, const InstalledFile* b) { return a->path < b->path; });

  std::string out = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
  out += "<!-- Written by the installer: what it copied from the game discs (hashes are XXH3-128). -->\n";
  out += "<Install" + xml::Attr("Version", std::to_string(manifest.version)) + ">\n";
  for (const InstalledSource& s : manifest.sources) {
    out += "  <Source" + xml::Attr("Id", s.id) + "/>\n";
  }
  for (const InstalledFile* f : files) {
    out += "  <File" + xml::Attr("Path", f->path) + xml::Attr("Size", std::to_string(f->size)) +
           xml::Attr("Hash", f->hash) + xml::Attr("Source", f->source);
    if (!f->group.empty()) {
      out += xml::Attr("Group", f->group);
    }
    out += "/>\n";
  }
  out += "</Install>\n";
  return out;
}

}  // namespace launcher
