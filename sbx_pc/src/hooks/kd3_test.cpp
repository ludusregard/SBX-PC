// Temporary until the addon course registry lands: F4's KD3 tab (see kd3_test.h).

#include "hooks/kd3_test.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/text.h"
#include "game/car_spec.h"
#include "game/guest_types.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "guest.h"
#include "hooks/patch_loader.h"
#include "hooks/texture_library.h"
#include "hooks/toc_xml.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kd3_test {

namespace {

using Clock = std::chrono::steady_clock;
using game::Car;
using game::RaceData;
using game::SavedCar;
using guest::At;
using guest::Guest;
using guest::u32_be;

// The test course: course table row 3 (place 1, every time), which races on
// course 8 load (docs/game_data.md, "The course table").
constexpr uint32_t kCourseTable = 0x825F2E40;
constexpr uint32_t kTestCourseRow = 3;
constexpr uint32_t kTestCourse = 8;
constexpr uint32_t kTestRoute = 48;
// BUILD_CRS's TOC (patch_loader.cpp): ids from 23009, 16 bytes an entry after
// a 16-byte header.
constexpr uint32_t kBuildCrsTocPointer = 0x82694E08;
constexpr uint32_t kFirstCrsId = 23009;

constexpr uint32_t kFreeRunPlayMode = 3;  // the Free Run menu's race (Type7ListScreen::SetUpRace)
constexpr uint32_t kFreeRunRaceMode = 6;
constexpr uint32_t kTestRunRaceMode = 1;  // the test run's free run (CarSettings::SetUpTestRun)
constexpr uint32_t kFreeRunStage = 4;
constexpr uint32_t kTestRunFlag = 8;
constexpr int32_t kStageBuilt = -1;
constexpr uint32_t kFrameBytes = 4064;  // the original set-ups' frames (the car at +80)
constexpr uint32_t kDefaultCar = 0;     // the RX-7

constexpr auto kRequestLife = std::chrono::seconds(4);
constexpr auto kWhereLife = std::chrono::milliseconds(500);

constexpr const char* kBaseTimes[3] = {"Night", "Midnight", "Dawn"};

// One time of day's files (COURSE.xml's <Variant>, or the top level).
struct Variant {
  int32_t base = 0;  // its base time: 0 Night, 1 Midnight, 2 Dawn
  std::string name;
  std::filesystem::path set1, set2, light;
  std::vector<std::filesystem::path> models;
};

struct Course {
  std::string package, key, name;
  std::filesystem::path options;  // COURSE.xml
  std::filesystem::path mesh, route;
  std::vector<Variant> variants;  // by base time
  std::string error;              // why it can't load ("" when it can)
};

enum class Where : uint8_t { kNone, kFreeRunMenu, kGarage };

struct Request {
  Course course;
  size_t variant = 0;
  int32_t base = 0;
  bool garage_car = true;  // else the RX-7
};

// The files served over the test course's ids, each with its game:\ path.
struct Served {
  std::string key;
  std::filesystem::path options;
  uint32_t set2_id = 0;
  std::map<uint32_t, uint32_t> paths;  // id -> guest string
};

std::mutex g_mutex;
std::optional<Request> g_request;
Clock::time_point g_asked;
bool g_restore = false;
std::string g_outcome;
Served g_served;
std::map<uint32_t, uint32_t> g_saved_entries;     // id -> TOC entry +0, +4, +8 (index into g_saved_words)
std::vector<uint32_t> g_saved_words;
std::map<std::string, uint32_t> g_guest_strings;  // never freed: queued loads keep them

std::atomic<uint8_t> g_where{uint8_t(Where::kNone)};
std::atomic<int64_t> g_where_at{0};

// F4's own state (render thread).
std::vector<Course> g_courses;
bool g_scanned = false;
int g_course = 0, g_variant = 0, g_car = 0;

int64_t Now() { return Clock::now().time_since_epoch().count(); }

RaceData* Race() { return At<RaceData>(*At<u32_be>(game::kRaceDataPointer)); }

std::filesystem::path AddonRoot() {
  return toc_xml::Resolve(sbx::launch::LayerParent(patch_loader::GameDataRoot(), "ADDON_DATA"),
                          "ADDON_DATA");
}

// `text` without its <tag> elements (heads, bodies and ends).
std::string Without(std::string text, const std::string& tag) {
  for (const toc_xml::Element& e : toc_xml::Elements(text, tag)) {
    const size_t at = text.find(e.head);
    if (at == std::string::npos) {
      continue;
    }
    size_t end = at + e.head.size() + 1;
    if (!e.body.empty() || e.head.back() != '/') {
      const size_t close = text.find("</" + tag + ">", at);
      end = close == std::string::npos ? text.size() : close + tag.size() + 3;
    }
    text.erase(at, end - at);
  }
  return text;
}

// The areas in `text`, as the launcher reads them: <Area Light Models="folder"/>
// or <Area Light> with <Model Path>s. Only one area is served (the test course
// has one).
void ReadArea(const std::string& text, const std::filesystem::path& folder, Variant& v,
              std::string& error) {
  const std::vector<toc_xml::Element> areas = toc_xml::Elements(text, "Area");
  if (areas.size() != 1) {
    error = std::to_string(areas.size()) + " areas (the test course has one)";
    return;
  }
  const toc_xml::Element& area = areas[0];
  v.light = toc_xml::FileIn(folder, toc_xml::Attribute(area.head, "Light"));
  if (v.light.empty()) {
    error = "no light file " + toc_xml::Attribute(area.head, "Light");
    return;
  }
  if (const std::string models = toc_xml::Attribute(area.head, "Models"); !models.empty()) {
    const std::filesystem::path dir = toc_xml::Resolve(folder, models);
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
      error = "no models folder " + models;
      return;
    }
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      const std::string name = it->path().filename().string();
      if (!name.empty() && name[0] != '.' && it->is_regular_file(ec)) {
        files.push_back(it->path());
      }
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
      return base::Upper(a.filename().string()) < base::Upper(b.filename().string());
    });
    v.models.insert(v.models.end(), files.begin(), files.end());
  }
  for (const toc_xml::Element& m : toc_xml::Elements(area.body, "Model")) {
    const std::string path = toc_xml::Attribute(m.head, "Path");
    const std::filesystem::path file = toc_xml::FileIn(folder, path);
    if (file.empty()) {
      error = "no model " + path;
      return;
    }
    v.models.push_back(file);
  }
}

