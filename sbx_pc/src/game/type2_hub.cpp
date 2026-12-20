// The type 2 mode's hub (the garage's top menu): its
// machine, the menu, the unlock and record notices with their images, the
// status line and the car on the stand. Its pages, menu cursor and data are
// globals its Create allocates; UI movie 0 shows it.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/car_spec.h"
#include "game/data_tables.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/model.h"
#include "game/physics.h"
#include "game/save_interface.h"
#include "game/type67_modes.h"
#include "game/vehicle.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/stand_models.h"
#include "game/type2_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/ui_movie_text.h"
#include "game/xapi.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "renderer/resource_hooks.h"
#include "subtick/per_frame_logic.h"

namespace {

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;


constexpr uint32_t kFadeInPasses = 0x82001BE4;   // Read-only.
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // Read-only.
constexpr int32_t kQuickFade = 60;

// The hub's globals: [each] the object.
constexpr uint32_t kHubPages = 0x826C7EB8;
constexpr uint32_t kHubMenu = 0x826C7EBC;
constexpr uint32_t kHubData = 0x826C7EC0;

constexpr uint32_t kHubMovie = 0;
constexpr uint32_t kHubAsset = 22544;
constexpr uint32_t kDialogMovie = 16;
constexpr uint32_t kRecordMovie = 17;

// The unlocks' images: the two assets of image i, and the archive's callback
// that makes their textures (Type2Hub::ImageLoaded).
constexpr uint32_t kFirstImageAsset = 22695;
constexpr uint32_t kSecondImageAsset = 22740;
constexpr int32_t kImageCount = 46;
constexpr uint32_t kImageLoaded = 0x8218B708;

// The hub's states (the front-end screens' shared shape).
enum HubState : uint32_t {
  kLoadMovie = 1,
  kStart = 4,
  kLeaving = 7,
  kWaiting = 9,
  kToTitle = 10,
  kLeftForTitle = 14,
};

// The hub's pages (UpdatePage's table).
enum HubPage : int32_t {
  kMenuPage = 0,
  kOtherScreenPage = 2,  // Another screen (the spec sheet, the player record) shows.
  kChoosePage = 3,
  kNoticePage = 4,
  kRecordPage = 5,
  kSavePromptPage = 6,
};

// The hub's transitions (Update's table).
enum HubTransition : int32_t {
  kFadeInMenu = 0,
  kShowCursor = 1,
  kMoveCursor = 2,
  kFadeOut = 3,
  kFadeBackIn = 4,
  kFadeInNotice = 5,
  kNoticesDone = 6,
  kMenuAfterNotices = 7,
  kNextUnlockFadeIn = 8,
  kNextUnlockFadeOut = 9,
  kNextPageIn = 10,
  kNextPageOut = 11,
  kBack = 12,
};

// Messages to the mode.
enum HubMessage : uint32_t {
  kLeaveMessage = 4,
  kLeaveScreenMessage = 5,
  kOpenSpecSheet = 24,
  kOpenUserInfo = 27,
  kOpenQuestion = 34,
  kOpenRecord = 35,
  kOpenSavePrompt = 43,
};

// The menu's rows.
constexpr int32_t kLastRow = 7;
constexpr int32_t kCarSettingsRow = 2;

// Buttons.
constexpr uint32_t kSpecSheetButton = 163;
constexpr uint32_t kRecordButton = 164;

// Menu sounds.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundBack = 2;
constexpr uint32_t kSoundRefused = 3;
constexpr uint32_t kSoundMove = 4;

// The hub's data block (VirtualAlloc'd 68 bytes; its fields reach past them,
// inside the page).
struct HubData {
  u32_be status_set;       // SetUpStatus has run (Reenter fades the menu back in).
  u32_be to_title;         // The quit row was picked: Destroy leaves for the title.
  u32_be stand_ready;      // The selected car's model is made and on the stand.
  u32_be uses_car0_parts;  // The selected car's spec has no parts of its own: rows 1 and 2 are off.
  u32_be busy_shown;
  u32_be interrupted;  // Message 48 (the mode's interrupt): the record's notice waits.
  u32_be dialog;       // The question asked: 0 quit, 1 the second question, 2 the record.
  u32_be answer;       // The dialog's: 0 yes, 1 no, 2 back.
  EventImageList first_images;
  EventImageList second_images;
  u32_be image_bits[2];      // The images the unlocks show.
  SaveUnlock record_notice;  // From the save's record notices.
  SaveUnlock notice;         // The unlock shown (entry -1 none yet).
  u32_be saved_textures[2];  // Movie 0's textures 9 and 8, put back on unload.
};
GUEST_OFFSET(HubData, first_images, 32);
GUEST_OFFSET(HubData, second_images, 220);
GUEST_OFFSET(HubData, image_bits, 408);
GUEST_OFFSET(HubData, record_notice, 416);
GUEST_OFFSET(HubData, notice, 428);
GUEST_OFFSET(HubData, saved_textures, 440);
GUEST_SIZE(HubData, 448);

// The movie's texture words the notices' images go in.
constexpr uint32_t kFirstImageTexture = 9;
constexpr uint32_t kSecondImageTexture = 8;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return At<ScreenPages>(Global(kHubPages)); }
MenuCursor* Menu() { return At<MenuCursor>(Global(kHubMenu)); }
HubData* Data() { return At<HubData>(Global(kHubData)); }
GarageStageHolder* Stage() { return At<StandScreens>(Global(kStandScreens))->holder.get(); }
u32_be* MovieTextures(UiMovie* movie) { return At<u32_be>(movie->textures.data); }

using base::TruncateToInt32;

using game::FadesDone;

using game::ShowPage;

using game::PlayAnimation;

// UiMovie::SetText (sub_8211C3C8) on a scene's child with at most one argument.
void SetText(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t string,
             uint64_t argument = 0) {
  UiMovieSetText(g, movie, scene, child, string, argument);
}

using game::SetPictureFrame;

// UiMovie::RevealText (sub_8211DA40): the text's next page shown; false when
// there was none. HasMoreText (sub_8211DA98).
bool RevealText(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  return UiMovieRevealText(g, movie, scene, child) != 0;
}
bool HasMoreText(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  return UiMovieHasMoreText(g, movie, scene, child) != 0;
}

// DataTables::Entry56 (sub_821172F8), and the unlock entry's fields.
const DataEntry56* DataEntry(Guest& g, uint32_t table, int32_t entry) {
  return game::DataTableEntry56(table, entry);
}
int32_t NextPageOffset(const DataEntry56* entry) { return int32_t(entry->unknown_4[1]); }
uint32_t TitleString(const DataEntry56* entry) { return entry->unknown_4[2]; }
int32_t ImageIndex(const DataEntry56* entry) { return int32_t(entry->unknown_4[3]); }

// A message posted to the mode.
void Post(MessageDispatcher* mode, uint32_t message) { QueueMessage(mode, message); }

// The movie's dialog's question: its title string and the cursor's row.
void AskQuestion(Guest& g, uint32_t title, uint32_t row) {
  constexpr uint32_t kYesString = 2;
  constexpr uint32_t kNoString = 3;
  UiMovie* dialog = FindMovie(kDialogMovie);
  SetText(g, dialog, -1, 0, title);
  SetText(g, dialog, 1, 3, kYesString);
  SetText(g, dialog, 1, 4, kNoString);
  dialog->cursor = row;
}

// The selected garage car of player 0 copied to `to` (memcpy, 1,964 bytes).
void CopySelectedCar(Guest& g, uint32_t to) {
  SavedCar& car = SaveDataOf(0)->garage.Selected();
  renderer::Memcpy(g, to, AddressOf(&car), uint32_t(sizeof(SavedCar)));  // memcpy
}

