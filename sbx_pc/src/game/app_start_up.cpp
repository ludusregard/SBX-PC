// Native app start-up and shut-down (--native_app_start_up): App::App,
// App::StartUp, the shut-down, and the scene target.
//
// Still recompiled: Billboards::Init (passes D3DXCompileShader arguments on
// the stack), CreateVertexDeclaration and the XHV voice engine (Xbox library
// code), and CameraPasses::ShutDown (sub_8209FCC0: as compiled it releases
// pass 0's surfaces forever and never returns; the app never shuts down in
// play).

#include "base/settings.h"
#include "game/app.h"
#include "game/input.h"

SBX_SETTING_BOOL(native_app_start_up, true, "Overrides", "Runtime", "App start-up and shut-down.");

namespace {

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
constexpr uint32_t kRenderApp = 0x826AA880;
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

bool On() { return SBX_GET(native_app_start_up); }

uint32_t OperatorNew(Guest& g, uint32_t bytes) { return g.Call(sub_8258C000, bytes); }

void SetAppInterface84(uint32_t app) { *At<u32_be>(kAppInterface84) = app; }
void SetReadErrorApp(uint32_t app) { *At<u32_be>(kReadErrorApp) = app; }
void SetRenderApp(uint32_t app) { *At<u32_be>(kRenderApp) = app; }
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

// The scene's render target: 1024 x 576 surfaces, tile-sized surfaces and a
// 1280 x 720 texture.
struct SceneTarget {
  u32_be color;       // In the depth surface's EDRAM tiles.
  u32_be depth;
  u32_be tile_color;  // In the tile depth surface's tiles.
  u32_be tile_depth;
  u32_be width;
  u32_be height;
  u32_be texture;
  u32_be mode;  // Set by Modes::SetSceneTargetMode.
};
GUEST_SIZE(SceneTarget, 32);

constexpr uint32_t kVideoOutput = 0x8265CD68;
constexpr uint32_t kSceneTarget = 0x8265CD6C;

constexpr uint32_t kDepthFormat = 0x1A2201BF;
constexpr uint32_t kColorFormat = 0x1A220197;
constexpr uint32_t kTextureFormat = 0x182801B6;

// The device, through the video output.
uint32_t Device(Guest& g) {
  constexpr uint32_t kVideoSlot = 7;
  constexpr uint32_t kDeviceSlot = 3;
  const uint32_t video = g.CallVirtual(At<void>(*At<u32_be>(kVideoOutput)), kVideoSlot);
  return g.CallVirtual(At<void>(video), kDeviceSlot);
}

// CreateSurface's parameter block.
struct SurfaceParameters {
  u32_be base;
  u32_be unknown_4;
  u32_be unknown_8;
};

void ConstructSceneTarget(Guest& g, SceneTarget* target) {
  guest::StackFrame frame(g.ctx, 192);
  u32_be* lock = At<u32_be>(frame.Local(80));
  Size* largest = At<Size>(frame.Local(88));
  SurfaceParameters* tiled = At<SurfaceParameters>(frame.Local(96));
  SurfaceParameters* plain = At<SurfaceParameters>(frame.Local(112));

  target->width = 1024;
  target->mode = 0;
  target->height = 576;
  *lock = g.Call(sub_82573468, Device(g));  // Device::Lock

  *plain = {0, 0, 0};
  *tiled = {0, 0, 0};
  target->depth = g.Call(sub_822A3410, uint32_t(target->width), uint32_t(target->height),
                                 kDepthFormat, 1u, plain);  // Device::CreateSurface
  tiled->base = g.Call(sub_8209AE88, uint32_t(target->width), uint32_t(target->height),
                       kTextureFormat, 1u);  // Surface::EdramTiles
  tiled->unknown_4 = 0;
  target->color = g.Call(sub_822A3410, uint32_t(target->width), uint32_t(target->height),
                           kColorFormat, 1u, tiled);
  target->texture = g.Call(sub_822A32F0, 1280u, 720u, 1u, 1u, 0u, kTextureFormat, 0u,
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
  target->tile_depth = g.Call(sub_822A3410, width, height, kDepthFormat, multisample, plain);
  tiled->base = g.Call(sub_8209AE88, width, height, kDepthFormat, multisample);
  tiled->unknown_4 = 0;
  target->tile_color = g.Call(sub_822A3410, width, height, kColorFormat, multisample, tiled);
  const uint32_t device = Device(g);
  g.Call(sub_825734A8, device, lock);  // Device::Unlock
}

// SceneTarget::Create: interface is the app's +16 interface.
void CreateSceneTarget(Guest& g, uint32_t interface) {
  *At<u32_be>(kVideoOutput) = interface;
  SceneTarget* target = At<SceneTarget>(OperatorNew(g, sizeof(SceneTarget)));
  if (target != nullptr) {
    ConstructSceneTarget(g, target);
  }
  *At<u32_be>(kSceneTarget) = AddressOf(target);
}

// SceneTarget::~SceneTarget (sub_8209B3E0)
void DestroySceneTarget(Guest& g, SceneTarget* target) {
  guest::StackFrame frame(g.ctx, 128);
  u32_be* lock = At<u32_be>(frame.Local(80));
  *lock = g.Call(sub_82573468, Device(g));  // Device::Lock
  for (u32_be* surface : {&target->depth, &target->color, &target->tile_depth,
                          &target->tile_color, &target->texture}) {
    g.Call(sub_822A3DB8, uint32_t(*surface));  // Release
    *surface = 0;
  }
  const uint32_t device = Device(g);
  g.Call(sub_825734A8, device, lock);  // Device::Unlock
}

// SceneTarget::Destroy (sub_8209BDD8): clears the video output before the
// destructor asks it for the device, so the game reads through guest
// address 0 here. The app never shuts down in play.
void ShutDownSceneTarget(Guest& g) {
  *At<u32_be>(kVideoOutput) = 0;
  SceneTarget* target = At<SceneTarget>(*At<u32_be>(kSceneTarget));
  if (target != nullptr) {
    DestroySceneTarget(g, target);
    g.Call(sub_8258C868, AddressOf(target));  // operator delete
  }
  *At<u32_be>(kSceneTarget) = 0;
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
      g.Call(sub_822A3DB8, object);  // Release
    }
  }
}

