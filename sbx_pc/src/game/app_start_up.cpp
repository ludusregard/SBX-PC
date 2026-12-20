// Native app start-up and shut-down: App::App,
// App::StartUp, the shut-down, and the scene target.
//
// Billboards::Init is here too (its compile arguments on its frame as the
// original's). Still recompiled: CreateVertexDeclaration and the XHV voice
// engine (Xbox library code). CameraPasses::ShutDown (sub_8209FCC0), as compiled, releases pass 0's
// surfaces forever and never returns; the app never shuts down in play.

#include <cstring>

#include "game/app_start_up.h"

#include "base/settings.h"
#include "game/archive.h"
#include "game/car_sounds.h"
#include "game/memory.h"
#include "game/movie_player.h"
#include "game/app.h"
#include "game/car_spec.h"
#include "game/command_list.h"
#include "game/input.h"
#include "game/mode_tick.h"
#include "game/model.h"
#include "game/network.h"
#include "game/platform_objects.h"
#include "game/race_camera.h"
#include "game/render_services.h"
#include "game/save_data.h"
#include "game/save_interface.h"
#include "game/files.h"
#include "game/shader_compile.h"
#include "game/sound_cues.h"
#include "game/system_library.h"
#include "game/video_output.h"
#include "game/xapi.h"
#include "hooks/patch_loader.h"
#include "renderer/device_calls.h"
#include "renderer/device_present.h"
#include "renderer/device_resolves.h"
#include "renderer/device_resources.h"
#include "renderer/replay_hooks.h"
#include "renderer/resource_hooks.h"

namespace {

// Surface::EdramTiles (sub_8209AE88): the GPU tile memory a render target of
// the size takes, in 5,120-byte tiles: width padded to 80 pixels, height to
// 16 rows (each doubled by multisampling: height at 2x, width too at 4x), 4
// bytes a pixel or 8 for formats 21, 32 and 37.
uint32_t EdramTiles(uint32_t width, uint32_t height, uint32_t format, int32_t multisample) {
  constexpr uint32_t kTileBytes = 5120;
  const uint32_t kind = format & 63;
  if (multisample >= 1) {
    height <<= 1;
  }
  if (multisample == 2) {
    width <<= 1;
  }
  const uint32_t padded_width = (width + 79) / 80 * 80;
  const uint32_t padded_height = (height + 15) & ~15u;
  const uint32_t pixel_bytes = kind == 21 || kind == 32 || kind == 37 ? 8 : 4;
  return padded_height * padded_width * pixel_bytes / kTileBytes;
}
using game::SceneTarget;
using game::SurfaceParameters;

using game::app::App;
using game::app::Delegate;
using game::app::MemberDelegate;
using game::app::RunLoop;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kAppInterface84 = 0x8265CD64;
constexpr uint32_t kReadErrorApp = 0x825F032C;
constexpr uint32_t kWords8110 = 0x8280F118;  // Two words.

constexpr uint32_t kAppCameraEntryVtable = 0x82002538;

struct AppCameraEntry {
  u32_be vtable;
  u32_be unknown_4[3];
};

// An app object's two words read at start-up.
struct AppObject {
  uint8_t unknown_0[108];
  u32_be unknown_108;
  u32_be unknown_112;
};

uint32_t OperatorNew(Guest& g, uint32_t bytes) { return game::memory::OperatorNew(g, bytes); }

void SetAppInterface84(uint32_t app) { *At<u32_be>(kAppInterface84) = app; }
void SetReadErrorApp(uint32_t app) { *At<u32_be>(kReadErrorApp) = app; }
void SetRenderApp(uint32_t app) { *At<u32_be>(game::kRenderManager) = app; }
void ClearWords8110() {
  At<u32_be>(kWords8110)[0] = 0;
  At<u32_be>(kWords8110)[1] = 0;
}

// The scene target

// The display's predicated tiling.
struct Tile {
  u32_be left, top, right, bottom;
};
struct Tiling {
  u32_be width;
  u32_be height;
  u32_be multisample;  // 0 none, 1 2x, 2 4x.
  u32_be tile_count;
  Tile tiles[1];  // tile_count of them.
};
constexpr uint32_t kTiling = 0x825F0334;  // [it] the tiling block

struct Size {
  u32_be width;
  u32_be height;
};

// Tiling::LargestTile
void LargestTile(Tiling* tiling, Size* largest) {
  largest->width = 0;
  largest->height = 0;
  for (uint32_t i = 0; i < tiling->tile_count; i++) {
    const Tile* tile = guest::Element<Tile>(AddressOf(tiling->tiles), i);
    const uint32_t width = tile->right - tile->left;
    const uint32_t height = tile->bottom - tile->top;
    if (width > largest->width) {
      largest->width = width;
    }
    if (height > largest->height) {
      largest->height = height;
    }
  }
}

constexpr uint32_t kDepthFormat = 0x1A2201BF;
constexpr uint32_t kColorFormat = 0x1A220197;
constexpr uint32_t kTextureFormat = 0x182801B6;

// The device, through the video output.
uint32_t Device(Guest& g) {
  const uint32_t video = g.CallVirtual(At<void>(*At<u32_be>(game::kDisplay)), game::DisplaySlots::kVideoOutput);
  return g.CallVirtual(At<void>(video), game::VideoOutputSlots::kSettings);
}


void ConstructSceneTarget(Guest& g, SceneTarget* target) {
  guest::StackFrame frame(g.ctx, 192);
  u32_be* lock = At<u32_be>(frame.Local(80));
  Size* largest = At<Size>(frame.Local(88));
  SurfaceParameters* tiled = At<SurfaceParameters>(frame.Local(96));
  SurfaceParameters* plain = At<SurfaceParameters>(frame.Local(112));

  target->width = 1024;
  target->mode = 0;
  target->height = 576;
  *lock = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(Device(g)));  // Device::Lock

  *plain = {0, 0, 0};
  *tiled = {0, 0, 0};
  target->depth =
      renderer::device::CreateSurface(g, uint32_t(target->width), uint32_t(target->height),
                                      kDepthFormat, 1u, AddressOf(plain));  // Device::CreateSurface
  tiled->edram_tile = EdramTiles(target->width, target->height, kTextureFormat, 1);
  tiled->unknown_4 = 0;
  target->color = renderer::device::CreateSurface(
      g, uint32_t(target->width), uint32_t(target->height), kColorFormat, 1u, AddressOf(tiled));
  target->texture =
      renderer::device::CreateTextureOfType(g, 1280u, 720u, 1u, 1u, 0u, kTextureFormat, 0u,
                                            3u);  // Device::CreateTexture