// A saved car's id (its first bytes are a car object's).
uint32_t SavedCarId(uint32_t saved_car) { return At<Car>(saved_car)->car_id; }

// CarModels::BlockOf (sub_82158AD0) of a saved car's model.
uint32_t ModelBlockOf(Guest& g, uint32_t saved_car) {
  return game::CarModelBlock(SavedCarId(saved_car));
}

// ---- The images

// Type2Hub::ImageLoaded: the archive's callback with an image's file. Its
// XPR made (24 bytes), the texture record (12 bytes: the texture, its first
// level's width and height), the file freed, the image marked loaded.
void ImageLoaded(Guest& g, uint32_t buffer, EventImage* image) {
  constexpr uint32_t kXPRBytes = 24;
  constexpr uint32_t kTextureBytes = 12;
  struct TextureRecord {
    u32_be texture;
    u32_be width;
    u32_be height;
  };
  struct LevelDesc {  // Texture::GetLevelDesc's.
    uint8_t unknown_0[24];
    u32_be width;
    u32_be height;
  };
  guest::StackFrame frame(g.ctx, 144);
  image->unknown_12 = AllocPages(g, kXPRBytes);
  texture_library::CreateXpr(g, At<game::XPR>(uint32_t(image->unknown_12)), buffer);  // XPR::Create
  image->texture = AllocPages(g, kTextureBytes);
  const uint32_t texture = game::XprGetTexture(At<game::XPR>(uint32_t(image->unknown_12)), 0u);  // XPR::GetTexture
  At<TextureRecord>(image->texture)->texture = texture;
  renderer::device::GetTextureLevelDesc(
      At<renderer::device::TextureHeader>(uint32_t(At<TextureRecord>(image->texture)->texture)), 0u,
      At<renderer::device::SurfaceDescription>(frame.Local(80)));  // Texture::GetLevelDesc
  const LevelDesc* desc = At<LevelDesc>(frame.Local(80));
  At<TextureRecord>(image->texture)->width = desc->width;
  At<TextureRecord>(image->texture)->height = desc->height;
  FreePages(g, buffer);
  image->loaded = 1;
}

}  // namespace

// Type2Hub::FreeImage
void game::Type2HubFreeImage(Guest& g, EventImage* image) {
  image->loaded = 0;
  FreePages(g, image->texture);
  FreePages(g, image->unknown_12);
}

namespace {

// Type2Hub::FreeImages: both lists emptied from the last.
void FreeImages(Guest& g, HubData* data) {
  for (EventImageList* list : {&data->first_images, &data->second_images}) {
    while (list->count != 0) {
      list->count = list->count - 1;
      const uint32_t image = list->images[list->count];
      game::Type2HubFreeImage(g, At<EventImage>(image));
      FreePages(g, image);
    }
  }
}

// Type2Hub::ImagesLoadedA and B: every image of the list is in.
bool ImagesLoaded(const EventImageList* list) {
  for (uint32_t i = 0; i < list->count; i++) {
    if (At<EventImage>(list->images[i])->loaded == 0) {
      return false;
    }
  }
  return true;
}

// One of an image's two files: a cleared buffer of its size, the image's
// record added to the list, the archive's load.
void LoadImageFile(Guest& g, EventImageList* list, uint32_t asset, int32_t index) {
  constexpr uint32_t kRecordBytes = 16;
  const uint32_t size = ArchiveAssetSize(asset);  // Archive::AssetSize
  const uint32_t buffer = AllocPages(g, size);
  game::xapi::FillMemory(buffer, 0u, size);  // XMemSet
  const uint32_t record = AllocPages(g, kRecordBytes);
  EventImage* image = At<EventImage>(record);
  image->index = uint32_t(index);
  image->loaded = 0;
  image->texture = 0;
  image->unknown_12 = 0;
  list->images[list->count] = record;
  list->count = list->count + 1;
  ArchiveLoad(g, asset, buffer, kImageLoaded, record, 0u, 0u);  // Archive::Load
}

// Type2Hub::LoadNoticeImage
void LoadNoticeImage(Guest& g, HubData* data, int32_t index) {
  LoadImageFile(g, &data->first_images, kFirstImageAsset + uint32_t(index), index);
  LoadImageFile(g, &data->second_images, kSecondImageAsset + uint32_t(index), index);
}

// Type2Hub::LoadNoticeImages: the images marked.
void LoadNoticeImages(Guest& g) {
  for (int32_t i = 0; i < kImageCount; i++) {
    if ((Data()->image_bits[i >> 5] & (1u << (i & 31))) != 0) {
      LoadNoticeImage(g, Data(), i);
    }
  }
}

// Type2Hub::MarkNoticeImages: every image the save's unlocks show (each
// unlock's chain of entries) marked.
void MarkNoticeImages(Guest& g) {
  SaveData* save = SaveDataOf(0);
  for (uint32_t i = 0; i < save->unknown_117168; i++) {
    const SaveUnlock& unlock = save->unlocks[i];
    int32_t entry = unlock.entry;
    for (;;) {
      const DataEntry56* data_entry = DataEntry(g, unlock.table, entry);
      const int32_t image = ImageIndex(data_entry);
      if (image >= 0) {
        Data()->image_bits[image >> 5] = Data()->image_bits[image >> 5] | (1u << (image & 31));
      }
      if (NextPageOffset(data_entry) == 0) {
        break;
      }
      entry += NextPageOffset(data_entry);
    }
  }
}

// Type2Hub::ShowNoticeImage: the unlock's image (its two textures, 0 when
// not loaded) put in movie 0.
void ShowNoticeImage(int32_t index) {
  auto texture_of = [index](const EventImageList& list) -> uint32_t {
    for (uint32_t i = 0; i < list.count; i++) {
      const EventImage* image = At<EventImage>(list.images[i]);
      if (image->index == uint32_t(index)) {
        return image->texture;
      }
    }
    return 0;
  };
  UiMovie* movie = FindMovie(kHubMovie);
  MovieTextures(movie)[kFirstImageTexture] = texture_of(Data()->first_images);
  MovieTextures(movie)[kSecondImageTexture] = texture_of(Data()->second_images);
}

// ---- The notices

// The notices' answers (NextNotice's).
enum NoticeFound : uint32_t { kNextPage = 0, kNextUnlock = 1, kNoUnlock = 2 };

// Type2Hub::NextNotice: the shown unlock's next page, else the save's next
// unlock not yet shown (marked shown), else none (the unlocks cleared).
uint32_t NextNotice(Guest& g) {
  HubData* data = Data();
  if (data->notice.entry != -1) {
    const DataEntry56* entry = DataEntry(g, data->notice.table, data->notice.entry);
    if (NextPageOffset(entry) != 0) {
      Data()->notice.entry = Data()->notice.entry + NextPageOffset(entry);
      return kNextPage;
    }
  }
  SaveData* save = SaveDataOf(0);
  const uint32_t count = save->unknown_117168;
  for (uint32_t i = 0; i < count; i++) {
    SaveUnlock& unlock = save->unlocks[i];
    if (unlock.shown == 0) {
      unlock.shown = 1;
      Data()->notice = unlock;
      return kNextUnlock;
    }
  }
  SaveDataOf(0)->unknown_117168 = 0;
  return kNoUnlock;
}

// Type2Hub::NextNotice2: the save's next record notice not yet shown (marked
// shown), else none (the notices cleared).
bool NextRecordNotice() {
  SaveData* save = SaveDataOf(0);
  for (uint32_t i = 0; i < save->record_notice_count; i++) {
    SaveUnlock& notice = save->record_notices[i];
    if (notice.shown == 0) {
      notice.shown = 1;
      Data()->record_notice = notice;
      return true;
    }
  }
  save->record_notice_count = 0;
  return false;
}

// Type2Hub::ShowNotice: the unlock's title and page, its image, the more
// marker.
void ShowNotice(Guest& g) {
  constexpr uint32_t kUnlockTitleString = 4651;
  constexpr uint32_t kUnlockTextString = 6858;
  UiMovie* movie = FindMovie(kHubMovie);
  const DataEntry56* entry = DataEntry(g, Data()->notice.table, Data()->notice.entry);
  SetText(g, movie, 0, 1, kUnlockTitleString + TitleString(entry));
  SetText(g, movie, 0, 2, kUnlockTextString + uint32_t(int32_t(Data()->notice.entry)));
  ShowNoticeImage(ImageIndex(entry));
  const bool more = HasMoreText(g, movie, 0, 2);
  UiMovieFindNode(movie, 0, 0)->visible = more ? 1 : 0;
}

// Type2Hub::SetRecordText: movie 17's text, the record's string.
void SetRecordText(Guest& g) {
  constexpr uint32_t kRecordString = 7702;
  SetText(g, FindMovie(kRecordMovie), -1, 0,
          kRecordString + uint32_t(int32_t(Data()->record_notice.entry)));
}

// ---- The status, prompts and menu

// Type2Hub::SetUpStatus: the player's name, money and day (at most 999), the
// day's weekday picture; the stand's plates.
void SetUpStatus(Guest& g) {
  constexpr int32_t kStatusScene = 8;
  constexpr uint32_t kNumberString = 8;
  constexpr int32_t kMaxDay = 999;
  UiMovie* movie = FindMovie(kHubMovie);
  SaveData* save = SaveDataOf(0);
  const int32_t day = save->day;
  UiMovieSetChildNameText(g, movie, kStatusScene, 6, AddressOf(&save->unknown_8));
  UiMovieSetNumberText(g, movie, kStatusScene, 9, uint64_t(uint32_t(save->unknown_6116)));
  SetText(g, movie, kStatusScene, 13, kNumberString, uint64_t(uint32_t(day > kMaxDay ? kMaxDay : day)));
  SetPictureFrame(UiMovieFindNode(movie, kStatusScene, 11), uint32_t(day % 7));
  game::GarageStageSetPlates(Stage(), 1u);  // GarageStage::SetPlates
  Data()->status_set = 1;
  Data()->to_title = 0;
  Data()->stand_ready = 0;
}

// Type2Hub::SetPrompts: the three button prompts of scene 10, each a pair of
// picture frames; a pair with -1 hides its prompt.
void SetPrompts(int32_t a0, int32_t a1, int32_t b0, int32_t b1, int32_t c0, int32_t c1) {
  constexpr int32_t kPromptScene = 10;
  const int32_t firsts[3] = {a0, b0, c0};
  const int32_t seconds[3] = {a1, b1, c1};
  UiMovie* movie = FindMovie(kHubMovie);
  for (int32_t i = 0; i < 3; i++) {
    MovieGroup* prompt = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kPromptScene, i));
    MovieNode* first = UiMovieFindNode(movie, kPromptScene, prompt->first_child);
    MovieNode* second = UiMovieFindNode(movie, kPromptScene, prompt->first_child + 1);
    if (firsts[i] != -1 && seconds[i] != -1) {
      prompt->node.visible = 1;
      SetPictureFrame(first, uint32_t(firsts[i]));
      SetPictureFrame(second, uint32_t(seconds[i]));
    } else {
      prompt->node.visible = 0;
    }
  }
}