// ClientList::UnbindAll (sub_8210B0C8): returns 1.
uint32_t UnbindActionMappers(Guest& g, uint32_t clients) {
  constexpr uint32_t kMapperType = 2;
  for (uint32_t i = 0; i < g.Call(sub_82581F80, clients, kMapperType, 0u); i++) {  // ClientList::Count
    const uint32_t mapper = g.Call(sub_82581F30, kMapperType, i);  // ClientList::Find
    g.Call(sub_8210B4B0, mapper);  // ActionMapper::Unbind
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
    g.Call(sub_82292860, uint32_t(At<u32_be>(kNetworkHandles)[i]));  // CloseHandle
  }
}

void CloseNetworkHandle(Guest& g) {
  const uint32_t handle = *At<u32_be>(kNetworkHandle);
  if (handle != 0 && handle != 0xFFFFFFFFu) {
    g.Call(sub_82292860, handle);  // CloseHandle
  }
  *At<u32_be>(kNetworkHandle) = 0;
  *At<u32_be>(kNetworkWord) = 0;
}

void ShutDownNetwork(Guest& g) {
  CloseNetworkHandles(g);
  CloseNetworkHandle(g);
}

// App::StartUp: interface is App::Services.
void StartUp(Guest& g, uint32_t interface) {
  using game::app::AppServicesSlot;
  constexpr uint32_t kArchiveBytes = 0xC80000;
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t memory_status = frame.Local(80);  // GlobalMemoryStatus's, never read
  void* app = At<void>(interface);
  g.Call(sub_822927E0, memory_status);  // GlobalMemoryStatus
  SetReadErrorApp(interface);
  SetAppInterface84(interface);
  SetRenderApp(interface);
  CreateSceneTarget(g, interface);
  g.Call(sub_8209E348, g.CallVirtual(app, AppServicesSlot::kWorkerPool),
         kArchiveBytes);  // Archive::Init
  g.Call(sub_8209F568, interface, 1u);  // ActionMappers::Init
  g.Call(sub_8209FAB0);                 // CameraPasses::Init
  g.Call(sub_8209CF08);                 // ScreenFades::Init
  g.Call(sub_820A4588, interface);      // Movies::Set
  g.Call(sub_8209BFA8);                 // Billboards::Init
  g.Call(sub_82110180, g.CallVirtual(app, AppServicesSlot::kSoundManager));  // SoundGlobals::Init
  g.Call(sub_820A01A0, interface);      // SaveInterface::Init
  g.Call(sub_8214C7F8, interface);      // The network manager's set-up
  g.Call(sub_8210AEF8);
  ClearWords8110();
  g.Call(sub_8209F718);
  g.Call(sub_8209D850);
  g.Call(sub_822927E0, memory_status);
}