  // The tile surfaces, sized for the largest tile.
  Tiling* tiling = At<Tiling>(*At<u32_be>(kTiling));
  const uint32_t multisample = tiling->multisample;
  *plain = {0, 0, 0};
  *tiled = {0, 0, 0};
  LargestTile(tiling, largest);
  uint32_t width = 0;
  uint32_t height = 0;
  if (multisample == 0) {
    height = (largest->height + 15) & ~15u;
    width = (largest->width + 79) / 80 * 80;
  } else if (multisample == 1) {
    height = (largest->height + 7) & ~7u;
    width = (largest->width + 79) / 80 * 80;
  } else if (multisample == 2) {
    width = (largest->width + 39) / 40 * 40;
    height = (largest->height + 7) & ~7u;
  }
  height = (height + 31) & ~31u;
  width = (width + 31) & ~31u;
  target->tile_depth = renderer::device::CreateSurface(g, width, height, kDepthFormat, multisample,
                                                       AddressOf(plain));
  tiled->edram_tile = EdramTiles(width, height, kDepthFormat, int32_t(multisample));
  tiled->unknown_4 = 0;
  target->tile_color = renderer::device::CreateSurface(g, width, height, kColorFormat, multisample,
                                                       AddressOf(tiled));
  const uint32_t device = Device(g);
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(device), lock);  // Device::Unlock
}

// SceneTarget::Create: interface is the app's +16 interface.
void CreateSceneTarget(Guest& g, uint32_t interface) {
  *At<u32_be>(game::kDisplay) = interface;
  SceneTarget* target = At<SceneTarget>(OperatorNew(g, sizeof(SceneTarget)));
  if (target != nullptr) {
    ConstructSceneTarget(g, target);
  }
  *At<u32_be>(game::kSceneTarget) = AddressOf(target);
}

// SceneTarget::~SceneTarget (sub_8209B3E0)
void DestroySceneTarget(Guest& g, SceneTarget* target) {
  guest::StackFrame frame(g.ctx, 128);
  u32_be* lock = At<u32_be>(frame.Local(80));
  *lock = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(Device(g)));  // Device::Lock
  for (u32_be* surface : {&target->depth, &target->color, &target->tile_depth,
                          &target->tile_color, &target->texture}) {
    renderer::device::Release(g,
                              At<renderer::device::ResourceHeader>(uint32_t(*surface)));  // Release
    *surface = 0;
  }
  const uint32_t device = Device(g);
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(device), lock);  // Device::Unlock
}

// SceneTarget::Destroy (sub_8209BDD8): clears the video output before the
// destructor asks it for the device, so the game reads through guest
// address 0 here. The app never shuts down in play.
void ShutDownSceneTarget(Guest& g) {
  *At<u32_be>(game::kDisplay) = 0;
  SceneTarget* target = At<SceneTarget>(*At<u32_be>(game::kSceneTarget));
  if (target != nullptr) {
    DestroySceneTarget(g, target);
    game::memory::OperatorDelete(g, AddressOf(target));  // operator delete
  }
  *At<u32_be>(game::kSceneTarget) = 0;
}

// The app

// +0 and its interfaces at +4 to +20.
constexpr uint32_t kAppVtables[6] = {0x82000E98, 0x82000E8C, 0x82000E78,
                                     0x82000E68, 0x82000E30, 0x82000E00};
constexpr uint32_t kAppUpdate = 0x820943D8;        // App::Update
constexpr uint32_t kAppOnRunLoopEvent = 0x82093C58;
constexpr uint32_t kAppTickKey = 8;
constexpr uint32_t kAppListenerKey = 9;
constexpr uint32_t kSoundBanks = 0x82000EA4;  // sub_82119D08's.

struct AppSetUp {
  u32_be run_loop;
  u32_be framework_input;
};

// The services' shut-downs

constexpr uint32_t kGraphicsObjectA = 0x82694D84;
constexpr uint32_t kGraphicsObjectB = 0x82694D80;

// sub_8209C278
void ReleaseGraphicsObjects(Guest& g) {
  for (uint32_t global : {kGraphicsObjectA, kGraphicsObjectB}) {
    const uint32_t object = *At<u32_be>(global);
    if (object != 0) {
      renderer::device::Release(g, At<renderer::device::ResourceHeader>(object));  // Release
    }
  }
}

// ActionMapper::Unbind: takes the mapper's listener off the input manager. The
// manager's slot takes the player's index by address: a word of the original's
// frame, by player.
void UnbindActionMapper(Guest& g, game::ActionMapper* mapper) {
  constexpr uint32_t kManagerRemoveListenerSlot = 4;
  static constexpr uint32_t kPlayerWord[4] = {92, 88, 84, 80};
  guest::StackFrame frame(g.ctx, 128);
  if (mapper->bound == 0) {
    return;
  }
  const uint32_t player = mapper->player;
  if (player <= 3) {
    const uint32_t word = frame.Local(kPlayerWord[player]);
    *At<u32_be>(word) = player;
    g.CallVirtual(At<void>(mapper->input), kManagerRemoveListenerSlot, word, &mapper->listener);
  }
  mapper->bound = 0;
}

// ClientList::UnbindAll (sub_8210B0C8): returns 1.
uint32_t UnbindActionMappers(Guest& g, uint32_t clients) {
  constexpr uint32_t kMapperType = 2;
  for (uint32_t i = 0; i < (game::ClientListCount(At<game::ClientList>(clients), kMapperType, 0 != 0)); i++) {  // ClientList::Count
    UnbindActionMapper(g, At<game::ActionMapper>(AddressOf(game::ClientListFind(kMapperType, i))));
  }
  return 1;
}

// ActionMappers::ShutDown (sub_8209F270)
void ShutDownActionMappers(Guest& g) {
  constexpr uint32_t kDeleteSlot = 0;  // The deleting destructor.
  *At<u32_be>(game::kInputOwner) = 0;
  UnbindActionMappers(g, *At<u32_be>(game::kInputClients));
  for (int i = 0; i < game::kMappers; i++) {
    const game::ActionMapperEntry* entry =
        guest::Element<game::ActionMapperEntry>(game::kActionMappers, uint32_t(i));
    if (entry->mapper.address != 0) {
      g.CallVirtual(entry->mapper.get(), kDeleteSlot, 1u);
    }
  }
  const uint32_t clients = *At<u32_be>(game::kInputClients);
  if (clients != 0) {
    g.CallVirtual(At<void>(clients), kDeleteSlot, 1u);
  }
}

constexpr uint32_t kNetworkHandles = 0x826B6580;  // Two.
constexpr uint32_t kNetworkHandle = 0x826B740C;   // 0 or -1 for none.
constexpr uint32_t kNetworkWord = 0x826B745C;     // Cleared with it.

// Network shut-down (sub_8214C8A8). CloseNetworkHandles is sub_821471C8,
// CloseNetworkHandle sub_8214D8B0.
void CloseNetworkHandles(Guest& g) {
  for (int i = 0; i < 2; i++) {
    game::files::CloseAnyHandle(g, uint32_t(At<u32_be>(kNetworkHandles)[i]));  // CloseHandle
  }
}

void CloseNetworkHandle(Guest& g) {
  const uint32_t handle = *At<u32_be>(kNetworkHandle);
  if (handle != 0 && handle != 0xFFFFFFFFu) {
    game::files::CloseAnyHandle(g, handle);  // CloseHandle
  }
  *At<u32_be>(kNetworkHandle) = 0;
  *At<u32_be>(kNetworkWord) = 0;
}

void ShutDownNetwork(Guest& g) {
  CloseNetworkHandles(g);
  CloseNetworkHandle(g);
}