// COURSE.xml read as the launcher's ParseCourseFile reads it.
void ReadCourse(Course& c) {
  const std::filesystem::path folder = c.options.parent_path();
  const std::string text = toc_xml::Read(c.options);
  const std::vector<toc_xml::Element> root = toc_xml::Elements(text, "Course");
  if (root.empty()) {
    c.error = "COURSE.xml has no <Course>";
    return;
  }
  c.name = toc_xml::Attribute(root[0].head, "Name");
  if (c.name.empty()) {
    c.name = c.key;
  }
  const std::string top = Without(root[0].body, "Variant");
  std::string set1, set2;
  for (const toc_xml::Element& e : toc_xml::Elements(top, "Files")) {
    c.mesh = toc_xml::FileIn(folder, toc_xml::Attribute(e.head, "Mesh"));
    c.route = toc_xml::FileIn(folder, toc_xml::Attribute(e.head, "Route"));
    set1 = toc_xml::Attribute(e.head, "Set1");
    set2 = toc_xml::Attribute(e.head, "Set2");
  }
  if (c.mesh.empty() || c.route.empty()) {
    c.error = "<Files> Mesh or Route not found";
    return;
  }
  const std::vector<toc_xml::Element> variants = toc_xml::Elements(root[0].body, "Variant");
  if (variants.empty()) {
    Variant v;
    v.name = "Every time";
    v.set1 = toc_xml::FileIn(folder, set1);
    v.set2 = toc_xml::FileIn(folder, set2);
    ReadArea(top, folder, v, c.error);
    c.variants.push_back(std::move(v));
  }
  std::set<int32_t> bases;
  for (const toc_xml::Element& e : variants) {
    Variant v;
    const std::string base_name = toc_xml::Attribute(e.head, "Base");
    v.base = -1;
    for (int32_t i = 0; i < 3; ++i) {
      if (base::Upper(base_name) == base::Upper(kBaseTimes[i]) || base_name == std::to_string(i)) {
        v.base = i;
      }
    }
    if (base_name.empty()) {
      v.base = int32_t(c.variants.size());
    }
    if (v.base < 0 || v.base > 2 || !bases.insert(v.base).second) {
      c.error = "<Variant Base=\"" + base_name + "\">: Night, Midnight or Dawn, once each";
      return;
    }
    v.name = toc_xml::Attribute(e.head, "Name");
    if (v.name.empty()) {
      v.name = kBaseTimes[v.base];
    }
    std::string v1 = toc_xml::Attribute(e.head, "Set1"), v2 = toc_xml::Attribute(e.head, "Set2");
    for (const toc_xml::Element& f : toc_xml::Elements(e.body, "Files")) {
      v1 = v1.empty() ? toc_xml::Attribute(f.head, "Set1") : v1;
      v2 = v2.empty() ? toc_xml::Attribute(f.head, "Set2") : v2;
    }
    v.set1 = toc_xml::FileIn(folder, v1);
    v.set2 = toc_xml::FileIn(folder, v2);
    ReadArea(e.body, folder, v, c.error);
    c.variants.push_back(std::move(v));
  }
  std::sort(c.variants.begin(), c.variants.end(),
            [](const Variant& a, const Variant& b) { return a.base < b.base; });
  for (const Variant& v : c.variants) {
    if (c.error.empty() && (v.set1.empty() || v.set2.empty())) {
      c.error = v.name + ": Set1 or Set2 not found";
    }
  }
}