// App::ShutDownServices
void ShutDownServices(Guest& g) {
  g.Call(sub_821611F0);
  g.Call(sub_821611F0);
  ShutDownNetwork(g);
  g.Call(sub_820A01F0);  // SaveInterface::Clear
  g.Call(sub_821102B0);
  ReleaseGraphicsObjects(g);
  g.Call(sub_820A45C0);
  g.Call(sub_821611F0);
  g.Call(sub_8209FCC0);  // CameraPasses::ShutDown (recompiled: it never returns)
  ShutDownActionMappers(g);
  g.Call(sub_8209D4D0);
  ShutDownSceneTarget(g);
  SetRenderApp(0);
  SetAppInterface84(0);
  SetReadErrorApp(0);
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
  app->camera = camera != 0 ? g.Call(sub_820A8B00, camera, camera_set_up) : 0;

  movie_set_up[0] = app->Interface();
  movie_set_up[1] = AddressOf(&app->interfaces[1]);
  const uint32_t movie = OperatorNew(g, kMovieBytes);
  app->movie = movie != 0 ? g.Call(sub_820AE970, movie, movie_set_up) : 0;

  *key = 3;
  app->sound_manager = g.Call(sub_82119D08, &app->interfaces[2], kSoundBanks, key);
  StartUp(g, app->Services());
}

#define SBX_START_UP_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                \
  if (!On()) {                        \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);