// App::StartUp: interface is App::Services.
// The billboards' shaders and their globals.
constexpr uint32_t kBillboardsBuilt = 0x82694D78;  // Flipped by each Init.
constexpr uint32_t kBillboardsWord = 0x82694D7C;
constexpr uint32_t kBillboardVertexShader = 0x82694D80;
constexpr uint32_t kBillboardPixelShader = 0x82694D84;
constexpr uint32_t kBillboardDeclaration = 0x82694D88;
constexpr uint32_t kBillboardFloat = 0x8265CD70;
constexpr uint32_t kBillboardVertexSource = 0x825F0A3C;  // Holds the source text (writable).
constexpr uint32_t kBillboardPixelSource = 0x825F0A48;
constexpr uint32_t kBillboardElements = 0x825F0A4C;  // The vertex declaration's elements.
constexpr uint32_t kShaderEntry = 0x82001BC4;        // "main"
constexpr uint32_t kVertexProfile = 0x82001BCC;      // "vs_3_0"
constexpr uint32_t kPixelProfile = 0x82001BBC;       // "ps_3_0"

// Billboards::Init (sub_8209BFA8): the billboards' vertex and pixel shaders
// compiled from their sources and created on the device (locked around
// each creation), then their vertex declaration.
void BillboardsInit(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);
  u32_be* built = At<u32_be>(kBillboardsBuilt);
  *At<u32_be>(kBillboardsWord) = 0;
  *built = *built == 0 ? 1u : 0u;
  // One shader: compiled (the shader buffer at `buffer_at`, the errors at
  // `errors_at`, D3DXCompileShader's last two arguments the frame's +84 and
  // +92), then created by `create` into `out`.
  auto build = [&](uint32_t source_holder, uint32_t profile, uint32_t buffer_at, uint32_t errors_at,
                   uint32_t lock_at, Guest::Function* create, uint32_t out) {
    const uint32_t source = *At<u32_be>(source_holder);
    const uint32_t length = uint32_t(std::strlen(At<char>(source)));
    *At<u32_be>(frame.Local(92)) = 0;
    *At<u32_be>(frame.Local(84)) = frame.Local(errors_at);
    const int32_t result = int32_t(game::D3DXCompileShader(
        g, source, length, profile, At<u32_be>(frame.Local(buffer_at)),
        At<u32_be>(frame.Local(errors_at)), nullptr));
    const uint32_t errors = *At<u32_be>(frame.Local(errors_at));
    if (result < 0 && errors != 0) {
      g.CallVirtual(At<void>(errors), game::GpuBufferSlots::kRelease);
    }
    u32_be* lock = At<u32_be>(frame.Local(lock_at));
    *lock = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(Device(g)));  // Device::Lock
    void* buffer = At<void>(*At<u32_be>(frame.Local(buffer_at)));
    const uint32_t code = g.CallVirtual(buffer, game::GpuBufferSlots::kPointer);
    *At<u32_be>(out) = g.Call(create, code);
    game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(Device(g)), lock);  // Device::Unlock
    g.CallVirtual(At<void>(*At<u32_be>(frame.Local(buffer_at))), game::GpuBufferSlots::kRelease);
  };
  build(kBillboardVertexSource, kVertexProfile, 96, 104, 108, sub_822A7388,
        kBillboardVertexShader);  // Device::CreateVertexShader
  build(kBillboardPixelSource, kPixelProfile, 100, 112, 116, sub_822A7250,
        kBillboardPixelShader);  // Device::CreatePixelShader
  u32_be* lock = At<u32_be>(frame.Local(116));
  *lock = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(Device(g)));  // Device::Lock
  *At<u32_be>(kBillboardDeclaration) = renderer::device::CreateVertexDeclaration(
      g, kBillboardElements);             // Device::CreateVertexDeclaration
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(Device(g)), lock);  // Device::Unlock
  *At<guest::f32_be>(kBillboardFloat) = 0.0f;
}

void StartUp(Guest& g, uint32_t interface) {
  using game::app::AppServicesSlot;
  constexpr uint32_t kArchiveBytes = 0xC80000;
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t memory_status = frame.Local(80);  // GlobalMemoryStatus's, never read
  void* app = At<void>(interface);
  game::xapi::MemoryStatusOf(g, At<game::MemoryStatus>(memory_status));  // GlobalMemoryStatus
  SetReadErrorApp(interface);
  SetAppInterface84(interface);
  SetRenderApp(interface);
  CreateSceneTarget(g, interface);
  patch_loader::InitArchive(g, g.CallVirtual(app, AppServicesSlot::kWorkerPool),
         kArchiveBytes);  // Archive::Init
  game::ActionMappersInit(g, interface, 1);
  game::CameraPassesInit(g);
  game::TheScreenFades() = game::ScreenFades{};  // ScreenFades::Init
  game::MoviesSet(g, interface);      // Movies::Set
  BillboardsInit(g);
  game::AudioSystemInit(g, g.CallVirtual(app, AppServicesSlot::kSoundManager));  // SoundGlobals::Init
  game::SaveInterfaceInit(g, interface);
  game::network::SetUp(g, interface);  // The network manager's set-up
  game::TextInit(g);
  ClearWords8110();
  game::PlayersResetControllers();
  game::ArchiveWaitIdle(g);
  game::xapi::MemoryStatusOf(g, At<game::MemoryStatus>(memory_status));
}

// CameraPass::Release: the pass's surfaces.
void ReleaseCameraPass(Guest& g, game::CameraPass* pass) {
  game::CameraPassReleaseSurfaces(g, pass);  // CameraPass::ReleaseSurfaces
}

// CameraPasses::ShutDown: as compiled, it releases pass 0's surfaces over and over and
// never returns.
[[noreturn]] void ShutDownCameraPasses(Guest& g) {
  for (;;) {
    ReleaseCameraPass(g, At<game::CameraPass>(game::kCameraPasses));
  }
}

// App::ShutDownServices
void ShutDownServices(Guest& g) {
  ShutDownNetwork(g);
  game::SaveInterfaceClear();
  game::AudioSystemShutdown(g);
  ReleaseGraphicsObjects(g);
  game::MoviesClear();
  ShutDownCameraPasses(g);
  ShutDownActionMappers(g);
  game::ArchiveShutdown(g);
  ShutDownSceneTarget(g);
  SetRenderApp(0);
  SetAppInterface84(0);
  SetReadErrorApp(0);
}

// App::ShutDown
void ShutDownApp(Guest& g) {
  game::UnloadBootData(g);  // BootData::Unload
  ShutDownServices(g);
}

// The app's owned objects: each released through a virtual call (r4 1: free it), then
// its slot cleared.
constexpr uint32_t kCameraReleaseSlot = 48;
constexpr uint32_t kMovieReleaseSlot = 11;

// App::ReleaseCamera
void ReleaseCamera(Guest& g, u32_be* camera) {
  if (*camera != 0) {
    g.CallVirtual(At<void>(*camera), kCameraReleaseSlot, 1u);
    *camera = 0;
  }
}

// App::ReleaseMovie
void ReleaseMovie(Guest& g, u32_be* movie) {
  if (*movie != 0) {
    g.CallVirtual(At<void>(*movie), kMovieReleaseSlot, 1u);
    *movie = 0;
  }
}