// The menu's prompts: accept, the spec sheet, the record.
void SetMenuPrompts() { SetPrompts(0, 0, 6, 2, 7, 3); }

// Type2Hub::FillMenu: the rows' names, the row's description (rows 2 and 3
// have their own when the car has no parts of its own), the prompts; then
// whether the selected car has parts of its own.
void FillMenu(Guest& g) {
  constexpr int32_t kRowScene = 11;
  constexpr int32_t kDescriptionScene = 9;
  constexpr uint32_t kRowStrings[8] = {109, 116, 111, 117, 118, 119, 113, 114};
  constexpr uint32_t kDescriptionString = 537;
  constexpr uint32_t kNoPartsString2 = 588;
  constexpr uint32_t kNoPartsString3 = 589;
  UiMovie* movie = FindMovie(kHubMovie);
  for (uint32_t i = 0; i < 8; i++) {
    SetText(g, movie, kRowScene, int32_t(5 + i), kRowStrings[i]);
  }
  const int32_t row = Menu()->row;
  UiMovieScrollText(g, movie, kDescriptionScene, 0u, 1u);
  UiMovieRestartTextScroll(g, movie, kDescriptionScene, 0u);      // UiMovie::RestartScroll
  uint32_t description = kDescriptionString + uint32_t(row);
  if (row == 2 && Data()->uses_car0_parts != 0) {
    description = kNoPartsString2;
  } else if (row == 3 && Data()->uses_car0_parts != 0) {
    description = kNoPartsString3;
  }
  SetText(g, movie, kDescriptionScene, 0, description);
  SetMenuPrompts();
  const CarSpec* spec = CarSpecOf(SavedCarId(AddressOf(&SaveDataOf(0)->garage.Selected())));
  Data()->uses_car0_parts = spec->block2.uses_car0_parts == 1 ? 1 : 0;
}

// Type2Hub::FillPlayerRecord: the user info screen's record from a copy of
// player 0's stats: three counts, the win rate (in percent), the distances,
// the play time, the garage's count.
void FillPlayerRecord(Guest& g) {
  constexpr uint32_t kRatePercent = 0x82002A10;  // 100.0, read-only.
  constexpr uint32_t kNoRate = 0x82000A24;       // 0.0, read-only.
  guest::StackFrame frame(g.ctx, 6176);
  UserInfoData* record = At<UserInfoData>(Global(kUserInfoData));
  SaveData* save = SaveDataOf(0);
  renderer::Memcpy(g, frame.Local(96), AddressOf(&save->stats), uint32_t(sizeof(SaveStats)));  // memcpy
  const SaveStats* stats = At<SaveStats>(frame.Local(96));
  record->counts[0] = uint32_t(int32_t(stats->wins));
  record->counts[1] = uint32_t(int32_t(stats->unknown_14));
  record->counts[2] = uint32_t(int32_t(stats->unknown_16));
  if (stats->race_count_22 != 0) {
    const float wins = float(double(int32_t(stats->wins)));
    const float races = float(double(int32_t(stats->race_count_22)));
    record->ratio = (wins / races) * float(*At<guest::f32_be>(kRatePercent));
  } else {
    record->ratio = float(*At<guest::f32_be>(kNoRate));
  }
  record->count_24 = uint32_t(int32_t(stats->unknown_5968));
  record->distances[0] = float(stats->unknown_5976);
  record->distances[1] = float(stats->pairs_5880[3].unknown_0);
  record->count_36 = uint32_t(TruncateToInt32(float(stats->distance_5992)));
  record->number_40 = uint32_t(int32_t(stats->points));
  const PlayTime* time = game::PlayTimeAdd(At<game::PlayTime>(frame.Local(80)), &save->stats);  // PlayTime::Add
  record->play_time = *time;
  record->pair[0] = uint32_t(int32_t(int16_t(save->garage.list.count)));
  record->pair[1] = save->garage.unknown_98412;
}

// ---- The spec sheet

constexpr uint32_t kSpecSheetData = 0x826C7F14;  // [it] the spec sheet's data.