// App::App
extern "C" REX_FUNC(sub_82094BB8) {
  SBX_START_UP_FALLBACK(sub_82094BB8)
  App* app = At<App>(ctx.r3.u32);
  game::app::ConstructApp(g, app, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(app);
}

// App::StartUp
extern "C" REX_FUNC(sub_821066D0) {
  SBX_START_UP_FALLBACK(sub_821066D0)
  StartUp(g, ctx.r3.u32);
}

// App::ShutDownServices, and App::ShutDown.
extern "C" REX_FUNC(sub_82106800) {
  SBX_START_UP_FALLBACK(sub_82106800)
  ShutDownServices(g);
}

extern "C" REX_FUNC(sub_821068A0) {
  SBX_START_UP_FALLBACK(sub_821068A0)
  g.Call(sub_82106858);  // BootData::Unload
  ShutDownServices(g);
}

// Tiling::LargestTile
extern "C" REX_FUNC(sub_8209AEF8) {
  SBX_START_UP_FALLBACK(sub_8209AEF8)
  LargestTile(At<Tiling>(ctx.r3.u32), At<Size>(ctx.r4.u32));
}

// SceneTarget::SceneTarget
extern "C" REX_FUNC(sub_8209B190) {
  SBX_START_UP_FALLBACK(sub_8209B190)
  SceneTarget* target = At<SceneTarget>(ctx.r3.u32);
  ConstructSceneTarget(g, target);
  ctx.r3.u64 = AddressOf(target);
}

// SceneTarget::Create
extern "C" REX_FUNC(sub_8209B498) {
  SBX_START_UP_FALLBACK(sub_8209B498)
  CreateSceneTarget(g, ctx.r3.u32);
  ctx.r3.u64 = *At<u32_be>(kSceneTarget);  // The target, as the original leaves r3.
}

// The app's interface getters: tail calls to a slot of a framework interface
// held in the app's interface (other registers passed on).
namespace {
void TailCallSlot(Guest& g, uint32_t interface, uint32_t offset, uint32_t slot) {
  g.CallVirtual(At<void>(*At<u32_be>(interface + offset)), slot);
}
}  // namespace

extern "C" REX_FUNC(sub_82094938) {  // App::FrameDriver
  SBX_START_UP_FALLBACK(sub_82094938)
  TailCallSlot(g, ctx.r3.u32, 20, 2);
}

extern "C" REX_FUNC(sub_82094950) {  // App::SceneFromInterface8
  SBX_START_UP_FALLBACK(sub_82094950)
  TailCallSlot(g, ctx.r3.u32, 16, 3);
}

extern "C" REX_FUNC(sub_82094968) {
  SBX_START_UP_FALLBACK(sub_82094968)
  TailCallSlot(g, ctx.r3.u32, 20, 1);
}

extern "C" REX_FUNC(sub_82094980) {
  SBX_START_UP_FALLBACK(sub_82094980)
  TailCallSlot(g, ctx.r3.u32, 16, 4);
}

// Thunks: `this` adjusted back to the getter's interface.
extern "C" REX_FUNC(sub_82094AB8) {  // App::FrameDriverFromInterface16
  SBX_START_UP_FALLBACK(sub_82094AB8)
  TailCallSlot(g, ctx.r3.u32 - 12, 20, 1);
}

extern "C" REX_FUNC(sub_82094AC8) {
  SBX_START_UP_FALLBACK(sub_82094AC8)
  TailCallSlot(g, ctx.r3.u32 - 8, 16, 3);
}

extern "C" REX_FUNC(sub_82094AD8) {  // App::FrameDriverFromInterface8
  SBX_START_UP_FALLBACK(sub_82094AD8)
  TailCallSlot(g, ctx.r3.u32 - 4, 20, 2);
}

extern "C" REX_FUNC(sub_82094AF8) {
  SBX_START_UP_FALLBACK(sub_82094AF8)
  TailCallSlot(g, ctx.r3.u32 - 12, 20, 2);
}

extern "C" REX_FUNC(sub_82094B00) {  // App::SceneFromInterface16
  SBX_START_UP_FALLBACK(sub_82094B00)
  ctx.r3.u64 = ctx.r3.u32 - 8;
  sub_82094E08(ctx, base);
}

// Setters. Return r3.
extern "C" REX_FUNC(sub_8209AD00) {  // SetAppInterface84
  SBX_START_UP_FALLBACK(sub_8209AD00)
  SetAppInterface84(ctx.r3.u32);
}

extern "C" REX_FUNC(sub_8209AD20) {  // ReadError::SetApp
  SBX_START_UP_FALLBACK(sub_8209AD20)
  SetReadErrorApp(ctx.r3.u32);
}

extern "C" REX_FUNC(sub_8209F6B8) {  // SetRenderApp
  SBX_START_UP_FALLBACK(sub_8209F6B8)
  SetRenderApp(ctx.r3.u32);
}

// Clears. r3 is left as it came.
extern "C" REX_FUNC(sub_8209AD10) {
  SBX_START_UP_FALLBACK(sub_8209AD10)
  SetAppInterface84(0);
}

extern "C" REX_FUNC(sub_8209AD30) {
  SBX_START_UP_FALLBACK(sub_8209AD30)
  SetReadErrorApp(0);
}

extern "C" REX_FUNC(sub_8209F6C8) {
  SBX_START_UP_FALLBACK(sub_8209F6C8)
  SetRenderApp(0);
}

// SceneTarget::Destroy, SceneTarget::~SceneTarget
extern "C" REX_FUNC(sub_8209BDD8) {
  SBX_START_UP_FALLBACK(sub_8209BDD8)
  ShutDownSceneTarget(g);
}

extern "C" REX_FUNC(sub_8209B3E0) {
  SBX_START_UP_FALLBACK(sub_8209B3E0)
  DestroySceneTarget(g, At<SceneTarget>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8209C278) {
  SBX_START_UP_FALLBACK(sub_8209C278)
  ReleaseGraphicsObjects(g);
}

// ActionMappers::ShutDown, ClientList::UnbindAll
extern "C" REX_FUNC(sub_8209F270) {
  SBX_START_UP_FALLBACK(sub_8209F270)
  ShutDownActionMappers(g);
}

extern "C" REX_FUNC(sub_8210B0C8) {
  SBX_START_UP_FALLBACK(sub_8210B0C8)
  ctx.r3.u64 = UnbindActionMappers(g, ctx.r3.u32);
}

// Network shut-down and its two parts.
extern "C" REX_FUNC(sub_8214C8A8) {
  SBX_START_UP_FALLBACK(sub_8214C8A8)
  ShutDownNetwork(g);
}

extern "C" REX_FUNC(sub_821471C8) {
  SBX_START_UP_FALLBACK(sub_821471C8)
  CloseNetworkHandles(g);
}

extern "C" REX_FUNC(sub_8214D8B0) {
  SBX_START_UP_FALLBACK(sub_8214D8B0)
  CloseNetworkHandle(g);
}

// AppCameraEntry::AppCameraEntry
extern "C" REX_FUNC(sub_820A7568) {
  SBX_START_UP_FALLBACK(sub_820A7568)
  AppCameraEntry* entry = At<AppCameraEntry>(ctx.r3.u32);
  entry->vtable = kAppCameraEntryVtable;
  for (u32_be& word : entry->unknown_4) {
    word = 0;
  }
}

// ClearWords8110: returns r3.
extern "C" REX_FUNC(sub_8225D588) {
  SBX_START_UP_FALLBACK(sub_8225D588)
  ClearWords8110();
}

extern "C" REX_FUNC(sub_82094A30) {  // Sub82094A30: the word at +112
  SBX_START_UP_FALLBACK(sub_82094A30)
  ctx.r3.u64 = At<AppObject>(ctx.r3.u32)->unknown_112;
}

extern "C" REX_FUNC(sub_82094A38) {  // Sub82094A38: the word at +108
  SBX_START_UP_FALLBACK(sub_82094A38)
  ctx.r3.u64 = At<AppObject>(ctx.r3.u32)->unknown_108;
}