template <typename T>
void FreeVector(Guest& g, game::app::Vector<T>* vector) {
  if (vector->first != nullptr) {
    game::memory::OperatorDelete(g, vector->first);  // operator delete
  }
  vector->first = nullptr;
  vector->last = nullptr;
  vector->end = nullptr;
}

// The base classes' vtables (+0, then the interfaces +4 to +20) the destructor leaves.
constexpr uint32_t kAppBaseVtables[6] = {0x82000AC0, 0x82000AC0, 0x82000A68,
                                         0x82000A7C, 0x82000DC0, 0x82000D90};

// App::~App: shuts the app down, then releases what it owns.
void DestroyApp(Guest& g, App* app) {
  app->vtable = kAppVtables[0];
  for (int i = 0; i < 5; i++) {
    app->interfaces[i] = kAppVtables[i + 1];
  }
  ShutDownApp(g);
  game::app::DeleteAndClearSlot(g, &app->sound_manager);  // Deletes it (slot 0) and clears the slot.
  ReleaseCamera(g, &app->camera);
  ReleaseMovie(g, &app->movie);
  game::app::DeleteAndClearSlot(g, &app->states.address);
  FreeVector(g, &app->requests);
  FreeVector(g, &app->messages);
  game::app::HandlerMapDestroy(g, &app->listeners);
  game::app::HandlerMapDestroy(g, &app->always_handlers);
  game::app::HandlerMapDestroy(g, &app->toggled_handlers);
  game::app::HandlerMapDestroy(g, &app->handlers);
  app->vtable = kAppBaseVtables[0];
  for (int i = 0; i < 5; i++) {
    app->interfaces[i] = kAppBaseVtables[i + 1];
  }
}

}  // namespace

// App::App (sub_82094BB8). The delegates live on the stack; the run loop
// copies them, then each gets its base vtable back as its destructor would.
void game::app::ConstructApp(Guest& g, App* app, uint32_t set_up_address) {
  constexpr uint32_t kCameraBytes = 368;
  constexpr uint32_t kMovieBytes = 312;
  const AppSetUp* set_up = At<AppSetUp>(set_up_address);
  app->vtable = kAppVtables[0];
  for (int i = 0; i < 5; i++) {
    app->interfaces[i] = kAppVtables[i + 1];
  }
  ConstructHandlerMap(g, &app->handlers);
  ConstructHandlerMap(g, &app->toggled_handlers);
  ConstructHandlerMap(g, &app->always_handlers);
  ConstructHandlerMap(g, &app->listeners);

  guest::StackFrame frame(g.ctx, 240);
  u32_be* key = At<u32_be>(frame.Local(80));
  u32_be* states_set_up = At<u32_be>(frame.Local(88));
  u32_be* camera_set_up = At<u32_be>(frame.Local(96));
  u32_be* movie_set_up = At<u32_be>(frame.Local(104));
  MemberDelegate* on_update = At<MemberDelegate>(frame.Local(112));
  MemberDelegate* on_event = At<MemberDelegate>(frame.Local(128));

  *on_update = {MemberDelegate::kVtable, AddressOf(app), kAppUpdate, 0};
  app->messages.first = nullptr;
  app->messages.last = nullptr;
  app->messages.end = nullptr;
  app->requests.first = nullptr;
  app->requests.last = nullptr;
  app->requests.end = nullptr;
  *key = kAppTickKey;
  app->toggled = 0;
  app->unknown_114[0] = 0;
  app->step = 0;
  app->framework_input = set_up->framework_input;
  g.CallVirtual(At<void>(set_up->run_loop), RunLoop::kAddTickHandlerSlot, key, on_update);

  *on_event = {MemberDelegate::kVtable, AddressOf(app), kAppOnRunLoopEvent, 0};
  on_update->vtable = MemberDelegate::kBaseVtable;
  *key = kAppListenerKey;
  g.CallVirtual(At<void>(set_up->run_loop), RunLoop::kAddListenerSlot, key, on_event);

  *states_set_up = AddressOf(app);
  on_event->vtable = MemberDelegate::kBaseVtable;
  app->states.address = CreateAppStates(g, AddressOf(states_set_up));

  camera_set_up[0] = app->Interface();
  camera_set_up[1] = AddressOf(&app->interfaces[0]);
  const uint32_t camera = OperatorNew(g, kCameraBytes);
  if (camera != 0) {
    game::ConstructAppCamera(g, At<game::AppCamera>(camera),
                             reinterpret_cast<const game::AppCameraSetUp*>(camera_set_up));
  }
  app->camera = camera;

  movie_set_up[0] = app->Interface();
  movie_set_up[1] = AddressOf(&app->interfaces[1]);
  const uint32_t movie = OperatorNew(g, kMovieBytes);
  app->movie = movie != 0 ? game::MovieConstruct(g, movie, movie_set_up) : 0;

  *key = 3;
  app->sound_manager =
      AddressOf(game::AudioManagerCreate(g, AddressOf(&app->interfaces[2]), kSoundBanks, key));
  StartUp(g, app->Services());
}

#define SBX_START_UP_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

// App::App
extern "C" GUEST_FUNC(sub_82094BB8) {
  SBX_START_UP_FALLBACK(sub_82094BB8)
  App* app = At<App>(ctx.r3.u32);
  game::app::ConstructApp(g, app, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(app);
}

// App::StartUp
extern "C" GUEST_FUNC(sub_821066D0) {
  SBX_START_UP_FALLBACK(sub_821066D0)
  StartUp(g, ctx.r3.u32);
}

// App::ShutDownServices, and App::ShutDown.
extern "C" GUEST_FUNC(sub_82106800) {
  SBX_START_UP_FALLBACK(sub_82106800)
  ShutDownServices(g);
}

extern "C" GUEST_FUNC(sub_821068A0) {
  SBX_START_UP_FALLBACK(sub_821068A0)
  ShutDownApp(g);
}

// App::~App and its deleting destructor (r4 bit 0: free it). Return r3.
extern "C" GUEST_FUNC(sub_82094808) {
  SBX_START_UP_FALLBACK(sub_82094808)
  DestroyApp(g, At<App>(ctx.r3.u32));
}

namespace {
uint32_t DeleteApp(Guest& g, uint32_t app, uint32_t flags) {
  DestroyApp(g, At<App>(app));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, app);  // operator delete
  }
  return app;
}
}  // namespace

extern "C" GUEST_FUNC(sub_82094E08) {
  SBX_START_UP_FALLBACK(sub_82094E08)
  ctx.r3.u64 = DeleteApp(g, ctx.r3.u32, ctx.r4.u32);
}