// Every ADDON_DATA/<package>/MOD.xml's <Course Key Path> lines.
std::vector<Course> Scan() {
  std::vector<Course> courses;
  const std::filesystem::path root = AddonRoot();
  std::error_code ec;
  if (root.empty() || !std::filesystem::is_directory(root, ec)) {
    return courses;
  }
  std::vector<std::filesystem::path> packages;
  for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_directory(ec) && !toc_xml::FileIn(it->path(), "MOD.xml").empty()) {
      packages.push_back(it->path());
    }
  }
  std::sort(packages.begin(), packages.end());
  for (const std::filesystem::path& dir : packages) {
    const std::string text = toc_xml::Read(toc_xml::FileIn(dir, "MOD.xml"));
    const std::vector<toc_xml::Element> mod = toc_xml::Elements(text, "Mod");
    if (mod.empty()) {
      continue;
    }
    for (const toc_xml::Element& e : toc_xml::Elements(mod[0].body, "Course")) {
      Course c;
      c.package = dir.filename().string();
      c.key = toc_xml::Attribute(e.head, "Key");
      c.options = toc_xml::FileIn(dir, toc_xml::Attribute(e.head, "Path"));
      if (c.options.empty()) {
        c.name = c.key;
        c.error = "no COURSE.xml at " + toc_xml::Attribute(e.head, "Path");
      } else {
        ReadCourse(c);
      }
      SBX_LOG_INFO("kd3_test: {} from {}: {}", c.key, c.package,
                   c.error.empty() ? std::to_string(c.variants.size()) + " variant(s)" : c.error);
      courses.push_back(std::move(c));
    }
  }
  return courses;
}

// A file's game:\ path ("ADDON_DATA\..."), printable ASCII, or empty.
std::string GamePath(const std::filesystem::path& file) {
  std::string path = "ADDON_DATA";
  for (const auto& part : file.lexically_relative(AddonRoot())) {
    path += "\\" + part.string();
  }
  for (char c : path) {
    if (c < 0x20 || c > 0x7E) {
      return {};
    }
  }
  return path.find("..") == std::string::npos ? path : std::string();
}

// A guest copy of `text` from the game's operator new, kept for later loads.
uint32_t GuestString(Guest& g, const std::string& text) {
  if (auto it = g_guest_strings.find(text); it != g_guest_strings.end()) {
    return it->second;
  }
  const uint32_t at = uint32_t(g.Call(sub_8258C000, uint32_t(text.size() + 1)));  // operator new
  if (at != 0) {
    std::memcpy(At<char>(at), text.c_str(), text.size() + 1);
    g_guest_strings[text] = at;
  }
  return at;
}

u32_be* TocEntry(uint32_t id) {
  return At<u32_be>(*At<u32_be>(kBuildCrsTocPointer) + 16 * (id - kFirstCrsId + 1));
}