// Type2Hub::FillSpecSheet (the menu's spec sheet button): a car object made
// from the saved car, its working data and power curve made; the sheet's
// figures from them.
void FillSpecSheet(Guest& g, uint32_t saved_car) {
  constexpr uint32_t kTwo = 0x820021A8;          // 2.0, read-only.
  constexpr uint32_t kTorqueScale = 0x82009E00;  // Read-only.
  // The spec's engine types 0 to 7 as the sheet's icons.
  constexpr uint32_t kEngineIcons[8] = {6, 2, 3, 4, 6, 0, 1, 5};
  guest::StackFrame frame(g.ctx, 5104);
  SpecSheetData* sheet = At<SpecSheetData>(Global(kSpecSheetData));
  Car* car = At<Car>(frame.Local(1152));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, frame.Local(1152), saved_car, SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  const SpecBlock2& spec = car->setup.block2;  // Car::GetSpecSheet
  CarData* data = At<CarData>(AddressOf(sheet->car_data));
  SetUpCarData(g, data, car);
  PowerCurve* curve = At<PowerCurve>(frame.Local(80));
  PowerCurveForEngine(g, At<PowerCurve>(frame.Local(80)),
                      data->drivetrain);  // PowerCurve::FromEngine
  PowerCurveShift(g, curve, 0);
  g.ctx.fpscr.disableFlushMode();
  const SavedCar* saved = At<SavedCar>(saved_car);
  const float two = *At<guest::f32_be>(kTwo);
  sheet->opened_by = 0;
  static_assert(sizeof(sheet->parts) == sizeof(CarOptions));
  std::memcpy(sheet->parts, &At<Car>(saved_car)->options, sizeof(sheet->parts));
  sheet->figures[0] = TruncateToInt32(float(saved->distance));
  const float wheels = float(double(float(data->axles[0].wheel_mass)) +
                             double(float(data->axles[1].wheel_mass)));
  sheet->figures[1] = TruncateToInt32(float(std::fma(double(wheels), double(two), double(float(data->mass)))));
  sheet->figures[2] = int32_t(uint32_t(spec.words_72[1]));
  sheet->figures[3] = int32_t(uint32_t(spec.words_72[3]));
  sheet->figures[4] = int32_t(uint32_t(spec.words_72[2]));
  sheet->car = SavedCarId(saved_car);
  sheet->maker = spec.unknown_129;
  sheet->layout = spec.unknown_130;
  if (spec.engine_type < 8) {
    sheet->engine_icon = kEngineIcons[spec.engine_type];
  }
  sheet->turbo = spec.turbo != 0 ? 1 : 0;
  sheet->displacement = spec.displacement;
  sheet->most_power = TruncateToInt32(float(curve->most_power));
  sheet->most_power_rpm = TruncateToInt32(float(curve->most_power_rpm));
  sheet->peak_torque = float(double(float(curve->peak_torque)) * double(float(*At<guest::f32_be>(kTorqueScale))));
  sheet->peak_rpm = TruncateToInt32(float(curve->peak_rpm));
}

// ---- The stand

// Type2Hub::PutCarOnStand: a car object made from the saved car (its stand
// bit set) and put on the stand.
void PutCarOnStand(Guest& g, uint32_t saved_car) {
  constexpr uint32_t kOnStand = 1;
  guest::StackFrame frame(g.ctx, 4000);
  Car* car = At<Car>(frame.Local(80));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, frame.Local(80), saved_car, SavedCar::kCarBytes);  // memcpy
  car->unknown_3888 = car->unknown_3888 | kOnStand;
  RefreshCar(g, *car);
  game::GarageStageSetCar(g, Stage(), frame.Local(80), -1);  // GarageStage::SetCar
}

// Type2Hub::ShowBusy and HideBusy: the busy marker's animations.
void ShowBusy(Guest& g) {
  UiMovie* movie = FindMovie(kHubMovie);
  PlayNamed(g, movie, 56);
  PlayNamed(g, movie, 54);
  LoopLastStarted(g, movie);
}

void HideBusy(Guest& g) {
  UiMovie* movie = FindMovie(kHubMovie);
  PlayNamed(g, movie, 57);
  FinishNamed(g, movie, 54);
}

// ---- The transitions (Update's table): r3 the started word, true once done

// The menu's fade in (from Transition0 and Transition7's openings).
void OpenMenuScenes(Guest& g, UiMovie* movie) {
  PlayAnimation(g, movie, 8, 0);
  LoopLastStarted(g, movie);
  PlayAnimation(g, movie, 15, 0);
  LoopLastStarted(g, movie);
}

// Transition0: the menu in, faded in.
bool FadeInMenu(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 0);
    OpenMenuScenes(g, movie);
    ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
    FillMenu(g);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// Transition1: the cursor's row highlighted (unless the row is off).