// The deleting destructor's thunks from the interfaces at +4, +12, +16 and
// +20.
extern "C" GUEST_FUNC(sub_82094AE8) {
  SBX_START_UP_FALLBACK(sub_82094AE8)
  ctx.r3.u64 = DeleteApp(g, ctx.r3.u32 - 4, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82094AA0) {
  SBX_START_UP_FALLBACK(sub_82094AA0)
  ctx.r3.u64 = DeleteApp(g, ctx.r3.u32 - 12, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82094AA8) {
  SBX_START_UP_FALLBACK(sub_82094AA8)
  ctx.r3.u64 = DeleteApp(g, ctx.r3.u32 - 16, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82094AB0) {
  SBX_START_UP_FALLBACK(sub_82094AB0)
  ctx.r3.u64 = DeleteApp(g, ctx.r3.u32 - 20, ctx.r4.u32);
}

// App::ReleaseCamera, App::ReleaseMovie: r3 the slot.
extern "C" GUEST_FUNC(sub_82093950) {
  SBX_START_UP_FALLBACK(sub_82093950)
  ReleaseCamera(g, At<u32_be>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820939A0) {
  SBX_START_UP_FALLBACK(sub_820939A0)
  ReleaseMovie(g, At<u32_be>(ctx.r3.u32));
}

// ActionMapper::Unbind
extern "C" GUEST_FUNC(sub_8210B4B0) {
  SBX_START_UP_FALLBACK(sub_8210B4B0)
  UnbindActionMapper(g, At<game::ActionMapper>(ctx.r3.u32));
}

// CameraPasses::ShutDown (never returns), CameraPass::Release: r3 the pass.
extern "C" GUEST_FUNC(sub_8209FCC0) {
  SBX_START_UP_FALLBACK(sub_8209FCC0)
  ShutDownCameraPasses(g);
}

extern "C" GUEST_FUNC(sub_820A3158) {
  SBX_START_UP_FALLBACK(sub_820A3158)
  ReleaseCameraPass(g, At<game::CameraPass>(ctx.r3.u32));
}

// Tiling::LargestTile
extern "C" GUEST_FUNC(sub_8209AEF8) {
  SBX_START_UP_FALLBACK(sub_8209AEF8)
  LargestTile(At<Tiling>(ctx.r3.u32), At<Size>(ctx.r4.u32));
}

// SceneTarget::SceneTarget
extern "C" GUEST_FUNC(sub_8209B190) {
  SBX_START_UP_FALLBACK(sub_8209B190)
  SceneTarget* target = At<SceneTarget>(ctx.r3.u32);
  ConstructSceneTarget(g, target);
  ctx.r3.u64 = AddressOf(target);
}

// SceneTarget::Create
extern "C" GUEST_FUNC(sub_8209B498) {
  SBX_START_UP_FALLBACK(sub_8209B498)
  CreateSceneTarget(g, ctx.r3.u32);
  ctx.r3.u64 = *At<u32_be>(game::kSceneTarget);  // The target, as the original leaves r3.
}

// The app's interface getters: tail calls to a slot of a framework interface
// held in the app's interface (other registers passed on).
namespace {
void TailCallSlot(Guest& g, uint32_t interface, uint32_t offset, uint32_t slot) {
  g.CallVirtual(At<void>(*At<u32_be>(interface + offset)), slot);
}
}  // namespace

extern "C" GUEST_FUNC(sub_82094938) {  // App::FrameDriver
  SBX_START_UP_FALLBACK(sub_82094938)
  TailCallSlot(g, ctx.r3.u32, 20, 2);
}

extern "C" GUEST_FUNC(sub_82094950) {  // App::SceneFromInterface8
  SBX_START_UP_FALLBACK(sub_82094950)
  TailCallSlot(g, ctx.r3.u32, 16, 3);
}

extern "C" GUEST_FUNC(sub_82094968) {
  SBX_START_UP_FALLBACK(sub_82094968)
  TailCallSlot(g, ctx.r3.u32, 20, 1);
}

extern "C" GUEST_FUNC(sub_82094980) {
  SBX_START_UP_FALLBACK(sub_82094980)
  TailCallSlot(g, ctx.r3.u32, 16, 4);
}

// The +8 interface's slot 2: the framework input's slot 5; slot 1 of the
// +12 and +16 interfaces' (their thunks) the framework input's slot 4.
extern "C" GUEST_FUNC(sub_82094998) {
  SBX_START_UP_FALLBACK(sub_82094998)
  TailCallSlot(g, ctx.r3.u32, 16, 5);
}

extern "C" GUEST_FUNC(sub_82094AD0) {
  SBX_START_UP_FALLBACK(sub_82094AD0)
  TailCallSlot(g, ctx.r3.u32 - 4, 16, 5);
}

extern "C" GUEST_FUNC(sub_82094AE0) {
  SBX_START_UP_FALLBACK(sub_82094AE0)
  TailCallSlot(g, ctx.r3.u32 - 8, 16, 5);
}

extern "C" GUEST_FUNC(sub_82094AF0) {
  SBX_START_UP_FALLBACK(sub_82094AF0)
  TailCallSlot(g, ctx.r3.u32 - 4, 16, 4);
}

extern "C" GUEST_FUNC(sub_82094A98) {
  SBX_START_UP_FALLBACK(sub_82094A98)
  TailCallSlot(g, ctx.r3.u32 - 8, 16, 4);
}

// App::Interface (slot 1, and its thunk from +12): the app's interface, 0 for
// no app.
namespace {
uint32_t AppInterface(uint32_t app) { return app != 0 ? app + App::kInterfaceOffset : 0; }
}  // namespace

extern "C" GUEST_FUNC(sub_82094A10) {
  SBX_START_UP_FALLBACK(sub_82094A10)
  ctx.r3.u64 = AppInterface(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82094AC0) {
  SBX_START_UP_FALLBACK(sub_82094AC0)
  ctx.r3.u64 = AppInterface(ctx.r3.u32 - 12);
}

// The services interface's slot 10: the app's camera.
extern "C" GUEST_FUNC(sub_82094A28) {
  SBX_START_UP_FALLBACK(sub_82094A28)
  ctx.r3.u64 = App::FromServices(ctx.r3.u32)->camera;
}

// The services interface's slot 1 (and another class's): 9.
extern "C" GUEST_FUNC(sub_82094A40) {
  SBX_START_UP_FALLBACK(sub_82094A40)
  ctx.r3.u64 = 9;
}

// The services interface's slot 13: the input manager (the +4 interface's
// slot 2) given r4 through its slot 1.
extern "C" GUEST_FUNC(sub_82094A48) {
  SBX_START_UP_FALLBACK(sub_82094A48)
  constexpr uint32_t kInputManagerSlot = 2;
  constexpr uint32_t kInputSlot = 1;
  const uint32_t value = ctx.r4.u32;
  const uint32_t input = g.CallVirtual(At<void>(ctx.r3.u32 - 12), kInputManagerSlot);
  g.CallVirtual(At<void>(input), kInputSlot, value);
}

// Thunks: `this` adjusted back to the getter's interface.
extern "C" GUEST_FUNC(sub_82094AB8) {  // App::FrameDriverFromInterface16
  SBX_START_UP_FALLBACK(sub_82094AB8)
  TailCallSlot(g, ctx.r3.u32 - 12, 20, 1);
}

extern "C" GUEST_FUNC(sub_82094AC8) {
  SBX_START_UP_FALLBACK(sub_82094AC8)
  TailCallSlot(g, ctx.r3.u32 - 8, 16, 3);
}

extern "C" GUEST_FUNC(sub_82094AD8) {  // App::FrameDriverFromInterface8
  SBX_START_UP_FALLBACK(sub_82094AD8)
  TailCallSlot(g, ctx.r3.u32 - 4, 20, 2);
}

extern "C" GUEST_FUNC(sub_82094AF8) {
  SBX_START_UP_FALLBACK(sub_82094AF8)
  TailCallSlot(g, ctx.r3.u32 - 12, 20, 2);
}

extern "C" GUEST_FUNC(sub_82094B00) {  // App::SceneFromInterface16
  SBX_START_UP_FALLBACK(sub_82094B00)
  ctx.r3.u64 = DeleteApp(g, ctx.r3.u32 - 8, ctx.r4.u32);  // the App's delete, adjusted
}

// Setters. Return r3.
extern "C" GUEST_FUNC(sub_8209AD00) {  // SetAppInterface84
  SBX_START_UP_FALLBACK(sub_8209AD00)
  SetAppInterface84(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8209AD20) {  // ReadError::SetApp
  SBX_START_UP_FALLBACK(sub_8209AD20)
  SetReadErrorApp(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8209F6B8) {  // SetRenderApp
  SBX_START_UP_FALLBACK(sub_8209F6B8)
  SetRenderApp(ctx.r3.u32);
}

// Clears. r3 is left as it came.
extern "C" GUEST_FUNC(sub_8209AD10) {
  SBX_START_UP_FALLBACK(sub_8209AD10)
  SetAppInterface84(0);
}

extern "C" GUEST_FUNC(sub_8209AD30) {
  SBX_START_UP_FALLBACK(sub_8209AD30)
  SetReadErrorApp(0);
}

extern "C" GUEST_FUNC(sub_8209F6C8) {
  SBX_START_UP_FALLBACK(sub_8209F6C8)
  SetRenderApp(0);
}

// SceneTarget::Destroy, SceneTarget::~SceneTarget
extern "C" GUEST_FUNC(sub_8209BDD8) {
  SBX_START_UP_FALLBACK(sub_8209BDD8)
  ShutDownSceneTarget(g);
}

extern "C" GUEST_FUNC(sub_8209B3E0) {
  SBX_START_UP_FALLBACK(sub_8209B3E0)
  DestroySceneTarget(g, At<SceneTarget>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8209C278) {
  SBX_START_UP_FALLBACK(sub_8209C278)
  ReleaseGraphicsObjects(g);
}

// ActionMappers::ShutDown, ClientList::UnbindAll
extern "C" GUEST_FUNC(sub_8209F270) {
  SBX_START_UP_FALLBACK(sub_8209F270)
  ShutDownActionMappers(g);
}

extern "C" GUEST_FUNC(sub_8210B0C8) {
  SBX_START_UP_FALLBACK(sub_8210B0C8)
  ctx.r3.u64 = UnbindActionMappers(g, ctx.r3.u32);
}

// Network shut-down and its two parts.
extern "C" GUEST_FUNC(sub_8214C8A8) {
  SBX_START_UP_FALLBACK(sub_8214C8A8)
  ShutDownNetwork(g);
}

extern "C" GUEST_FUNC(sub_821471C8) {
  SBX_START_UP_FALLBACK(sub_821471C8)
  CloseNetworkHandles(g);
}

extern "C" GUEST_FUNC(sub_8214D8B0) {
  SBX_START_UP_FALLBACK(sub_8214D8B0)
  CloseNetworkHandle(g);
}

// AppCameraEntry::AppCameraEntry
void game::AppCameraEntryConstruct(uint32_t address) {
  AppCameraEntry* entry = At<AppCameraEntry>(address);
  entry->vtable = kAppCameraEntryVtable;
  for (u32_be& word : entry->unknown_4) {
    word = 0;
  }
}

extern "C" GUEST_FUNC(sub_820A7568) {
  SBX_START_UP_FALLBACK(sub_820A7568)
  game::AppCameraEntryConstruct(ctx.r3.u32);
}

// ClearWords8110: returns r3.
extern "C" GUEST_FUNC(sub_8225D588) {
  SBX_START_UP_FALLBACK(sub_8225D588)
  ClearWords8110();
}

extern "C" GUEST_FUNC(sub_82094A30) {  // Sub82094A30: the word at +112
  SBX_START_UP_FALLBACK(sub_82094A30)
  ctx.r3.u64 = At<AppObject>(ctx.r3.u32)->unknown_112;
}

extern "C" GUEST_FUNC(sub_82094A38) {  // Sub82094A38: the word at +108
  SBX_START_UP_FALLBACK(sub_82094A38)
  ctx.r3.u64 = At<AppObject>(ctx.r3.u32)->unknown_108;
}

// ActionMapper::Unbind, for the mapper's destructor (action_mappers.cpp).
void game::ActionMapperUnbind(Guest& g, game::ActionMapper* mapper) {
  UnbindActionMapper(g, mapper);
}

// --- The read error screen ---

namespace {

// The thread that draws the read error screen (vtable 0x82001020; slot 0 its
// deleting destructor, slot 1 its loop). One instance, in data.
constexpr uint32_t kReadErrorScreen = 0x825F0328;
struct ReadErrorScreen {
  u32_be vtable;
  u32_be services;  // Slot 7 gives the renderer.
};
GUEST_SIZE(ReadErrorScreen, 8);

// ReportReadError (sub_8209AD48): starts the error screen's thread and shows
// the disc error (the game ends there); it doesn't come back.
void ReportReadError(Guest& g) {
  constexpr uint32_t kFirstWord = 80;
  constexpr uint32_t kSecondWord = 84;
  constexpr uint32_t kThread = 96;
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t thread = frame.Local(kThread);
  game::ThreadConstruct(At<game::GameThread>(thread));  // Thread::Thread
  *At<u32_be>(frame.Local(kFirstWord)) = 0;
  *At<u32_be>(frame.Local(kSecondWord)) = 0;
  game::ThreadBegin(g, At<game::GameThread>(thread), kReadErrorScreen, At<guest::u32_be>(frame.Local(kSecondWord)),
         At<guest::u32_be>(frame.Local(kFirstWord)));  // Thread::Start
  game::system_library::ShowDiscError();  // XShowDirtyDiscErrorUI: doesn't return
}

// The error screen's loop (slot 1, sub_8209ADD8): clears the screen to black
// and presents it, forever.
void RunReadErrorScreen(Guest& g, const ReadErrorScreen* screen) {
  constexpr uint32_t kGetRendererSlot = 7;
  constexpr uint32_t kGetDisplaySlot = 3;
  constexpr uint32_t kDevice = 80;
  constexpr uint32_t kClearAll = 63;
  constexpr int32_t kBlack = int32_t(0xFF000000u);
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t renderer = g.CallVirtual(At<void>(screen->services), kGetRendererSlot);
  const uint32_t display = g.CallVirtual(At<void>(renderer), kGetDisplaySlot);
  const uint32_t device = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(display));  // The display's device
  *At<u32_be>(frame.Local(kDevice)) = device;
  renderer::device::calls::SetRenderState(g, device, 380u, 1u);
  for (;;) {
    g.ctx.f1.f64 = 0.0;  // [0x82000A24]
    renderer::device::calls::Clear(g, uint32_t(*At<u32_be>(frame.Local(kDevice))), 0u, 0u,
                                   kClearAll, kBlack, g.ctx.f1.f64, 0u);  // Clear
    renderer::ResolveFrontBuffer(g, display);
    renderer::device::present::WaitForPresentInterval(g,
                                                      uint32_t(*At<u32_be>(frame.Local(kDevice))));
    const uint32_t surface = game::VideoOutputFrontBuffer(At<game::DisplaySettings>(display));
    renderer::device::present::Swap(g, uint32_t(*At<u32_be>(frame.Local(kDevice))), surface, 0u);
    game::VideoOutputFlipFrontBuffer(At<game::DisplaySettings>(display));
  }
}

}  // namespace

void game::ReportReadError(Guest& g) { ::ReportReadError(g); }

extern "C" GUEST_FUNC(sub_8209AD48) {
  SBX_START_UP_FALLBACK(sub_8209AD48)
  ::ReportReadError(g);
}

// The error screen's deleting destructor (slot 0, also the thread owner
// base's at 0x82000ECC): r4 the flags.
extern "C" GUEST_FUNC(sub_8209AD88) {
  SBX_START_UP_FALLBACK(sub_8209AD88)
  const uint32_t object = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  game::ThreadOwnerBaseDestruct(object);  // The thread owner base's destructor.
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, object);  // operator delete
  }
  ctx.r3.u64 = object;
}

extern "C" GUEST_FUNC(sub_8209ADD8) {
  SBX_START_UP_FALLBACK(sub_8209ADD8)
  RunReadErrorScreen(g, At<ReadErrorScreen>(ctx.r3.u32));
}

// Surface::EdramTiles: r3 width, r4 height, r5 the format, r6 the
// multisample mode.
uint32_t game::EdramTiles(uint32_t width, uint32_t height, uint32_t format, int32_t multisample) {
  return ::EdramTiles(width, height, format, multisample);
}

extern "C" GUEST_FUNC(sub_8209AE88) {
  SBX_START_UP_FALLBACK(sub_8209AE88)
  ctx.r3.u64 = ::EdramTiles(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, int32_t(ctx.r6.u32));
}

// --- The scene target's recorder (kept at 0x8265CD6C) ---

namespace {

// Its two sets: a final word and the surface bound to the four targets.
struct TargetRecorder {
  u32_be final_word;
  u32_be surface;
  u32_be tile_final_word;
  u32_be tile_surface;
};
GUEST_SIZE(TargetRecorder, 16);

// SceneTarget::RecordTargets (sub_8209AF68) and RecordTileTargets
// (sub_8209B060): on the command list, command 23 (4), the surface for
// targets 0 to 3, command 24 (1), then the final word (each read as it's
// written).
void RecordTargets(Guest& g, uint32_t commands, const u32_be* surface, const u32_be* final_word) {
  constexpr uint32_t kBeginTargets = 23;
  constexpr uint32_t kEndTargets = 24;
  constexpr uint32_t kTargetCount = 4;
  guest::StackFrame frame(g.ctx, 128);
  auto reserve = [&]() { return At<u32_be>(game::CommandListTake(g, At<game::CommandList>(commands), 1u)); };
  u32_be* begin = reserve();
  begin[0] = kBeginTargets;
  begin[1] = kTargetCount;
  begin[2] = 0;
  for (uint32_t target = 0; target < kTargetCount; target++) {
    u32_be* record = reserve();
    record[0] = target;
    record[1] = *surface;
  }
  u32_be* end = reserve();
  end[1] = 1;
  end[0] = kEndTargets;
  end[2] = 0;
  u32_be* last = reserve();
  *last = *final_word;
}

}  // namespace

void game::SceneTargetRecordTargets(Guest& g, uint32_t recorder_address, uint32_t commands) {
  const TargetRecorder* recorder = At<TargetRecorder>(recorder_address);
  RecordTargets(g, commands, &recorder->surface, &recorder->final_word);
}

// r3 the recorder, r4 the command list.
extern "C" GUEST_FUNC(sub_8209AF68) {
  SBX_START_UP_FALLBACK(sub_8209AF68)
  game::SceneTargetRecordTargets(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8209B060) {
  SBX_START_UP_FALLBACK(sub_8209B060)
  const TargetRecorder* recorder = At<TargetRecorder>(ctx.r3.u32);
  RecordTargets(g, ctx.r4.u32, &recorder->tile_surface, &recorder->tile_final_word);
}

// --- The scene target's passes ---

namespace {

using game::CommandChunkHeader;
using game::CommandList;
using game::TexturedRect;

// SceneTarget::RecordPasses' frame: the three screen rectangles it hands
// TexturedRect::Record (their +76 never written: the stack's word).
constexpr uint32_t kPassesFrameBytes = 656;
constexpr uint32_t kTileRect = 96;
constexpr uint32_t kResolveRect = 224;
constexpr uint32_t kScreenRect = 352;

// The passes each scene target mode records.
constexpr uint32_t kPassFrame = 0x1;         // A clear of the full frame.
constexpr uint32_t kPassTexture = 0x2;       // The frame resolved to the texture and drawn back.
constexpr uint32_t kPassTargets = 0x4;       // The bound targets cleared (with kPassTexture's draw).
constexpr uint32_t kPassTiled = 0x8;         // The tiled targets and the texture drawn.

uint32_t PassesFor(uint32_t mode) {
  switch (mode) {
    case 0:
      return kPassFrame | kPassTexture | kPassTargets;
    case 1:
      return kPassTargets;
    case 3:
      return kPassFrame;
    case 4:
      return kPassTiled;
    default:
      return 0;
  }
}

constexpr uint32_t kResolveColorFormat = 0x18280186;
constexpr uint32_t kResolveDepthFormat = 0x1A220197;

game::Command* TakeCommand(Guest& g, CommandList* list, uint32_t command, uint32_t count) {
  auto* slot = At<game::Command>(game::CommandListTake(g, list, 1));
  slot->count = count;
  slot->command = command;
  slot->argument = 0;
  return slot;
}

// Command 40: its first two words only.
void TakeCommand40(Guest& g, CommandList* list) {
  auto* slot = At<game::Command>(game::CommandListTake(g, list, 1));
  slot->command = 40;
  slot->count = 0;
}

CommandChunkHeader* TakeHeader(Guest& g, CommandList* list) {
  auto* header = At<CommandChunkHeader>(game::CommandListTake(g, list, 1));
  header->kind = 5;
  header->link = 0;
  return header;
}

// Command 29 (1) and a slot of 143 alone (the rest left as they are).
void TakeState143(Guest& g, CommandList* list) {
  TakeCommand(g, list, 29, 1);
  *At<u32_be>(game::CommandListTake(g, list, 1)) = 143;
}

// Command 26 and its clear: black, depth 0, flags 49.
void TakeClear(Guest& g, CommandList* list) {
  TakeCommand(g, list, 26, 1);
  auto* clear = At<game::ClearItem>(game::CommandListTakeBytes(g, list, sizeof(game::ClearItem), false));
  clear->z = 0.0f;
  clear->flags = 49;
  clear->color = 0xFF000000u;
  clear->stencil = 0;
  clear->rect_count = 0;
  clear->unknown_0 = 0;
}

// Command 25 and a resolve into the target's texture (`mode` 2 or 3).
game::ResolveItem* TakeResolve(Guest& g, CommandList* list, const SceneTarget* target, uint32_t mode) {
  TakeCommand(g, list, 25, 1);
  auto* resolve = At<game::ResolveItem>(game::CommandListTakeResolve(g, list, false));
  resolve->flags = mode;
  resolve->resolve_flags = 0;
  resolve->clear_z = 0.0f;
  resolve->level = 0;
  resolve->slice = 0;
  resolve->unknown_52 = 0;
  resolve->texture = target->texture;
  resolve->clear_color[0] = 0;
  resolve->clear_color[1] = 0;
  resolve->clear_color[2] = 0;
  resolve->clear_color[3] = 255;
  resolve->color_format = kResolveColorFormat;
  resolve->target_index = 0;
  resolve->depth_format = kResolveDepthFormat;
  return resolve;
}

// The chunk to the render queue at `key` (depth 0).
void SubmitPass(Guest& g, CommandChunkHeader* header, uint32_t key) {
  void* manager = At<void>(*At<u32_be>(game::kRenderManager));
  const uint32_t scene = g.CallVirtual(manager, game::RenderManagerSlots::kScene);
  const uint32_t queue = g.CallVirtual(At<void>(scene), game::RenderSceneSlots::kRenderQueue);
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(At<void>(queue), game::RenderQueueSlots::kSubmit, header, key);
}

// The scene target's texture drawn as a screen rectangle of `width` by
// `height` (texture corners 0 to `extent`) at `key`, built at the frame's `at`.
void DrawTexture(Guest& g, const guest::StackFrame& frame, uint32_t at, const SceneTarget* target,
                 int32_t width, int32_t height, float extent, uint32_t key) {
  TexturedRect* rect = At<TexturedRect>(frame.Local(at));
  rect->transform.right = game::Vector{1.0f, 0.0f, 0.0f, 0.0f};
  rect->transform.up = game::Vector{0.0f, 1.0f, 0.0f, 0.0f};
  rect->transform.forward = game::Vector{0.0f, 0.0f, 1.0f, 0.0f};
  rect->transform.position = game::Vector{0.0f, 0.0f, 0.0f, 1.0f};
  rect->kind = 0;
  rect->unknown_68 = 0;
  rect->unknown_72 = 2;
  rect->left = 0;
  rect->top = 0;
  rect->width = width;
  rect->height = height;
  rect->u0 = 0.0f;
  rect->v0 = 0.0f;
  rect->u1 = extent;
  rect->v1 = extent;
  rect->texture = target->texture;
  rect->blended = 0;
  game::TexturedRectRecord(g, rect, key);  // TexturedRect::Record
}

}  // namespace

namespace game {

// SceneTarget::RecordPasses (sub_8209B4F0): by the target's mode, the
// frame's passes on the command list, each its own chunk to the render queue:
// the tiled targets (mode 4: the tiling, a black clear, then the texture
// drawn at 594), the frame clear (`frame_key`), the bound targets (with a
// resolve to the texture first and the texture drawn at 1024 x 576 for mode
// 0; `targets_key`), and the texture resolved and drawn back full screen at
// 0.8 of its size (`texture_key`).
void SceneTargetRecordPasses(Guest& g, SceneTarget* target, CommandList* list, uint32_t targets_key,
                             uint32_t texture_key, uint32_t frame_key) {
  guest::StackFrame frame(g.ctx, kPassesFrameBytes);
  const TargetRecorder* recorder = At<TargetRecorder>(AddressOf(target));
  const uint32_t commands = AddressOf(list);
  const uint32_t passes = PassesFor(target->mode);
  if ((passes & kPassTiled) != 0) {
    CommandListOpenChunk(g, list);
    CommandChunkHeader* targets = TakeHeader(g, list);
    RecordTargets(g, commands, &recorder->tile_surface, &recorder->tile_final_word);
    TakeCommand(g, list, 32, 1);
    u32_be* tiles = At<u32_be>(CommandListTake(g, list, 1));
    const uint32_t block = *At<u32_be>(kTiling);
    tiles[0] = 0;
    tiles[1] = At<Tiling>(block)->tile_count;
    tiles[2] = AddressOf(At<Tiling>(block)->tiles);
    TakeClear(g, list);
    TakeCommand(g, list, 36, 0);
    CommandChunkHeader* draw = TakeHeader(g, list);
    TakeCommand(g, list, 33, 1);
    u32_be* texture = At<u32_be>(CommandListTake(g, list, 1));
    texture[0] = 771;
    texture[1] = target->texture;
    TakeState143(g, list);
    TakeCommand(g, list, 36, 0);
    CommandListCloseChunk(list);
    SubmitPass(g, targets, 108);
    SubmitPass(g, draw, 594);
    DrawTexture(g, frame, kTileRect, target, 1280, 720, 1.0f, 594);
  }
  if ((passes & kPassFrame) != 0) {
    CommandListOpenChunk(g, list);
    CommandChunkHeader* header = TakeHeader(g, list);
    TakeState143(g, list);
    TakeClear(g, list);
    TakeCommand(g, list, 36, 0);
    CommandListCloseChunk(list);
    SubmitPass(g, header, frame_key);
  }
  if ((passes & (kPassTexture | kPassTargets)) != 0) {
    CommandListOpenChunk(g, list);
    CommandChunkHeader* header = TakeHeader(g, list);
    const bool texture = (passes & kPassTexture) != 0;
    if (texture) {
      TakeResolve(g, list, target, 2);
    }
    RecordTargets(g, commands, &recorder->surface, &recorder->final_word);
    TakeClear(g, list);
    TakeCommand(g, list, 1, 1);
    TakeCommand40(g, list);
    TakeCommand(g, list, 36, 0);
    CommandListCloseChunk(list);
    SubmitPass(g, header, targets_key);
    if (texture) {
      DrawTexture(g, frame, kResolveRect, target, 1024, 576, 1.0f, targets_key);
    }
  }
  if ((passes & kPassTargets) != 0) {
    CommandListOpenChunk(g, list);
    CommandChunkHeader* header = TakeHeader(g, list);
    game::ResolveItem* resolve = TakeResolve(g, list, target, 3);
    resolve->source_rect.left = 0;
    resolve->source_rect.right = 1024;
    resolve->source_rect.top = 0;
    resolve->source_rect.bottom = 576;
    TakeState143(g, list);
    TakeCommand(g, list, 1, 1);
    TakeCommand40(g, list);
    TakeCommand(g, list, 36, 0);
    CommandListCloseChunk(list);
    SubmitPass(g, header, texture_key);
    DrawTexture(g, frame, kScreenRect, target, 1280, 720, 0.8f, texture_key);
  }
}

}  // namespace game

// SceneTarget::RecordPasses: r3 the target, r4 the command list, r5 to r7
// the targets', texture's and frame's sort keys.
extern "C" GUEST_FUNC(sub_8209B4F0) {
  SBX_START_UP_FALLBACK(sub_8209B4F0)
  game::SceneTargetRecordPasses(g, At<SceneTarget>(ctx.r3.u32), At<game::CommandList>(ctx.r4.u32),
                                ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// Billboards::Init
extern "C" GUEST_FUNC(sub_8209BFA8) {
  SBX_START_UP_FALLBACK(sub_8209BFA8)
  BillboardsInit(g);
}