// The test course's TOC entries as they were before any course was served.
void RestoreEntries() {
  for (const auto& [id, at] : g_saved_entries) {
    u32_be* entry = TocEntry(id);
    entry[0] = g_saved_words[at];
    entry[1] = g_saved_words[at + 1];
    entry[2] = g_saved_words[at + 2];
  }
}

// The course's variant served over the test course's ids (game thread, the
// menus idle). "" when served, else why not.
std::string Serve(Guest& g, const Course& c, const Variant& v) {
  const uint32_t record = *At<u32_be>(kCourseTable + kTestCourseRow * 8 + 4);
  const u32_be* words = At<u32_be>(record);
  const uint32_t areas = words[4];
  const uint32_t first = words[6], last = words[7];
  if (areas != 1 || last < first) {
    return "the test course's record isn't one area";
  }
  if (v.models.size() != last - first + 1) {
    return std::to_string(v.models.size()) + " models (the test course has " +
           std::to_string(last - first + 1) + ")";
  }
  std::vector<std::pair<uint32_t, std::filesystem::path>> files = {
      {words[0], c.mesh}, {words[1], c.route}, {words[2], v.set2}, {words[3], v.set1},
      {words[5], v.light}};
  for (uint32_t i = 0; i < v.models.size(); ++i) {
    files.push_back({first + i, v.models[i]});
  }
  Served served;
  served.key = c.key;
  served.options = c.options;
  served.set2_id = words[2];
  std::map<uint32_t, uint32_t> sizes;
  const std::vector<uint32_t> in_memory = texture_library::Ids();
  for (const auto& [id, file] : files) {
    if (std::find(in_memory.begin(), in_memory.end(), id) != in_memory.end()) {
      return "id " + std::to_string(id) + " is a texture library id (served from memory)";
    }
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(file, ec);
    const std::string path = GamePath(file);
    if (ec || size == 0 || size > UINT32_MAX || path.empty()) {
      return "can't serve " + file.filename().string();
    }
    const uint32_t guest_path = GuestString(g, path);
    if (guest_path == 0) {
      return "no guest memory for the paths";
    }
    served.paths[id] = guest_path;
    sizes[id] = uint32_t(size);
  }
  for (const auto& [id, size] : sizes) {
    u32_be* entry = TocEntry(id);
    if (!g_saved_entries.count(id)) {
      g_saved_entries[id] = uint32_t(g_saved_words.size());
      g_saved_words.insert(g_saved_words.end(), {entry[0], entry[1], entry[2]});
    }
    entry[0] = 0;     // start sector: a loose file
    entry[1] = size;  // stored size
    entry[2] = 0;     // stored as is
  }
  g_served = std::move(served);
  SBX_LOG_INFO("kd3_test: {} ({}) served over the test course: {} files", c.key, v.name,
               files.size());
  return {};
}

void Restore() {
  RestoreEntries();
  if (!g_served.key.empty()) {
    SBX_LOG_INFO("kd3_test: the test course's own files again (was {})", g_served.key);
  }
  g_served = {};
}

// The player's racer on the set-up's frame: the garage's selected car with its
// settings, or the RX-7 with stock settings.
void AddPlayer(Guest& g, guest::StackFrame& frame, bool garage_car) {
  game::SaveData* save = game::SaveDataOf(0);
  Car* car = At<Car>(frame.Local(80));
  const uint32_t automatic = save->options.unknown_0[5];
  float distance = 0.0f;
  if (garage_car) {
    SavedCar& saved = save->garage.Selected();
    game::race_setup::InitCar(g, car);
    saved.unknown_1960 = automatic;
    car->unknown_3892 = automatic;
    g.Call(sub_8258CB90, car, saved.car, SavedCar::kCarBytes);  // memcpy
    distance = float(saved.distance);
  } else {
    g.Call(sub_820FF958, car);  // RacerRecord::Init (the car is its first)
    game::race_setup::SetModel(g, car, kDefaultCar);
    car->unknown_3892 = automatic;
  }
  game::RefreshCar(g, *car);
  g.ctx.f1.f64 = double(distance);
  g.Call(sub_82101910, car, 0u, 0u, 0u);  // Race::AddRacer (f1 the distance)
}