bool ShowCursor(Guest& g, u32_be* started) {
  constexpr int32_t kRowScene = 11;
  constexpr int32_t kCursorScene = 12;
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    const int32_t item = Menu()->row + 1;
    if (Data()->uses_car0_parts == 0 || (item != 2 && item != 3)) {
      PlayAnimation(g, movie, kRowScene, item + 1);
      LoopLastStarted(g, movie);
    }
    PlayAnimation(g, movie, kCursorScene, 1);
    UiMovieLoop(movie, kCursorScene, 1);
    if (Data()->uses_car0_parts != 0) {
      SetNodeColor(g, movie, kRowScene, 6, 2);
      SetNodeColor(g, movie, kRowScene, 7, 2);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// UiMovie::Finish (sub_8211DFF8) of one of a scene's animations.
void FinishScene(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  UiMovieFinish(g, movie, scene, animation);
}

// The menu's row list placed at its top or bottom.
constexpr uint32_t kRowsTop = 0x82000A24;     // 0.0, read-only.
constexpr uint32_t kRowsBottom = 0x82008860;  // 280.0, read-only.
void PlaceRows(UiMovie* movie, uint32_t y) {
  UiMovieFindNode(movie, 11, 0)->y = float(*At<guest::f32_be>(y));
}

// Transition2: the cursor moved: the old row's highlight ended, the new row's
// (or the refused rows' animations), the list scrolled at its ends, the
// row's description.
bool MoveCursor(Guest& g, u32_be* started) {
  constexpr int32_t kRowScene = 11;
  constexpr int32_t kDescriptionScene = 9;
  constexpr int32_t kScrollUp = 12;
  constexpr int32_t kScrollDown = 13;
  constexpr uint32_t kDescriptionString = 536;
  constexpr uint32_t kNoPartsString1 = 588;
  constexpr uint32_t kNoPartsString2 = 589;
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    const int32_t item = Menu()->row + 1;
    FinishScene(g, movie, kRowScene, Menu()->previous_row + 2);
    if (Data()->uses_car0_parts != 0 && (item == 2 || item == 3)) {
      PlayNamed(g, movie, 39);
      FinishNamed(g, movie, 39);
      PlayNamed(g, movie, 40, 1, 1);
      FinishNamed(g, movie, 40);
    } else {
      UiMoviePlay(g, movie, kRowScene, Menu()->row + 2, 1u, 0u, 0u, 0u);
      LoopLastStarted(g, movie);
    }
    FinishScene(g, movie, kRowScene, kScrollDown);
    FinishScene(g, movie, kRowScene, kScrollUp);
    const int32_t row = item - 1;
    const int32_t moved = Menu()->moved;
    if (moved == 1) {
      if (row == kLastRow) {
        PlaceRows(movie, kRowsBottom);
      } else {
        PlayAnimation(g, movie, kRowScene, kScrollDown);
      }
    } else if (moved == -1) {
      if (row == 0) {
        PlaceRows(movie, kRowsTop);
      } else {
        PlayAnimation(g, movie, kRowScene, kScrollUp);
      }
    }
    const int32_t new_item = Menu()->row + 1;
    UiMovieScrollText(g, movie, kDescriptionScene, 0u, 1u);
    uint32_t description = kDescriptionString + uint32_t(new_item);
    if (new_item == 2 && Data()->uses_car0_parts != 0) {
      description = kNoPartsString1;
    } else if (new_item == 3 && Data()->uses_car0_parts != 0) {
      description = kNoPartsString2;
    }
    SetText(g, movie, kDescriptionScene, 0, description);
    UiMovieRestartTextScroll(g, movie, kDescriptionScene, 0u);  // UiMovie::RestartScroll
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition12: back: the cursor on the quit row (its previous row too), the
// list at its bottom, the quit row's description.
bool Back(Guest& g, u32_be* started) {
  constexpr int32_t kRowScene = 11;
  constexpr int32_t kDescriptionScene = 9;
  constexpr int32_t kQuitAnimation = 9;
  constexpr uint32_t kQuitDescription = 544;
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    const int32_t row = Menu()->row;
    Menu()->row = kLastRow;
    Menu()->previous_row = kLastRow;
    FinishScene(g, movie, kRowScene, row + 2);
    PlayAnimation(g, movie, kRowScene, kQuitAnimation);
    UiMovieLoop(movie, kRowScene, kQuitAnimation);
    FinishScene(g, movie, kRowScene, 13);
    FinishScene(g, movie, kRowScene, 12);
    PlaceRows(movie, kRowsBottom);
    SetText(g, movie, kDescriptionScene, 0, kQuitDescription);
    UiMovieRestartTextScroll(g, movie, kDescriptionScene, 0u);  // UiMovie::RestartScroll
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

}  // namespace

// Transition3: the fade out.
bool game::Type2HubFadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    ScreenFadesFadeOut(*At<i32_be>(kFadeOutPasses), 0, 0, 0, 0);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

namespace {

// Transition4: back from another screen, faded in.
bool FadeBackIn(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    OpenMenuScenes(g, movie);
    ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

// Transition5: the hub opens on an unlock's notice.
bool FadeInNotice(Guest& g, u32_be* started) {
  constexpr int32_t kNoticeNamed = 2;
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 2);
    OpenMenuScenes(g, movie);
    PlayNamed(g, movie, kNoticeNamed);
    LoopNamed(movie, kNoticeNamed);
    ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
    SetPrompts(0, 0, -1, -1, -1, -1);
    ShowNotice(g);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// Transition6: the notices done, faded out.
bool NoticesDone(Guest& g, u32_be* started) {
  constexpr int32_t kNoticeNamed = 2;
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    FinishNamed(g, movie, kNoticeNamed);
    ScreenFadesFadeOut(kQuickFade, 0, 0, 0, 0);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

// Transition7: the menu after the notices, faded in (rows 1 and 2 grayed
// once done when the car has no parts of its own).
bool MenuAfterNotices(Guest& g, u32_be* started) {
  constexpr int32_t kRowScene = 11;
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 3);
    ScreenFadesFadeIn(kQuickFade, 0, 0, 0, 0);
    FillMenu(g);
    *started = 1;
  }
  RunUiMovie(g, movie);
  const bool done = FadesDone();
  if (done && Data()->uses_car0_parts != 0) {
    SetNodeColor(g, movie, kRowScene, 6, 2);
    SetNodeColor(g, movie, kRowScene, 7, 2);
  }
  return done;
}

// Transition8: the next unlock faded in.
bool NextUnlockFadeIn(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    ScreenFadesFadeIn(kQuickFade, 0, 0, 0, 0);
    PlayAnimation(g, movie, -1, 4);
    ShowNotice(g);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

// Transition9: the unlock faded out.
bool NextUnlockFadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    ScreenFadesFadeOut(kQuickFade, 0, 0, 0, 0);
    PlayAnimation(g, movie, -1, 5);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

// Transition10: the unlock's next page in.
bool NextPageIn(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 4);
    ShowNotice(g);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// Transition11: the page out.
bool NextPageOut(Guest& g, u32_be* started) {
  UiMovie* movie = FindMovie(kHubMovie);
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 5);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

constexpr TransitionStep kTransitions[] = {
    FadeInMenu,       ShowCursor,        MoveCursor,       game::Type2HubFadeOut, FadeBackIn,
    FadeInNotice,     NoticesDone,       MenuAfterNotices, NextUnlockFadeIn,
    NextUnlockFadeOut, NextPageIn,       NextPageOut,      Back,
};

// ---- The pages (UpdatePage's table): r3 the mode, r4 the machine

// Type2Hub::MenuPage: a move steps the cursor; accept fades out to the row's
// screen (rows 1 and 2 refused when the car has no parts of its own; the last
// row asks to quit); back; the spec sheet's and the record's buttons open them.
void MenuPage(Guest& g, MessageDispatcher* mode) {
  constexpr uint32_t kQuitTitle = 27;
  constexpr int32_t kQuitRow = 7;
  guest::StackFrame frame(g.ctx, 2112);
  MenuCursorUpdate(g, Menu());
  if (Menu()->moved != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(), kMoveCursor, kNoPage, kMenuPage);
    return;
  }
  if (MenuCursorPressed(g, Menu(), kMenuAccept)) {
    const int32_t row = Menu()->row;
    if (row < 0 || row > kQuitRow) {
      return;
    }
    if (row == kQuitRow) {
      PlayMenuSound(g, kSoundAccept);
      AskQuestion(g, kQuitTitle, 1);
      HidePage(Pages());
      Post(mode, kOpenQuestion);
      Data()->dialog = 0;
      SetPrompts(0, 0, 1, 1, -1, -1);
      return;
    }
    if ((row == 1 || row == 2) && Data()->uses_car0_parts != 0) {
      PlayMenuSound(g, kSoundRefused);
      return;
    }
    PlayMenuSound(g, kSoundAccept);
    StartTransition(Pages(), kFadeOut, kNoPage, kChoosePage);
    return;
  }
  if (MenuCursorPressed(g, Menu(), kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    StartTransition(Pages(), kBack, kNoPage, kMenuPage);
    return;
  }
  if (MenuCursorPressed(g, Menu(), kSpecSheetButton)) {
    PlayMenuSound(g, kSoundAccept);
    CopySelectedCar(g, frame.Local(96));
    FillSpecSheet(g, frame.Local(96));
    Post(mode, kOpenSpecSheet);
    ShowPage(Pages(), kOtherScreenPage);
    SetPrompts(6, 2, -1, -1, -1, -1);
    return;
  }
  if (MenuCursorPressed(g, Menu(), kRecordButton)) {
    PlayMenuSound(g, kSoundAccept);
    FillPlayerRecord(g);
    Post(mode, kOpenUserInfo);
    ShowPage(Pages(), kOtherScreenPage);
    SetPrompts(7, 3, -1, -1, -1, -1);
  }
}

// Type2Hub::Choose: the row's screen opened (message 5, then OpenSelected),
// or the quit row back to the title.
void Choose(MessageDispatcher* mode, FrontEndScreen* machine) {
  constexpr uint32_t kQuitRow = 7;
  const uint32_t row = uint32_t(int32_t(Menu()->row));
  if (row > kQuitRow) {
    return;
  }
  if (row == kQuitRow) {
    machine->machine.state = kToTitle;
    Data()->to_title = 1;
    return;
  }
  Post(mode, kLeaveScreenMessage);
}

// Type2Hub::NoticePage: accept shows the text's next page, else the next
// notice: the unlock's next page, the next unlock, the record's notice or the
// menu.
void NoticePage(Guest& g) {
  if (!MenuCursorPressed(g, Menu(), kMenuAccept)) {
    return;
  }
  PlayMenuSound(g, kSoundAccept);
  UiMovie* movie = FindMovie(kHubMovie);
  if (RevealText(g, movie, 0, 2)) {
    const bool more = HasMoreText(g, movie, 0, 2);
    UiMovieFindNode(movie, 0, 0)->visible = more ? 1 : 0;
    return;
  }
  switch (NextNotice(g)) {
    case kNextPage:
      StartTransition(Pages(), kNextPageOut, kNextPageIn, kNoticePage);
      break;
    case kNextUnlock:
      StartTransition(Pages(), kNextUnlockFadeOut, kNextUnlockFadeIn, kNoticePage);
      break;
    case kNoUnlock: {
      const int32_t next = NextRecordNotice() ? kRecordPage : kMenuPage;
      StartTransition(Pages(), kNoticesDone, kMenuAfterNotices, next);
      break;
    }
  }
}

// Type2Hub::RecordPage: the record's notice (its dialog, message 35).
void RecordPage(Guest& g, MessageDispatcher* mode) {
  SetRecordText(g);
  HidePage(Pages());
  Post(mode, kOpenRecord);
  Data()->dialog = 2;
}

// Type2Hub::SavePromptPage: the prompts by the save screen's state.
void SavePromptPage() {
  const uint32_t state = At<SaveScreenData>(Global(kSaveScreenData))->unknown_56;
  if (state == 0) {
    SetPrompts(-1, -1, -1, -1, -1, -1);
  } else if (state == 1) {
    SetPrompts(0, 0, -1, -1, -1, -1);
  }
}

// Type2Hub::UpdatePage (5, 1): the page's handler (pages 1 and 2 none).
void UpdatePage(Guest& g, FrontEndScreen* machine, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 128);  // The pages run below the original's frame.
  switch (Pages()->page) {
    case kMenuPage:
      MenuPage(g, mode);
      break;
    case kChoosePage:
      Choose(mode, machine);
      break;
    case kNoticePage:
      NoticePage(g);
      break;
    case kRecordPage:
      RecordPage(g, mode);
      break;
    case kSavePromptPage:
      SavePromptPage();
      break;
  }
}

// ---- The machine's handlers

// Type2Hub::Create
void CreateHub(Guest& g, FrontEndScreen* machine) {
  constexpr uint32_t kDataBytes = 68;
  machine->movie_loaded = 0;
  Global(kHubPages) = AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  Global(kHubMenu) = AllocPages(g, sizeof(MenuCursor));
  MenuCursor* menu = Menu();
  menu->first_row = 0;
  menu->wraps = 1;
  menu->row = 0;
  menu->previous_row = 0;
  menu->last_row = kLastRow;
  menu->moved = 0;
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  menu->shoulders_step_rows = 0;
  Global(kHubData) = AllocPages(g, kDataBytes);
  HubData* data = Data();
  data->status_set = 0;
  data->to_title = 0;
  data->stand_ready = 0;
  data->busy_shown = 0;
  data->interrupted = 0;
  data->record_notice.entry = -1;
  data->notice.entry = -1;
  data->first_images.count = 0;
  data->second_images.count = 0;
  data->image_bits[0] = 0;
  data->image_bits[1] = 0;
  Data()->interrupted = 0;
  MarkNoticeImages(g);
  machine->machine.state = machine->open_at_start != 0 ? kLoadMovie : kWaiting;
}

// Type2Hub::OpenMovie (1, 1): the selected garage car's model made on the
// stand (none with an empty garage), the movie opened, the notices' images
// loaded.
void OpenHubMovie(Guest& g) {
  guest::StackFrame frame(g.ctx, 2064);
  uint32_t block = 0;
  if (uint16_t(SaveDataOf(0)->garage.list.count) != 0) {
    CopySelectedCar(g, frame.Local(80));
    block = ModelBlockOf(g, frame.Local(80));
  }
  game::GarageStageMakeModel(g, Stage(), block, 1u);  // GarageStage::MakeModel
  UiMoviesOpen(g, kHubMovie, kHubAsset);
  LoadNoticeImages(g);
}

// The movie's two textures put back.
void RestoreTextures(UiMovie* movie) {
  MovieTextures(movie)[kFirstImageTexture] = Data()->saved_textures[0];
  MovieTextures(movie)[kSecondImageTexture] = Data()->saved_textures[1];
}

// Type2Hub::Start (4, 1): the movie's textures kept, the status set up; the
// first unlock's notice, else the record's, else the menu.
void StartHub(Guest& g) {
  UiMovie* movie = FindMovie(kHubMovie);
  Data()->saved_textures[0] = MovieTextures(movie)[kFirstImageTexture];
  Data()->saved_textures[1] = MovieTextures(movie)[kSecondImageTexture];
  SetUpStatus(g);
  if (NextNotice(g) != kNoUnlock) {
    StartTransition(Pages(), kFadeInNotice, kShowCursor, kNoticePage);
  } else {
    const int32_t next = NextRecordNotice() ? kRecordPage : kMenuPage;
    StartTransition(Pages(), kFadeInMenu, kShowCursor, next);
  }
  Data()->interrupted = 0;
}

// Type2Hub::Update (5, 0): the running transition to its end, else the movie
// run (not on the choose page); the busy marker; the stand's car drawn, or
// its model remade and the car put on it.
void UpdateHub(Guest& g) {
  constexpr uint32_t kCarOnStand = 14;
  guest::StackFrame frame(g.ctx, 2208);
  UiMovie* movie = FindMovie(kHubMovie);
  ScreenPages* pages = Pages();
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    if (pages->page != kChoosePage) {
      RunUiMovie(g, movie);
    }
  } else if (transition < 0) {
    FinishTransition(pages);
  } else if (size_t(transition) < std::size(kTransitions)) {
    const bool done = kTransitions[transition](g, &pages->unknown_24);
    if (done) {
      FinishTransition(Pages());
    }
  }
  const bool busy = game::GarageStageIsBusy(g, Stage()) != 0;  // GarageStage::IsBusy
  if (Data()->busy_shown == 0) {
    if (busy) {
      ShowBusy(g);
      Data()->busy_shown = 1;
    }
  } else if (!busy) {
    HideBusy(g);
    Data()->busy_shown = 0;
  }
  if (Pages()->page == kChoosePage) {
    return;
  }
  if (Data()->stand_ready != 0) {
    subtick::PerFrameLogic_GarageStageStep(g, AddressOf(Stage()), 0u, 1u);  // GarageStage::Draw
    return;
  }
  CopySelectedCar(g, frame.Local(160));
  const uint32_t block = ModelBlockOf(g, frame.Local(160));
  Data()->stand_ready = game::GarageStageReloadModel(g, Stage(), block);  // GarageStage::ReloadModel
  if (Data()->stand_ready != 0) {
    PutCarOnStand(g, frame.Local(160));
    game::GarageStageCommand(g, Stage(), kCarOnStand);  // GarageStage::Command
  }
}

// Type2Hub::Back (5, 6), (5, 26), (5, 45): another screen came back; the menu.
void BackToMenu() {
  ShowPage(Pages(), kMenuPage);
  SetMenuPrompts();
}

// The quit question answered yes: the fade out to the title (the play time
// counted).
void LeaveForTitle(Guest& g) {
  *At<u32_be>(kTitleOpened) = 0;
  StartTransition(Pages(), kFadeOut, kNoPage, kChoosePage);
  game::PlayTimeUpdate(SaveDataOf(0));  // PlayTime::Update
}

// Type2Hub::OnDialogDone (5, 42): by the question and its answer. The quit
// question: yes asks the second question, else the menu. The second: yes the
// save prompt (message 43), no leaves for the title, back the menu. The
// record: the next record notice, else the menu.
void OnDialogDone(Guest& g, MessageDispatcher* mode) {
  constexpr uint32_t kSecondQuestionTitle = 29;
  HubData* data = Data();
  const uint32_t dialog = data->dialog;
  const uint32_t answer = data->answer;
  if (dialog == 0) {
    if (answer == 0) {
      AskQuestion(g, kSecondQuestionTitle, 0);
      HidePage(Pages());
      Post(mode, kOpenQuestion);
      Data()->dialog = 1;
    } else if (answer < 3) {
      BackToMenu();
    }
  } else if (dialog == 1) {
    if (answer == 0) {
      ShowPage(Pages(), kSavePromptPage);
      Post(mode, kOpenSavePrompt);
    } else if (answer == 1) {
      LeaveForTitle(g);
    } else if (answer == 2) {
      BackToMenu();
    }
  } else if (dialog == 2) {
    if (data->interrupted != 1 && NextRecordNotice()) {
      ShowPage(Pages(), kRecordPage);
    } else {
      BackToMenu();
    }
  }
}

// Type2Hub::Unload (5, 5) -> 8: the movie finished, its textures put back;
// deleted when the screen deletes its movie.
void UnloadHub(Guest& g, FrontEndScreen* machine) {
  Data()->interrupted = 0;
  UiMovie* movie = FindMovie(kHubMovie);
  FinishMovie(g, movie);
  RestoreTextures(movie);
  if (machine->deletes_movie != 0) {
    DeleteMovie(g, kHubMovie);
    machine->movie_loaded = 0;
  }
}

// Type2Hub::OpenSelected (8, 3): the chosen row's screen (its message to the
// mode); the hub waits.
void OpenSelected(FrontEndScreen* machine, MessageDispatcher* mode) {
  constexpr uint32_t kRowMessages[8] = {8, 12, 18, 10, 23, 21, 14};
  constexpr uint32_t kNoRow = 51;
  const uint32_t row = uint32_t(int32_t(Menu()->row));
  Post(mode, row < 7 ? kRowMessages[row] : kNoRow);
  machine->machine.state = kWaiting;
}

// Type2Hub::Close (5, 4), (9, 4), (10, 4): the movie finished (when found),
// its textures put back and deleted; every screen told to leave.
void CloseHub(Guest& g, FrontEndScreen* machine, MessageDispatcher* mode) {
  machine->machine.state = kLeaving;
  UiMovie* movie = FindMovie(kHubMovie);
  if (AddressOf(movie) != 0) {
    FinishMovie(g, movie);
  }
  RestoreTextures(movie);
  DeleteMovie(g, kHubMovie);
  Post(mode, kLeaveMessage);
}

// Type2Hub::Destroy (7, 4) -> 6: the images and blocks freed (the title next
// when the quit row was picked).
void DestroyHub(Guest& g, FrontEndScreen* machine) {
  Data()->interrupted = 0;
  if (Data()->to_title != 0) {
    machine->machine.state = kLeftForTitle;
  }
  FreeImages(g, Data());
  FreePages(g, Global(kHubPages));
  FreePages(g, Global(kHubMenu));
  FreePages(g, Global(kHubData));
  Global(kHubPages) = 0;
  Global(kHubMenu) = 0;
  Global(kHubData) = 0;
}

// Type2Hub::Reenter (9, 6): back from another screen with the movie in, the
// fade in (transition 4 once the status is set up, else 0) to the menu; else
// the movie loaded first.
void ReenterHub(FrontEndScreen* machine) {
  if (machine->movie_loaded == 0) {
    machine->machine.state = kLoadMovie;
    return;
  }
  StartTransition(Pages(), Data()->status_set != 0 ? kFadeBackIn : kFadeInMenu, kShowCursor,
                  kMenuPage);
  machine->machine.state = kStart;
}

constexpr Transition kHubTransitions[] = {
    {0, 1, 0x8218BE98, 0},   // Create
    {1, 1, 0x8218C188, 2},   // OpenMovie
    {2, 1, 0x8218C240, 0},   // WaitForLoad (PostRace::Check's hook)
    {4, 1, 0x8218D2A0, 5},   // Start
    {5, 1, 0x8218E0A0, 0},   // UpdatePage
    {5, 0, 0x8218E400, 0},   // Update
    {5, 6, 0x8218D6E0, 0},   // Back
    {5, 26, 0x8218D6E0, 0},
    {5, 48, 0x8218B500, 0},  // OnMessage48
    {5, 38, 0x8218B4B8, 0},  // OnYes
    {5, 39, 0x8218B4D0, 0},  // OnNo
    {5, 41, 0x8218B4E8, 0},  // OnAnswer2
    {5, 42, 0x8218D3C0, 0},  // OnDialogDone
    {5, 44, 0x8218D660, 0},  // OnMessage44
    {5, 45, 0x8218D6E0, 0},  // Back
    {5, 5, 0x8218C350, 8},   // Unload
    {8, 3, 0x8218C3D0, 0},   // OpenSelected
    {9, 6, 0x8218B7D8, 0},   // Reenter
    {5, 4, 0x8218C4A8, 0},   // Close
    {9, 4, 0x8218C4A8, 0},
    {10, 4, 0x8218C4A8, 0},
    {7, 4, 0x8218BFC8, 6},   // Destroy
};
constexpr FunctorSlots kHubSlots[] = {
    {772, 804},  {164, 868},  {484, 1188}, {228, 932},  {740, 1444}, {292, 996},
    {548, 1252}, {356, 1060}, {676, 1380}, {420, 1124}, {612, 1316}, {132, 836},
    {196, 900},  {260, 964},  {324, 1028}, {388, 1092}, {452, 1156}, {516, 1220},
    {580, 1284}, {644, 1348}, {708, 1412}, {100, 1476}};
constexpr uint32_t kHubInitFrame = 1552;

}  // namespace

namespace game {

void InitType2Hub(Guest& g, FrontEndScreen* screen) {
  AddTransitionsOnFrame(g, screen, kHubTransitions, kHubSlots, kHubInitFrame);
}

// Type2Hub::SelectCarSettings: the cursor on the car settings row (the mode
// starts there, back from a test run), its row placed, the status counted set.
void Type2HubSelectCarSettings() {
  constexpr uint32_t kRowY = 0x82001E64;  // 80.0, read-only.
  UiMovie* movie = FindMovie(kHubMovie);
  MenuCursor* menu = Menu();
  const int32_t row = menu->row;
  menu->row = kCarSettingsRow;
  menu->previous_row = row;
  UiMovieFindNode(movie, 11, 0)->y = float(*At<guest::f32_be>(kRowY));
  Data()->status_set = 1;
}

bool Type2HubFirstImagesLoaded(uint32_t hub) {
  return ImagesLoaded(&At<HubData>(hub)->first_images);
}

bool Type2HubSecondImagesLoaded(uint32_t hub) {
  return ImagesLoaded(&At<HubData>(hub)->second_images);
}

// Type2Hub::Resume: after the mode's interrupt, the record's notice when one
// waits.
void Type2HubResume() {
  if (Data()->interrupted == 0) {
    return;
  }
  Data()->interrupted = 0;
  if (NextRecordNotice()) {
    ShowPage(Pages(), kRecordPage);
  }
}

}  // namespace game

#define SBX_TYPE2_HUB_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();             \
  Guest g(ctx, base);

// A machine's handler: r3 the machine, r4 the mode's dispatcher.
#define SBX_HUB_HANDLER(name, body)                                                      \
  extern "C" GUEST_FUNC(name) {                                                          \
    SBX_TYPE2_HUB_FALLBACK(name)                                                         \
    [[maybe_unused]] FrontEndScreen* machine = At<FrontEndScreen>(ctx.r3.u32);           \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32);  \
    body;                                                                                \
  }

// A transition: r3 the started word; answers done.
#define SBX_HUB_TRANSITION(name, function)                     \
  extern "C" GUEST_FUNC(name) {                                \
    SBX_TYPE2_HUB_FALLBACK(name)                               \
    ctx.r3.u64 = function(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;  \
  }

// The dialog's answers (38 yes, 39 no, 41 back) and the interrupt (48).
SBX_HUB_HANDLER(sub_8218B4B8, Data()->answer = 0)
SBX_HUB_HANDLER(sub_8218B4D0, Data()->answer = 1)
SBX_HUB_HANDLER(sub_8218B4E8, Data()->answer = 2)
SBX_HUB_HANDLER(sub_8218B500, Data()->interrupted = 1)
// Type2Hub::ImageLoaded: the archive's callback, r4 the file, r6 the image.
// The spec sheet's car: r3 the saved car.
SBX_HUB_HANDLER(sub_8218B518, FillSpecSheet(g, ctx.r3.u32))
SBX_HUB_HANDLER(sub_8218B708, ImageLoaded(g, ctx.r4.u32, At<EventImage>(ctx.r6.u32)))
SBX_HUB_HANDLER(sub_8218B7D8, ReenterHub(machine))
SBX_HUB_HANDLER(sub_8218B868, FillPlayerRecord(g))
// Type2Hub::PutCarOnStand: r3 the saved car.
SBX_HUB_HANDLER(sub_8218B980, PutCarOnStand(g, ctx.r3.u32))
extern "C" GUEST_FUNC(sub_8218B9F0) {
  SBX_TYPE2_HUB_FALLBACK(sub_8218B9F0)
  ctx.r3.u64 = NextNotice(g);
}
SBX_HUB_HANDLER(sub_8218BAE0, MarkNoticeImages(g))
extern "C" GUEST_FUNC(sub_8218BB98) {
  SBX_TYPE2_HUB_FALLBACK(sub_8218BB98)
  ctx.r3.u64 = NextRecordNotice() ? 1 : 0;
}
SBX_HUB_HANDLER(sub_8218BC38, Type2HubResume())
// Type2Hub::FreeImages: r3 the data.
SBX_HUB_HANDLER(sub_8218BCA8, FreeImages(g, At<HubData>(ctx.r3.u32)))
// Type2Hub::LoadNoticeImage: r3 the data, r4 the image.
SBX_HUB_HANDLER(sub_8218BD58, LoadNoticeImage(g, At<HubData>(ctx.r3.u32), int32_t(ctx.r4.u32)))
SBX_HUB_HANDLER(sub_8218BE98, CreateHub(g, machine))
SBX_HUB_HANDLER(sub_8218BFC8, DestroyHub(g, machine))
SBX_HUB_HANDLER(sub_8218C060, LoadNoticeImages(g))
// Type2Hub::ImagesLoadedA and B: r3 the data. Also called by
// hooks/post_race.cpp's PostRace::Check.
extern "C" GUEST_FUNC(sub_8218C0F8) {
  SBX_TYPE2_HUB_FALLBACK(sub_8218C0F8)
  ctx.r3.u64 = Type2HubFirstImagesLoaded(ctx.r3.u32) ? 1 : 0;
}
extern "C" GUEST_FUNC(sub_8218C140) {
  SBX_TYPE2_HUB_FALLBACK(sub_8218C140)
  ctx.r3.u64 = Type2HubSecondImagesLoaded(ctx.r3.u32) ? 1 : 0;
}
SBX_HUB_HANDLER(sub_8218C188, OpenHubMovie(g))
SBX_HUB_HANDLER(sub_8218C350, UnloadHub(g, machine))
SBX_HUB_HANDLER(sub_8218C3D0, OpenSelected(machine, dispatcher))
SBX_HUB_HANDLER(sub_8218C4A8, CloseHub(g, machine, dispatcher))
// The pages: r3 the mode, r4 the machine.
SBX_HUB_HANDLER(sub_8218C588, Choose(At<MessageDispatcher>(ctx.r3.u32), At<FrontEndScreen>(ctx.r4.u32)))
// Type2Hub::PostMessage5: r3 the mode.
SBX_HUB_HANDLER(sub_8218C5C4, Post(At<MessageDispatcher>(ctx.r3.u32), kLeaveScreenMessage))
SBX_HUB_HANDLER(sub_8218C630, SetUpStatus(g))
SBX_HUB_HANDLER(sub_8218C718, NoticePage(g))
SBX_HUB_HANDLER(sub_8218C8B0, ShowBusy(g))
SBX_HUB_HANDLER(sub_8218C930, HideBusy(g))
SBX_HUB_TRANSITION(sub_8218C998, FadeBackIn)
SBX_HUB_TRANSITION(sub_8218CA98, ShowCursor)
SBX_HUB_TRANSITION(sub_8218CBB8, MoveCursor)
SBX_HUB_TRANSITION(sub_8218CE08, NoticesDone)
SBX_HUB_TRANSITION(sub_8218CEC0, Back)
// Type2Hub::ShowNoticeImage: r3 the image.
SBX_HUB_HANDLER(sub_8218D000, ShowNoticeImage(int32_t(ctx.r3.u32)))
SBX_HUB_HANDLER(sub_8218D0E0, SetRecordText(g))
// Type2Hub::SetPrompts: r3 to r8 the three pairs.
SBX_HUB_HANDLER(sub_8218D138, SetPrompts(int32_t(ctx.r3.u32), int32_t(ctx.r4.u32),
                                         int32_t(ctx.r5.u32), int32_t(ctx.r6.u32),
                                         int32_t(ctx.r7.u32), int32_t(ctx.r8.u32)))
SBX_HUB_HANDLER(sub_8218D228, Type2HubSelectCarSettings())
SBX_HUB_HANDLER(sub_8218D2A0, StartHub(g))
SBX_HUB_HANDLER(sub_8218D3C0, OnDialogDone(g, dispatcher))
// Type2Hub::OnMessage44: the fade out to the title, the menu's prompts.
SBX_HUB_HANDLER(sub_8218D660, LeaveForTitle(g); SetMenuPrompts())
SBX_HUB_HANDLER(sub_8218D6E0, BackToMenu())
SBX_HUB_HANDLER(sub_8218D728, FillMenu(g))
SBX_HUB_HANDLER(sub_8218D8D0, MenuPage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_HUB_HANDLER(sub_8218DCC0, RecordPage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_HUB_HANDLER(sub_8218DD70, SavePromptPage())
SBX_HUB_TRANSITION(sub_8218DDC8, FadeInMenu)
SBX_HUB_TRANSITION(sub_8218DED0, MenuAfterNotices)
SBX_HUB_HANDLER(sub_8218DFD8, ShowNotice(g))
// Type2Hub::UpdatePage: r3 the machine, r4 the mode.
SBX_HUB_HANDLER(sub_8218E0A0, UpdatePage(g, machine, dispatcher))
SBX_HUB_TRANSITION(sub_8218E150, FadeInNotice)
SBX_HUB_TRANSITION(sub_8218E298, NextUnlockFadeIn)
SBX_HUB_TRANSITION(sub_8218E368, NextPageIn)
SBX_HUB_HANDLER(sub_8218E400, UpdateHub(g))
SBX_HUB_HANDLER(sub_8218E720, InitType2Hub(g, machine))
SBX_HUB_TRANSITION(sub_82220B28, game::Type2HubFadeOut)
// Type2Hub::FreeImage: r3 the image (also today's event's).
SBX_HUB_HANDLER(sub_82259330, game::Type2HubFreeImage(g, At<EventImage>(ctx.r3.u32)))
SBX_HUB_TRANSITION(sub_8225A218, NextUnlockFadeOut)
SBX_HUB_TRANSITION(sub_8225A2E8, NextPageOut)