// As the Free Run menu's own race (Type7ListScreen::SetUpRace), on the test course.
void SetUpFreeRunMenuRace(Guest& g, int32_t base, bool garage_car) {
  guest::StackFrame frame(g.ctx, kFrameBytes);
  g.Call(sub_82102330);  // RaceData::ResetGlobal
  game::race_setup::ClearStages(g, &Race()->stages);
  g.Call(sub_820FFAB8, uint32_t(base));  // RaceData::SetCourseVariant
  Race()->play_mode = kFreeRunPlayMode;
  Race()->race_mode = kFreeRunRaceMode;
  g.Call(sub_82101EC0, kTestCourse, kTestRoute);  // Race::SetRoute
  g.Call(sub_820FFA68, 0u);                       // no traffic
  g.Call(sub_820FFA88, 0u);
  AddPlayer(g, frame, garage_car);
  game::race_setup::StagesAddRacer(&Race()->stages, 0, 2, kStageBuilt);
  g.Call(sub_82101978, kFreeRunStage);  // Race::AddStage
  g.Call(sub_821021D0);                 // Race::PlaceRacers
}

// As Car Settings' test run (CarSettings::SetUpTestRun, course 0) with the
// garage's car.
void SetUpGarageRace(Guest& g, int32_t base) {
  guest::StackFrame frame(g.ctx, kFrameBytes);
  g.Call(sub_82102330);  // RaceData::ResetGlobal
  game::race_setup::ClearStages(g, &Race()->stages);
  Race()->play_mode = RaceData::kPlayCareer;
  Race()->race_mode = 2;
  g.Call(sub_82101EC0, kTestCourse, kTestRoute);  // Race::SetRoute
  g.Call(sub_820FFA68, 0u);
  AddPlayer(g, frame, true);
  Race()->race_mode = kTestRunRaceMode;
  g.Call(sub_82101978, kFreeRunStage);   // Race::AddStage
  g.Call(sub_820FFAB8, uint32_t(base));  // RaceData::SetCourseVariant
  Race()->camera_flags |= kTestRunFlag;
  g.Call(sub_820FFC00, &Race()->stages, 1u);  // Stages::SetWord808
  g.Call(sub_821021D0);                       // Race::PlaceRacers
}

bool GarageHasCar() {
  const game::SaveData* save = game::SaveDataOf(0);
  return save != nullptr && int16_t(save->garage.list.count) > 0;
}

// The request taken and its course served when it can start here. Unlocked
// before the race is set up: its loads ask LoosePath.
std::optional<Request> TakeRequest(Guest& g, Where where, bool idle, const char* busy) {
  g_where.store(uint8_t(where));
  g_where_at.store(Now());
  std::lock_guard lock(g_mutex);
  if (g_restore && idle) {
    g_restore = false;
    Restore();
    g_outcome = "The test course's own files again";
  }
  if (!g_request) {
    return std::nullopt;
  }
  if (Clock::now() - g_asked > kRequestLife) {
    g_request.reset();
    g_outcome = std::string("Not started: ") + (idle ? "timed out" : busy);
    return std::nullopt;
  }
  if (!idle) {
    g_outcome = std::string("Waiting: ") + busy;
    return std::nullopt;
  }
  std::optional<Request> request = std::move(g_request);
  g_request.reset();
  const Course& c = request->course;
  if (const std::string error = Serve(g, c, c.variants[request->variant]); !error.empty()) {
    g_outcome = "Not started: " + c.key + ": " + error;
    SBX_LOG_ERROR("kd3_test: {} not served: {}", c.key, error);
    return std::nullopt;
  }
  return request;
}

bool Take(Guest& g, Where where, bool idle, const char* busy) {
  const std::optional<Request> request = TakeRequest(g, where, idle, busy);
  if (!request) {
    return false;
  }
  const bool garage_car = where == Where::kGarage || (request->garage_car && GarageHasCar());
  if (where == Where::kGarage) {
    SetUpGarageRace(g, request->base);
  } else {
    SetUpFreeRunMenuRace(g, request->base, garage_car);
  }
  const char* car = garage_car ? "the garage's car" : "the RX-7";
  const char* time = kBaseTimes[request->base];
  {
    std::lock_guard lock(g_mutex);
    g_outcome = "Started: " + request->course.name + " (" + time + ") with " + car;
  }
  SBX_LOG_INFO("kd3_test: free run on {} ({}) from the {} with {}", request->course.key, time,
               where == Where::kGarage ? "garage" : "Free Run menu", car);
  return true;
}

Where WhereNow() {
  if (Now() - g_where_at.load() >
      std::chrono::duration_cast<Clock::duration>(kWhereLife).count()) {
    return Where::kNone;
  }
  return Where(g_where.load());
}

}  // namespace

uint32_t LoosePath(uint32_t id) {
  std::lock_guard lock(g_mutex);
  const auto it = g_served.paths.find(id);
  return it != g_served.paths.end() ? it->second : 0;
}

std::filesystem::path OptionsFile(uint32_t areas) {
  std::lock_guard lock(g_mutex);
  return !g_served.key.empty() && areas == g_served.set2_id ? g_served.options
                                                            : std::filesystem::path{};
}

bool TakeInFreeRunMenu(Guest& g, bool idle, const char* busy) {
  return Take(g, Where::kFreeRunMenu, idle, busy);
}

bool TakeInGarage(Guest& g, bool idle, const char* busy) {
  return Take(g, Where::kGarage, idle, busy);
}

void DrawTab() {
  ImGui::TextDisabled("Temporary, until addon courses load on their own.");
  if (!g_scanned || ImGui::Button("Rescan ADDON_DATA")) {
    g_courses = Scan();
    g_scanned = true;
    g_course = std::clamp(g_course, 0, std::max(int(g_courses.size()) - 1, 0));
  }
  if (g_courses.empty()) {
    ImGui::TextUnformatted("No course packages in ADDON_DATA.");
    return;
  }
  auto course_label = [](const Course& c) { return c.name + " (" + c.package + ")"; };
  if (ImGui::BeginCombo("Course", course_label(g_courses[size_t(g_course)]).c_str())) {
    for (int i = 0; i < int(g_courses.size()); ++i) {
      if (ImGui::Selectable(course_label(g_courses[size_t(i)]).c_str(), i == g_course)) {
        g_course = i;
        g_variant = 0;
      }
    }
    ImGui::EndCombo();
  }
  const Course& c = g_courses[size_t(g_course)];
  if (!c.error.empty()) {
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", c.error.c_str());
    return;
  }
  // One variant serves every time; with several, each is its own time.
  const bool one = c.variants.size() == 1;
  const int times = one ? 3 : int(c.variants.size());
  g_variant = std::clamp(g_variant, 0, times - 1);
  auto time_label = [&](int i) {
    return one ? std::string(kBaseTimes[i]) : c.variants[size_t(i)].name;
  };
  if (ImGui::BeginCombo("Time", time_label(g_variant).c_str())) {
    for (int i = 0; i < times; ++i) {
      if (ImGui::Selectable(time_label(i).c_str(), i == g_variant)) {
        g_variant = i;
      }
    }
    ImGui::EndCombo();
  }
  const char* cars[] = {"Garage car", "RX-7"};
  ImGui::Combo("Car", &g_car, cars, 2);
  const Where where = WhereNow();
  ImGui::BeginDisabled(where == Where::kNone);
  if (ImGui::Button("Load")) {
    Request r;
    r.course = c;
    r.variant = one ? 0 : size_t(g_variant);
    r.base = one ? g_variant : c.variants[size_t(g_variant)].base;
    r.garage_car = g_car == 0;
    std::lock_guard lock(g_mutex);
    g_request = std::move(r);
    g_asked = Clock::now();
    g_outcome = "Asked";
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::TextDisabled("%s", where == Where::kFreeRunMenu ? "Free Run menu"
                            : where == Where::kGarage  ? "Garage (its car)"
                                                       : "Open the Free Run menu or the garage");
  std::string served, outcome;
  {
    std::lock_guard lock(g_mutex);
    if (g_request && Clock::now() - g_asked > kRequestLife) {
      g_request.reset();
      g_outcome = "Not started: open the Free Run menu or the garage's top menu";
    }
    served = g_served.key;
    outcome = g_outcome;
  }
  if (!outcome.empty()) {
    ImGui::TextUnformatted(outcome.c_str());
  }
  if (!served.empty()) {
    ImGui::Text("Over the test course: %s", served.c_str());
    if (ImGui::Button("Restore test course")) {
      std::lock_guard lock(g_mutex);
      g_restore = true;
    }
  }
}

}  // namespace kd3_test
