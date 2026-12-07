// Interior accessories: the set at [0x826B51F0], its entries, skeleton swing,
// skin matrices and draws. Still recompiled: the archive, VirtualAlloc/VirtualFree,
// the skeleton base's construction, the vector library's matrices, atan2 and pow.

#include "game/accessories.h"

#include "base/settings.h"

#include <simde/x86/sse4.1.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>

SBX_SETTING_BOOL(native_accessories, true, "Overrides", "Cars",
                 "Interior accessories, their skinning and skeleton.");

namespace {

using game::Accessories;
using game::Accessory;
using game::AccessoryEntry;
using game::AccessoryFile;
using game::AccessorySkeleton;
using game::Vector;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::ptr;
using guest::u32_be;

bool On() { return SBX_GET(native_accessories); }

constexpr uint32_t kSet = 0x826B51F0;  // [it] the set (writable)
constexpr uint32_t kEmptyVtable = 0x82000A40;  // What a destroyed base is left with.
constexpr uint32_t kFileOnArchiveDone = 0x820F0AB0;
constexpr uint32_t kEntryOnLoaded = 0x820F06B0;  // AccessoryEntry::OnLoaded
constexpr int32_t kFirstAsset = 23006;           // entry i's file is asset kFirstAsset + i
constexpr uint32_t kAllocType = 0x00801000;      // MEM_COMMIT | 0x800000
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

// VirtualAlloc (sub_82292DD8).
uint32_t AllocPages(Guest& g, uint32_t bytes) {
  return g.Call(sub_82292DD8, 0u, bytes, kAllocType, kPageReadWrite);
}

// AccessoryFile::FreeData (sub_820F0760): r3 is left as the word, as the original leaves it.
void FreeData(Guest& g, u32_be& block) {
  g.ctx.r3.u64 = block;
  if (block == 0) {
    return;
  }
  g.Call(sub_82292D70, block, 0u, kMemRelease);
  block = 0;
}

void ClearFile(AccessoryFile* file) {
  file->state = AccessoryFile::kNone;
  file->asset = -1;
  file->serial = -1;
  file->data = 0;
  file->size = 0;
  file->owns_data = 1;
  file->callback = 0;
  file->context = 0;
}

// AccessoryFile::Load (sub_820F0B20). sub_820A0860 is Archive::AssetSize,
// sub_8209DF80 Archive::Load.
void LoadFile(Guest& g, AccessoryFile* file, int32_t asset, uint32_t buffer, uint32_t callback,
              uint32_t context) {
  file->asset = asset;
  file->size = g.Call(sub_820A0860, asset);
  if (buffer != 0) {
    file->data = buffer;
    file->owns_data = 0;
  } else {
    file->data = AllocPages(g, file->size);
    file->owns_data = 1;
  }
  const uint32_t serial = g.Call(sub_8209DF80, file->asset, file->data, kFileOnArchiveDone, file, 0u, 0u);
  file->state = AccessoryFile::kLoading;
  file->callback = callback;
  file->context = context;
  file->serial = int32_t(serial);
}

uint32_t NewEntry(Guest& g);
void DestroyEntry(Guest& g, u32_be& slot);

void ReleaseEntry(Guest& g, ptr<AccessoryEntry>& slot) {
  if (slot == nullptr) {
    return;
  }
  slot->count -= 1;
  if (slot->count == 0) {
    DestroyEntry(g, slot.address);
  }
}

// 32-bit guest address arithmetic, as the original does, whatever the index.
ptr<AccessoryEntry>& EntrySlot(Accessories* set, uint32_t index) {
  return *guest::Element<ptr<AccessoryEntry>>(guest::AddressOf(set->entries), index);
}

void SetAccessoryTexture(Guest& g, Accessory* accessory, uint32_t texture, int32_t shape);
// Accessory::SetTexture (sub_820EF3D8) with r5 = -1.
void SetTexture(Guest& g, Accessory* accessory, uint32_t texture) {
  SetAccessoryTexture(g, accessory, texture, -1);
}

// Accessories::AcquireEntry (sub_820F0870)
Accessory* AcquireEntry(Guest& g, Accessories* set, uint32_t index, uint32_t texture) {
  if (index == Accessories::kNone) {
    return nullptr;
  }
  ptr<AccessoryEntry>& slot = EntrySlot(set, index);
  if (slot == nullptr) {
    slot.address = NewEntry(g);
    if (slot == nullptr) {
      return nullptr;
    }
    SetTexture(g, &slot->accessory, texture);
    AccessoryEntry* entry = slot;
    LoadFile(g, &entry->file, kFirstAsset + int32_t(index), 0, kEntryOnLoaded,
             guest::AddressOf(entry));
  } else {
    slot->count += 1;
    SetTexture(g, &slot->accessory, texture);
  }
  return &slot->accessory;
}

void ConstructSet(Accessories* set) {
  set->vtable = Accessories::kBaseVtable;
  for (auto& entry : set->entries) {
    entry = nullptr;
  }
  set->vtable = Accessories::kVtable;
  set->scale.x = 1.0f;
  set->scale.y = 1.0f;
  set->scale.z = 1.0f;
  set->scale.w = 1.0f;
}

// Accessories::Free (sub_820F0E20)
void FreeSet(Guest& g, u32_be& slot) {
  g.ctx.r3.u64 = slot;
  if (slot == 0) {
    return;
  }
  g.CallVirtual(At<Accessories>(slot), 0, 0u);
  FreeData(g, slot);
}

void SetPoint(Vector& v, float x, float y, float z, float w) {
  v.x = x;
  v.y = y;
  v.z = z;
  v.w = w;
}

// --- The accessory and its skeleton ---

constexpr uint32_t kAnchorNodeName = 0x820066E8;  // "root"
constexpr uint32_t kCommandList = 0x8296DD78;     // [it] the scene's command list

void ResetSkeleton(Guest& g, AccessorySkeleton* skeleton);

// AccessorySkeleton::SetUp: the anchor node is the first whose name contains
// kAnchorNodeName; with none it keeps its old value.
uint32_t SetUpSkeleton(Guest& g, AccessorySkeleton* skeleton) {
  if (int32_t(skeleton->set_up) == 0 && skeleton->file.state == AccessoryFile::kLoaded) {
    g.Call(sub_82580098, skeleton, uint32_t(skeleton->file.data), 0u, 1u);  // Skeleton::SetUp
    if (skeleton->node_file.file->node_count > 0) {
      for (int32_t i = 0; i < skeleton->node_file.file->node_count; i++) {
        const uint32_t name = skeleton->node_file.nodes.address + uint32_t(sizeof(game::NodeRecord)) * uint32_t(i);
        if (g.Call(sub_8258F248, name, kAnchorNodeName) != 0) {  // strstr
          skeleton->anchor_node = i;
          break;
        }
      }
      skeleton->set_up = 1;
      ResetSkeleton(g, skeleton);
    }
  }
  return skeleton->set_up;
}

// Accessory::Finish
uint32_t FinishAccessory(Guest& g, Accessory* accessory, bool release_files) {
  if (int32_t(accessory->unknown_1048) == 0 && accessory->files[0].state == AccessoryFile::kLoaded) {
    g.Call(sub_8257C238, &accessory->model, uint32_t(accessory->files[0].data),
           uint32_t(accessory->files[1].data));  // Model::Load
    if (release_files) {
      g.Call(sub_820F0BC0, &accessory->files[0]);  // AccessoryFile::Reset
      g.Call(sub_820F0BC0, &accessory->files[1]);
    }
    AccessorySkeleton* skeleton = &accessory->skeleton;
    if (SetUpSkeleton(g, skeleton) != 0) {
      accessory->position = *guest::Element<Vector>(skeleton->node_file.translations,
                                                     uint32_t(skeleton->anchor_node));
      accessory->unknown_1048 = 1;
    }
  }
  return accessory->unknown_1048;
}

// AccessorySkeleton::Move
void MoveSkeleton(Guest& g, AccessorySkeleton* skeleton, uint32_t matrix) {
  g.Call(sub_820A0E18, &skeleton->anchor_matrix, matrix);  // Matrix::Copy
  if (int32_t(skeleton->steps) == 0) {
    g.Call(sub_820A0E18, &skeleton->start_matrix, matrix);
    SetPoint(skeleton->unknown_416, 0.0f, 0.0f, 0.0f, 1.0f);
  }
}

// A command list slot holding one constant's address.
struct ConstantSlot {
  uint8_t unknown_0[2];
  guest::u16_be kind;
  u32_be address;
  uint8_t unknown_8[8];
};
GUEST_SIZE(ConstantSlot, 16);

ConstantSlot* NewConstantSlot(Guest& g, uint16_t kind, uint32_t address) {
  ConstantSlot* slot =
      At<ConstantSlot>(g.Call(sub_82572638, uint32_t(*At<u32_be>(kCommandList)), 1u));  // CommandList::AllocateSlots
  slot->address = address;
  slot->kind = kind;
  return slot;
}

// Accessory::RecordEntry: kind 3 is a constant block, kind 4 a shape's record.
uint32_t RecordEntry(Guest& g, uint32_t constants, uint32_t constants_2, uint32_t record) {
  g.Call(sub_82572568, uint32_t(*At<u32_be>(kCommandList)));  // CommandList::OpenChunk
  ConstantSlot* first = NewConstantSlot(g, 3, constants);
  NewConstantSlot(g, 3, constants_2);
  NewConstantSlot(g, 4, record);
  g.Call(sub_825725E8, uint32_t(*At<u32_be>(kCommandList)));  // CommandList::CloseChunk
  return guest::AddressOf(first);
}

uint32_t SkinMatrices(Guest& g, uint32_t matrices, uint32_t bones, int32_t count);

// Accessory::BindSkin
void BindSkin(Guest& g, Accessory* accessory, uint32_t matrices, uint32_t bones,
              uint32_t node_count) {
  const uint32_t bound = SkinMatrices(g, matrices, bones, int32_t(node_count));
  for (uint32_t shape = 0; int32_t(shape) < int32_t(accessory->model.model.shape_count); shape++) {
    const game::Mesh* mesh = guest::Element<game::Mesh>(accessory->model.model.meshes, shape);
    if (mesh->skinned == 1) {
      g.Call(sub_8257A8D0, accessory, bound, node_count, shape);
    }
  }
}

uint32_t DeleteIf(Guest& g, uint32_t object, uint32_t flags) {
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, object);  // operator delete
  }
  return object;
}

// AccessoryEntry::New
uint32_t NewEntry(Guest& g) {
  AccessoryEntry* entry = At<AccessoryEntry>(AllocPages(g, 1104));
  if (entry == nullptr) {
    return 0;
  }
  entry->count = 1;
  g.Call(sub_820F0AE0, &entry->file);       // AccessoryFile::AccessoryFile
  g.Call(sub_820EF0C8, &entry->accessory);  // Accessory::Accessory
  return guest::AddressOf(entry);
}

void DestroyEntry(Guest& g, u32_be& slot) {
  AccessoryEntry* entry = At<AccessoryEntry>(slot);
  if (entry == nullptr) {
    return;
  }
  g.Call(sub_820EF180, &entry->accessory);  // Accessory::~Accessory
  g.Call(sub_820F0C48, &entry->file);       // AccessoryFile::~AccessoryFile
  FreeData(g, slot);
}

// AccessoryEntry::OnLoaded: the entry file holds the part model, its XPR and the node file.
void OnEntryLoaded(Guest& g, AccessoryEntry* entry) {
  Accessory* accessory = &entry->accessory;
  const uint32_t data = entry->file.data;
  AccessoryFile* files[3] = {&accessory->files[0], &accessory->files[1], &accessory->skeleton.file};
  for (uint32_t i = 0; i < 3; i++) {
    const uint32_t part = g.Call(sub_82292170, data, i, 0u);  // DataFile::GetEntry
    g.Call(sub_820F0A80, files[i], part, 0u);                 // AccessoryFile::SetData
  }
  FinishAccessory(g, accessory, true);
  SetAccessoryTexture(g, accessory, accessory->unknown_1040, -1);
}

// Accessory::SetTexture: `shape` -1 is all shapes.
void SetAccessoryTexture(Guest& g, Accessory* accessory, uint32_t texture, int32_t shape) {
  constexpr uint32_t kGroups = 0x820066C8;  // The two groups' numbers.
  constexpr uint32_t kTexturesSlot = 3;
  accessory->unknown_1040 = texture;
  if (int32_t(accessory->unknown_1048) == 0) {
    return;
  }
  game::XPR* textures = At<game::XPR>(
      g.CallVirtual(&accessory->model.model.xpr_list, kTexturesSlot, 0u));
  if (textures->record_count <= texture) {
    return;
  }
  uint32_t first = uint32_t(shape);
  uint32_t end = 1;
  if (shape < 0) {
    end = accessory->model.model.shape_count;
    first = 0;
  }
  for (uint32_t s = first; s < end; s++) {
    for (uint32_t k = 0; k < 2; k++) {
      const int32_t group = int32_t(*guest::Element<u32_be>(kGroups, k));
      const int32_t count = int32_t(g.Call(sub_8257A3D8, &accessory->model, s, group));  // Model::MaterialCount
      for (int32_t i = 0; i < count; i++) {
        game::Material* material = At<game::Material>(
            g.Call(sub_8257A420, &accessory->model, s, i, group));  // Model::Material
        for (int t = 0; t < 8; t++) {
          material->texture_ids[t] = texture;
          material->texture_xprs[t] = 0;
        }
      }
    }
  }
}

// Matrix::FromScaleRotationTranslation
void FromScaleRotationTranslation(Guest& g, uint32_t out_address, const Vector* angles,
                                  const Vector* position, const Vector* scale) {
  guest::StackFrame frame(g.ctx, 192);
  const uint32_t rotation = frame.Local(80);
  game::Matrix* identity = At<game::Matrix>(rotation);
  SetPoint(identity->right, 1.0f, 0.0f, 0.0f, 0.0f);
  SetPoint(identity->up, 0.0f, 1.0f, 0.0f, 0.0f);
  SetPoint(identity->forward, 0.0f, 0.0f, 1.0f, 0.0f);
  SetPoint(identity->position, 0.0f, 0.0f, 0.0f, 1.0f);
  g.Call(sub_8258CB90, out_address, rotation, 64u);  // memcpy (wrapped)
  game::Matrix* out = At<game::Matrix>(out_address);
  out->right.x.raw = scale->x.raw;
  out->up.y.raw = scale->y.raw;
  out->forward.z.raw = scale->z.raw;
  Guest::Function* rotations[3] = {sub_820A6818, sub_820A68E8, sub_820A3088};  // Matrix::RotateX, Y, Z
  const guest::f32_be* angle[3] = {&angles->x, &angles->y, &angles->z};
  for (int i = 0; i < 3; i++) {
    g.ctx.f1.f64 = double(float(*angle[i]));
    g.Call(rotations[i], rotation);
    g.Call(sub_8209BE70, out_address, out_address, rotation);  // Matrix::Multiply
  }
  out->position.x.raw = position->x.raw;
  out->position.y.raw = position->y.raw;
  out->position.z.raw = position->z.raw;
}

void DrawShapes(Guest& g, Accessory* accessory, uint32_t view_projection, uint32_t world,
                uint32_t view_projection_2, uint32_t world_2, uint32_t second_sort_key_0,
                uint32_t second_sort_key_1, int32_t shape);

// Accessory::Draw
void DrawAccessory(Guest& g, Accessory* accessory, uint32_t pass) {
  constexpr uint32_t kPassViewProjection = 144;
  AccessorySkeleton* skeleton = &accessory->skeleton;
  g.Call(sub_82095138, &skeleton->member_216);  // Job::Wait
  guest::StackFrame frame(g.ctx, 176);
  game::Matrix* world = At<game::Matrix>(frame.Local(80));
  world->right.w = 1.0f;
  world->up.w = 1.0f;
  world->forward.w = 1.0f;
  world->position.w = 1.0f;
  FromScaleRotationTranslation(g, frame.Local(80), &accessory->rotation, &accessory->position,
                               &accessory->scale);
  if ((accessory->unknown_1044 & 1) == 0) {
    return;
  }
  BindSkin(g, accessory, skeleton->matrices, skeleton->node_file.unknown_28,
           uint32_t(skeleton->node_file.file->node_count));
  DrawShapes(g, accessory, pass + kPassViewProjection, frame.Local(80), 0, 0, 0, 0, -1);
}

void UpdateSkeleton(Guest& g, AccessorySkeleton* skeleton);

// AccessorySkeleton::Step: queues AccessorySkeleton::Update, or runs it at once when `queue` is 0.
void StepSkeleton(Guest& g, AccessorySkeleton* skeleton, uint32_t queue) {
  constexpr uint32_t kQueueAddSlot = 1;
  constexpr uint32_t kUpdate = 0x820F04A8;  // AccessorySkeleton::Update
  skeleton->unknown_224 = 0;
  skeleton->unknown_228 = 0;
  skeleton->unknown_232 = 0;
  skeleton->unknown_233 = 1;
  skeleton->job_queued = 0;
  // The original copies a word of its frame it never set; it's read only
  // while the job is queued, which sets it.
  skeleton->job_queue = 0;
  skeleton->job_object = guest::AddressOf(skeleton);
  skeleton->job_function = kUpdate;
  skeleton->job_adjustment = 0;
  if (queue != 0) {
    g.CallVirtual(At<void>(queue), kQueueAddSlot, guest::AddressOf(&skeleton->member_216), 1u);
  } else {
    UpdateSkeleton(g, skeleton);
  }
}

// AccessorySkeleton::AccessorySkeleton
void ConstructSkeleton(Guest& g, AccessorySkeleton* skeleton) {
  constexpr uint32_t kJobVtable = 0x82002820;
  constexpr uint32_t kJobBaseVtable = 0x82000AB8;
  constexpr uint32_t kJobVtable2 = 0x82002818;
  constexpr uint32_t kJobDelegateVtable = 0x82000BAC;
  guest::StackFrame frame(g.ctx, 224);
  g.Call(sub_8257F918, skeleton);  // SkeletonBase::SkeletonBase
  skeleton->vtable_176 = kEmptyVtable;
  skeleton->vtable = AccessorySkeleton::kVtable;
  skeleton->vtable_176 = AccessorySkeleton::kVtable176;
  g.Call(sub_820F0AE0, &skeleton->file);  // AccessoryFile::AccessoryFile
  skeleton->member_220 = kJobBaseVtable;
  skeleton->unknown_233 = 1;
  skeleton->member_216 = kJobVtable;
  skeleton->member_220 = kJobVtable2;
  skeleton->unknown_224 = 0;
  skeleton->unknown_228 = 0;
  skeleton->unknown_232 = 0;
  skeleton->job_queued = 0;
  skeleton->job_function = 0;
  skeleton->job_adjustment = 0;
  skeleton->member_240 = kJobDelegateVtable;
  skeleton->job_object = 0;
  for (game::Matrix* m : {&skeleton->anchor_matrix, &skeleton->start_matrix}) {
    m->right.w = 1.0f;
    m->up.w = 1.0f;
    m->forward.w = 1.0f;
    m->position.w = 1.0f;
  }
  skeleton->unknown_416.w = 1.0f;
  skeleton->swing.w = 1.0f;
  skeleton->unknown_264 = 1;
  skeleton->angle = 0.0f;
  skeleton->angle_speed = 0.0f;
  skeleton->set_up = 0;
  skeleton->anchor_node = 0;
  game::Matrix* identity = At<game::Matrix>(frame.Local(96));
  for (game::Matrix* m : {&skeleton->anchor_matrix, &skeleton->start_matrix}) {
    SetPoint(identity->right, 1.0f, 0.0f, 0.0f, 0.0f);
    SetPoint(identity->up, 0.0f, 1.0f, 0.0f, 0.0f);
    SetPoint(identity->forward, 0.0f, 0.0f, 1.0f, 0.0f);
    SetPoint(identity->position, 0.0f, 0.0f, 0.0f, 1.0f);
    g.Call(sub_8258CB90, m, identity, 64u);  // memcpy (wrapped)
  }
  SetPoint(skeleton->unknown_416, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(skeleton->swing, 0.0f, 0.0f, 0.0f, 1.0f);
}

// --- The skeleton's pose and swing ---

// The generated code runs scalar float math with flush-to-zero off and the
// vector unit's with it on; ours does the same before each part.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }
void VectorFloats(Guest& g) { g.ctx.fpscr.enableFlushMode(); }

// Fused steps as the game's fmadds and fmsubs (rounded once, to float).
float MultiplyAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MultiplySubtract(float a, float b, float c) {
  return float(std::fma(double(a), double(b), -double(c)));
}

constexpr float kInverseTwoPi = std::bit_cast<float>(0x3E22F983u);  // 0x82001F7C
constexpr float kTwoPi = std::bit_cast<float>(0x40C90FDBu);         // 0x82001F80
constexpr uint32_t kPiBits = 0x40490FDB;

// fctiwz as the recompiled code does it: NaN and values below the range
// give INT_MIN, values from INT_MAX up INT_MAX, else truncation.
int32_t TruncateToInt32(double value) {
  if (std::isnan(value)) {
    return INT32_MIN;
  }
  if (value >= double(INT32_MAX)) {
    return INT32_MAX;
  }
  if (value <= double(INT32_MIN) - 1.0) {
    return INT32_MIN;
  }
  return int32_t(value);
}

// An angle brought into [-pi, pi] as the game does it.
float WrapAngle(float angle) {
  const float half_turn = std::bit_cast<float>((std::bit_cast<uint32_t>(angle) & 0x80000000u) | kPiBits);
  const float shifted = half_turn + angle;
  const float turns = shifted * kInverseTwoPi;
  const float whole = float(double(int64_t(TruncateToInt32(double(turns)))));
  return -MultiplySubtract(whole, kTwoPi, angle);
}

const game::Matrix kIdentity{{1.0f, 0.0f, 0.0f, 0.0f},
                             {0.0f, 1.0f, 0.0f, 0.0f},
                             {0.0f, 0.0f, 1.0f, 0.0f},
                             {0.0f, 0.0f, 0.0f, 1.0f}};

game::NodeFile* NodeFileOf(AccessorySkeleton* skeleton) { return skeleton->node_file.file; }
game::NodeRecord* NodeOf(AccessorySkeleton* skeleton, uint32_t index) {
  return guest::Element<game::NodeRecord>(skeleton->node_file.nodes.address, index);
}
game::Matrix* MatrixOf(AccessorySkeleton* skeleton, uint32_t index) {
  return guest::Element<game::Matrix>(skeleton->matrices, index);
}

void MultiplyInto(Guest& g, game::Matrix* matrix, game::Matrix* by) {
  g.Call(sub_8209BE70, matrix, matrix, by);  // Matrix::Multiply
}

// `angle(k)` is read only when its turn comes.
template <typename Angle>
void PoseMatrix(Guest& g, game::Matrix* matrix, game::Matrix* rotation, Angle angle,
                game::Matrix* by, const Vector& translation) {
  *matrix = kIdentity;
  g.ctx.f1.f64 = double(angle(0));
  g.Call(sub_820A6818, rotation);  // Matrix::RotateX
  MultiplyInto(g, matrix, rotation);
  g.ctx.f1.f64 = double(angle(1));
  g.Call(sub_820A68E8, rotation);  // Matrix::RotateY
  MultiplyInto(g, matrix, rotation);
  g.ctx.f1.f64 = double(angle(2));
  g.Call(sub_820A3088, rotation);  // Matrix::RotateZ
  MultiplyInto(g, matrix, rotation);
  MultiplyInto(g, matrix, by);
  matrix->position.x = translation.x;
  matrix->position.y = translation.y;
  matrix->position.z = translation.z;
}

// AccessorySkeleton::Reset (sub_820EF9B0)
void ResetSkeleton(Guest& g, AccessorySkeleton* skeleton) {
  for (int32_t i = 0; i < NodeFileOf(skeleton)->node_count; i++) {
    const game::NodeFileView& view = skeleton->node_file;
    game::NodeState* state = guest::Element<game::NodeState>(skeleton->node_states.address, i);
    state->translation = *guest::Element<Vector>(view.translations, i);
    state->angles = *guest::Element<Vector>(view.angles, i);
    state->scale = *guest::Element<Vector>(view.scales, i);
    const game::NodeRecord* node = NodeOf(skeleton, i);
    if ((node->kind & game::NodeRecord::kRestExtra) != 0) {
      state->extra = node->extra;
    }
  }
  skeleton->angle = 0.0f;
  skeleton->angle_speed = 0.0f;
  guest::StackFrame frame(g.ctx, 192);
  game::Matrix* identity = At<game::Matrix>(frame.Local(80));
  *identity = kIdentity;
  g.Call(sub_8258CB90, &skeleton->anchor_matrix, identity, 64u);  // memcpy (wrapped)
  g.Call(sub_8258CB90, &skeleton->start_matrix, identity, 64u);
  SetPoint(skeleton->unknown_416, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(skeleton->swing, 0.0f, 0.0f, 0.0f, 1.0f);
  skeleton->steps = 0;
}

// AccessorySkeleton::NodeMatrices (sub_82580398)
void NodeMatrices(Guest& g, AccessorySkeleton* skeleton) {
  guest::StackFrame frame(g.ctx, 368);
  game::Matrix* rotation = At<game::Matrix>(frame.Local(208));
  const uint32_t states = skeleton->node_states.address;
  const uint32_t matrices = skeleton->matrices;
  const uint32_t file_matrices = skeleton->node_file.matrices;
  for (int32_t i = 0; i < NodeFileOf(skeleton)->node_count; i++) {
    if (NodeOf(skeleton, i)->kind > game::NodeRecord::kLastPlainKind) {
      continue;
    }
    game::NodeState* state = guest::Element<game::NodeState>(states, i);
    ScalarFloats(g);
    const float wrapped[3] = {WrapAngle(state->angles.x), WrapAngle(state->angles.y),
                              WrapAngle(state->angles.z)};
    state->angles.x = wrapped[0];
    state->angles.y = wrapped[1];
    state->angles.z = wrapped[2];
    PoseMatrix(g, guest::Element<game::Matrix>(matrices, i), rotation,
               [&](int k) { return wrapped[k]; }, guest::Element<game::Matrix>(file_matrices, i),
               state->translation);
  }
}

// AccessorySkeleton::BoneMatrices (sub_825805F0)
void BoneMatrices(Guest& g, AccessorySkeleton* skeleton) {
  guest::StackFrame frame(g.ctx, 256);
  game::Matrix* rotation = At<game::Matrix>(frame.Local(144));
  const uint32_t first_bone = NodeFileOf(skeleton)->first_bone;
  const uint32_t bone_states = skeleton->bone_states.address;
  for (int32_t i = 0; i < NodeFileOf(skeleton)->bone_count; i++) {
    if ((NodeOf(skeleton, NodeFileOf(skeleton)->first_bone + i)->kind & game::NodeRecord::kBone) == 0) {
      continue;
    }
    game::NodeState* state = guest::Element<game::NodeState>(bone_states, i);
    const f32_be* angles = &state->angles.x;
    PoseMatrix(g, MatrixOf(skeleton, first_bone + i), rotation,
               [&](int k) { return float(*guest::Element<f32_be>(guest::AddressOf(angles), k)); },
               guest::Element<game::Matrix>(skeleton->node_file.matrices, first_bone + i),
               state->translation);
  }
}

// The C runtime's atan2 and pow, still recompiled.
float CallMath(Guest& g, Guest::Function* function, double x, double y) {
  g.ctx.f1.f64 = x;
  g.ctx.f2.f64 = y;
  g.Call(function);
  ScalarFloats(g);
  return float(g.ctx.f1.f64);
}

// The swing's constants.
constexpr float kQuarterTurn = std::bit_cast<float>(0x3FC90FDBu);    // 0x82001F8C
constexpr double kPowBase = std::bit_cast<double>(0x3FF4CCCCC0000000ull);  // 0x820066F8, 1.3f
constexpr float kStepScale = std::bit_cast<float>(0x3FA66666u);      // 0x820029D0, 1.3
constexpr float kSwingBlend = 0.5f;                                   // 0x82001BDC
constexpr float kAngleScale = std::bit_cast<float>(0x3F4CCCCDu);     // 0x82001068, 0.8
constexpr float kRiseGain = std::bit_cast<float>(0x3F19999Au);       // 0x820029EC, 0.6
constexpr float kFallGain = std::bit_cast<float>(0x3F99999Au);       // 0x820029AC, 1.2
constexpr float kSpeedScale = std::bit_cast<float>(0x3F2CCCCCu);     // 0x820066F0, 0.675
constexpr float kDamping = std::bit_cast<float>(0x3F666666u);        // 0x82002A04, 0.9
constexpr float kBoneDrop = std::bit_cast<float>(0x3E4CCCCDu);       // 0x820021C8, 0.2
constexpr float kVelocityStep = std::bit_cast<float>(0x3D99999Au);   // 0x82008768, 0.075
constexpr float kPull = 3.0f;                                         // 0x820021A4

// AccessorySkeleton::SwingNode (sub_820EFBF0): a damped point kept within its length of the parent.
void SwingNode(Guest& g, AccessorySkeleton* skeleton, int32_t bone, const Vector& swing) {
  const uint32_t node_index = NodeFileOf(skeleton)->first_bone + uint32_t(bone);
  game::NodeRecord* node = NodeOf(skeleton, node_index);
  if ((node->kind & game::NodeRecord::kSwings) == 0 || node->parent == -1) {
    return;
  }
  game::BoneMatrix* point = guest::Element<game::BoneMatrix>(skeleton->bone_matrices.address, bone);
  game::Matrix* matrix = MatrixOf(skeleton, NodeFileOf(skeleton)->first_bone + uint32_t(bone));
  g.Call(sub_820A0E18, matrix, MatrixOf(skeleton, uint32_t(node->parent)));  // Matrix::Copy
  ScalarFloats(g);
  Vector& position = point->position;
  Vector& velocity = point->velocity;
  if (skeleton->steps == 0 || skeleton->unknown_264 == 0) {
    position.y = matrix->position.y - node->length;
    position.x = matrix->position.x;
    position.w = 1.0f;
    position.z = matrix->position.z;
    SetPoint(velocity, 0.0f, 0.0f, 0.0f, 1.0f);
    matrix->position.y = position.y;
    return;
  }
  if (point->swinging == 1) {
    position.x = position.x - swing.x;
    position.y = position.y - swing.y;
    position.z = position.z - swing.z;
    position.y = position.y - kBoneDrop;
  } else {
    point->swinging = 1;
  }
  const float vx = velocity.x, vy = velocity.y, vz = velocity.z;
  const float x = MultiplyAdd(vx, kVelocityStep, position.x);
  position.x = x;
  const float y = MultiplyAdd(vy, kVelocityStep, position.y);
  position.y = y;
  const float z = MultiplyAdd(vz, kVelocityStep, position.z);
  position.z = z;

  float dx = matrix->position.x - x;
  float dy = matrix->position.y - y;
  float dz = matrix->position.z - z;
  const float length = node->length;
  const float distance = std::sqrt(MultiplyAdd(dx, dx, MultiplyAdd(dz, dz, dy * dy)));
  if (!(length > distance)) {
    const float scale = length / distance;
    dx = dx * scale;
    dy = dy * scale;
    dz = dz * scale;
    position.x = matrix->position.x - dx;
    position.y = matrix->position.y - dy;
    position.z = matrix->position.z - dz;
  }
  const float pull_x = dx * kPull;
  const float pull_y = (dy - node->length) * kPull;
  const float pull_z = dz * kPull;
  velocity.x = vx + pull_x;
  velocity.y = vy + pull_y;
  velocity.z = vz + pull_z;
  velocity.x = velocity.x * kDamping;
  velocity.y = velocity.y * kDamping;
  velocity.z = velocity.z * kDamping;
  matrix->position.x = position.x;
  matrix->position.y = position.y;
  matrix->position.z = position.z;
}

// AccessorySkeleton::Swing (sub_820EFFA0)
void SwingSkeleton(Guest& g, AccessorySkeleton* skeleton) {
  ScalarFloats(g);
  const Vector& anchor = skeleton->anchor_matrix.position;
  const Vector& start = skeleton->start_matrix.position;
  const float moved_x = (anchor.x - start.x) - skeleton->unknown_416.x;
  const float moved_y = (anchor.y - start.y) - skeleton->unknown_416.y;
  const float moved_z = (anchor.z - start.z) - skeleton->unknown_416.z;
  // The game's max calls pow twice; a NaN gives 1.
  float rise = CallMath(g, sub_8258E778, kPowBase, double(moved_y));  // pow
  if (rise > 1.0f) {
    rise = CallMath(g, sub_8258E778, kPowBase, double(moved_y));
  } else {
    rise = 1.0f;
  }
  const float push = rise * kStepScale;
  const float step_x = moved_x * push;
  const float step_y = moved_y * push;
  const float step_z = moved_z * push;
  const float sum_x = skeleton->swing.x + step_x;
  const float sum_y = skeleton->swing.y + step_y;
  const float sum_z = skeleton->swing.z + step_z;
  const float swing_x = sum_x * kSwingBlend;
  const float swing_y = sum_y * kSwingBlend;
  const float swing_z = sum_z * kSwingBlend;
  SetPoint(skeleton->swing, swing_x, swing_y, swing_z, 1.0f);
  const Vector swing = skeleton->swing;
  for (int32_t i = 0; i < NodeFileOf(skeleton)->bone_count; i++) {
    SwingNode(g, skeleton, i, swing);
  }

  if (skeleton->steps != 0 && skeleton->unknown_264 != 0) {
    ScalarFloats(g);
    const float sign = swing_x < 0.0f ? -1.0f : 1.0f;
    const float length =
        std::sqrt(MultiplyAdd(swing_x, swing_x, MultiplyAdd(swing_z, swing_z, swing_y * swing_y)));
    const float drive = length * sign * kAngleScale;
    const float gain = swing_y < 0.0f ? kFallGain : kRiseGain;
    const float angle = skeleton->angle;
    const float speed = MultiplySubtract(gain, drive, angle) + skeleton->angle_speed;
    skeleton->angle_speed = speed;
    skeleton->angle = MultiplyAdd(angle, kDamping, speed * kSpeedScale);
    SetPoint(skeleton->unknown_416, anchor.x - start.x, anchor.y - start.y, anchor.z - start.z, 1.0f);
    g.Call(sub_820A0E18, &skeleton->start_matrix, &skeleton->anchor_matrix);  // Matrix::Copy
  }
  g.Call(sub_8257FBD8, skeleton);
  g.Call(sub_82580D60, skeleton);
  skeleton->steps = 1;
}

// AccessorySkeleton::Update (sub_820F04A8)
void UpdateSkeleton(Guest& g, AccessorySkeleton* skeleton) {
  if (NodeFileOf(skeleton)->node_count > 0) {
    NodeMatrices(g, skeleton);
  }
  if (NodeFileOf(skeleton)->bone_count > 0) {
    for (int32_t i = 0; i < NodeFileOf(skeleton)->bone_count; i++) {
      const uint32_t node_index = NodeFileOf(skeleton)->first_bone + uint32_t(i);
      if ((NodeOf(skeleton, node_index)->kind & game::NodeRecord::kBone) == 0) {
        continue;
      }
      game::NodeState* state =
          guest::Element<game::NodeState>(skeleton->node_states.address, node_index);
      state->angles.y = kQuarterTurn;
      const float heading = CallMath(g, sub_8258E010, double(float(skeleton->anchor_matrix.forward.x)),
                                     double(float(skeleton->anchor_matrix.forward.z)));  // atan2
      state->angles.y = heading + state->angles.y;
      state->angles.y = skeleton->angle + state->angles.y;
    }
    BoneMatrices(g, skeleton);
  }
  if (NodeFileOf(skeleton)->node_count > 0) {
    // The skeleton's first 176 bytes are a game::Skeleton.
    game::SkeletonUpdateNodeMatrices(g, reinterpret_cast<game::Skeleton*>(skeleton));
  }
  if (NodeFileOf(skeleton)->bone_count > 0) {
    SwingSkeleton(g, skeleton);
  }
}

// --- The skin's matrices and the draws ---

// The skin matrices' pool: one block per frame, picked by `index`.
struct SkinMatrixPool {
  u32_be index;
  u32_be used[2];
  u32_be blocks[2];
  u32_be limit;
};
GUEST_SIZE(SkinMatrixPool, 24);
constexpr uint32_t kSkinMatrixPool = 0x8296DBE0;
constexpr uint32_t kSkinMatrixLock = 0x8296DD90;
constexpr uint32_t kSkinPoolFullMessage = 0x82068D9C;

// SkinMatrices::Allocate (sub_8256F630)
uint32_t AllocateSkinMatrices(Guest& g, uint32_t count) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t lock = frame.Local(80);
  g.Call(sub_82574180, lock, kSkinMatrixLock);  // ScopedLock::ScopedLock
  SkinMatrixPool* pool = At<SkinMatrixPool>(kSkinMatrixPool);
  const uint32_t index = pool->index;
  const uint32_t used = *guest::Element<u32_be>(guest::AddressOf(pool->used), index);
  const uint32_t new_used = used + count;
  if (new_used >= pool->limit) {
    g.Call(sub_82586A00, kSkinPoolFullMessage);  // The error print
    g.Call(sub_825741B8, lock);  // ScopedLock::~ScopedLock
    return 0;
  }
  const uint32_t block = *guest::Element<u32_be>(guest::AddressOf(pool->blocks), index);
  *guest::Element<u32_be>(guest::AddressOf(pool->used), index) = new_used;
  g.Call(sub_825741B8, lock);
  return block + used * uint32_t(sizeof(game::Matrix));
}

// A matrix's row as the vector unit holds it (lane 0 the w, lane 3 the x).
simde__m128 Lanes(float x, float y, float z, float w) { return simde_mm_set_ps(x, y, z, w); }
simde__m128 Lanes(const Vector& v) { return Lanes(v.x, v.y, v.z, v.w); }

// vmsum4fp128's sum, as the game reads it: its element 0 (lane 3). The
// hardware's dot can leave a different NaN in lanes 0 and 1 than in 2 and 3
// (an inf - inf beside a NaN), so the lane matters.
float Dot4(simde__m128 a, simde__m128 b) {
  const simde__m128 sum = simde_mm_dp_ps(a, b, 0xFF);
  return simde_mm_cvtss_f32(simde_mm_shuffle_ps(sum, sum, 0xFF));
}

// The skin's matrices (sub_82570698). When the pool is full the game writes them
// at guest address 0; ours writes nothing (it doesn't fill in play).
uint32_t SkinMatrices(Guest& g, uint32_t matrices, uint32_t bones, int32_t count) {
  const uint32_t out = AllocateSkinMatrices(g, uint32_t(count));
  if (out == 0) {
    return 0;
  }
  VectorFloats(g);
  for (int32_t i = 0; i < count; i++) {
    const game::Matrix* a = guest::Element<game::Matrix>(matrices, uint32_t(i));
    const game::Matrix* b = guest::Element<game::Matrix>(bones, uint32_t(i));
    game::Matrix* result = guest::Element<game::Matrix>(out, uint32_t(i));
    const Vector* a_rows[4] = {&a->right, &a->up, &a->forward, &a->position};
    const Vector* b_rows[4] = {&b->right, &b->up, &b->forward, &b->position};
    const f32_be Vector::* components[4] = {&Vector::x, &Vector::y, &Vector::z, &Vector::w};
    float dots[4][4];  // [column][row]
    for (int c = 0; c < 4; c++) {
      const f32_be Vector::* k = components[c];
      const simde__m128 column = Lanes(a_rows[0]->*k, a_rows[1]->*k, a_rows[2]->*k, a_rows[3]->*k);
      for (int r = 0; r < 4; r++) {
        dots[c][r] = Dot4(Lanes(*b_rows[r]), column);
      }
    }
    Vector* rows[4] = {&result->right, &result->up, &result->forward, &result->position};
    for (int c = 0; c < 4; c++) {
      SetPoint(*rows[c], dots[c][0], dots[c][1], dots[c][2], dots[c][3]);
    }
  }
  return out;
}

// The two material groups' draw sort keys.
constexpr uint32_t kSortKeys[2] = {0x8296DD6C, 0x8296DD60};
constexpr uint32_t kMaxSortKey = 680;
constexpr uint32_t kRenderer = 0x8296DD7C;  // [it] the renderer the draws are handed to
constexpr uint32_t kRendererDrawSlot = 4;

void HandToRenderer(Guest& g, uint32_t entry, uint32_t sort_key, float depth) {
  g.ctx.f1.f64 = double(depth);
  g.CallVirtual(At<void>(*At<u32_be>(kRenderer)), kRendererDrawSlot, entry, sort_key);
}

// Accessory::DrawShape (sub_820EF610)
void DrawShape(Guest& g, Accessory* accessory, uint32_t shape, uint32_t object,
               uint32_t world_constants, uint32_t object_2, uint32_t second_view,
               uint32_t second_sort_key_0, uint32_t second_sort_key_1, float depth) {
  game::Model* model = &accessory->model.model;
  const uint32_t offset = model->MeshAt(shape)->sort_offset;
  uint32_t saved[2];
  for (int group = 0; group < 2; group++) {
    saved[group] = *At<u32_be>(kSortKeys[group]);
  }
  for (int group = 0; group < 2; group++) {
    *At<u32_be>(kSortKeys[group]) = std::min(offset + saved[group], kMaxSortKey);
  }
  for (int group = 0; group < 2; group++) {
    if (int32_t(game::MaterialCount(model, shape, group)) <= 0) {
      continue;
    }
    const uint32_t sort_key = *At<u32_be>(kSortKeys[group]);
    const uint32_t record = game::ModelRecordShape(g, model, shape, group, 1, 0, 0);
    ScalarFloats(g);
    HandToRenderer(g, RecordEntry(g, object, world_constants, record), sort_key,
                   group == 0 ? -depth : depth);
    if (second_view == 0) {
      continue;
    }
    // Group 0's second record leaves the shaders out (Model::RecordShapeKeep,
    // sub_8257BA38).
    const uint32_t record_2 = group == 0 ? g.Call(sub_8257BA38, model, shape, 0u, 0u, 0u, 0u)
                                         : game::ModelRecordShape(g, model, shape, group, 0, 0, 0);
    HandToRenderer(g, RecordEntry(g, object_2, world_constants, record_2),
                   group == 0 ? second_sort_key_0 : second_sort_key_1, 0.0f);
  }
  for (int group = 0; group < 2; group++) {
    *At<u32_be>(kSortKeys[group]) = saved[group];
  }
}

// Accessory::DrawShapes (sub_820EF838). sub_8257ACD0 is Recorder::RecordObject (wrapped).
void DrawShapes(Guest& g, Accessory* accessory, uint32_t view_projection, uint32_t world,
                uint32_t view_projection_2, uint32_t world_2, uint32_t second_sort_key_0,
                uint32_t second_sort_key_1, int32_t shape) {
  const uint32_t object = g.Call(sub_8257ACD0, accessory, view_projection, world);
  const uint32_t world_constants = g.Call(sub_8257AD90, accessory, world);
  uint32_t object_2 = 0;
  if (view_projection_2 != 0) {
    object_2 = g.Call(sub_8257ACD0, accessory, view_projection_2, world_2);
  }
  int32_t first = shape;
  int32_t end = 1;
  if (shape == -1) {
    first = 0;
    end = int32_t(accessory->model.model.shape_count);
  }
  for (int32_t i = first; i < end; i++) {
    const float depth = *At<f32_be>(object + 72);  // The object's view depth.
    DrawShape(g, accessory, uint32_t(i), object, world_constants, object_2, view_projection_2,
              second_sort_key_0, second_sort_key_1, depth);
  }
}

}  // namespace

#define SBX_ACCESSORIES_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// --- AccessoryFile ---

// AccessoryFile::AccessoryFile
extern "C" REX_FUNC(sub_820F0AE0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0AE0)
  AccessoryFile* file = At<AccessoryFile>(ctx.r3.u32);
  file->vtable = AccessoryFile::kVtable;
  ClearFile(file);
}

// AccessoryFile::~AccessoryFile
extern "C" REX_FUNC(sub_820F0C48) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0C48)
  AccessoryFile* file = At<AccessoryFile>(ctx.r3.u32);
  file->vtable = AccessoryFile::kVtable;
  g.Call(sub_820F0BC0, file);  // AccessoryFile::Reset
  file->vtable = kEmptyVtable;
}

// AccessoryFile::SetData
extern "C" REX_FUNC(sub_820F0A80) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0A80)
  AccessoryFile* file = At<AccessoryFile>(ctx.r3.u32);
  file->data = ctx.r4.u32;
  file->owns_data = ctx.r5.u32;
  file->size = 0;
  file->asset = -1;
  file->serial = -1;
  file->state = AccessoryFile::kLoaded;
  file->callback = 0;
  file->context = 0;
}

// AccessoryFile::Load
extern "C" REX_FUNC(sub_820F0B20) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0B20)
  LoadFile(g, At<AccessoryFile>(ctx.r3.u32), int32_t(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32,
           ctx.r7.u32);
}

// AccessoryFile::OnArchiveDone: the archive's callback. r3 to r5 pass through to the file's.
extern "C" REX_FUNC(sub_820F0AB0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0AB0)
  AccessoryFile* file = At<AccessoryFile>(ctx.r6.u32);
  if (int32_t(ctx.r3.u32) != file->serial) {
    return;
  }
  file->state = AccessoryFile::kLoaded;
  if (file->callback == 0) {
    return;
  }
  ctx.r6.u64 = file->context;
  g.CallAddress(file->callback);
}

// AccessoryFile::FreeData
extern "C" REX_FUNC(sub_820F0760) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0760)
  FreeData(g, *At<u32_be>(ctx.r3.u32));
}

// AccessoryFile::Reset. sub_8209DC40 is Archive::Cancel.
extern "C" REX_FUNC(sub_820F0BC0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0BC0)
  AccessoryFile* file = At<AccessoryFile>(ctx.r3.u32);
  if (file->owns_data != 0) {
    if (file->state == AccessoryFile::kLoading) {
      g.Call(sub_8209DC40, file->serial);
    } else if (file->state == AccessoryFile::kLoaded) {
      FreeData(g, file->data);
    }
  }
  ClearFile(file);
}

// --- The accessory ---

// Accessory::Accessory
extern "C" REX_FUNC(sub_820EF0C8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF0C8)
  Accessory* accessory = At<Accessory>(ctx.r3.u32);
  g.Call(sub_820CE6E8, &accessory->model);  // PartModel::PartModel
  accessory->model.model.vtable = Accessory::kVtable;
  g.Call(sub_820F0AE0, &accessory->files[0]);  // AccessoryFile::AccessoryFile
  g.Call(sub_820F0AE0, &accessory->files[1]);
  ConstructSkeleton(g, &accessory->skeleton);
  SetPoint(accessory->position, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(accessory->rotation, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(accessory->scale, 1.0f, 1.0f, 1.0f, 1.0f);
  accessory->unknown_1044 = 1;
  accessory->unknown_1040 = 0;
  accessory->unknown_1048 = 0;
  ctx.r3.u64 = guest::AddressOf(accessory);
}

// Accessory::~Accessory
extern "C" REX_FUNC(sub_820EF180) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF180)
  Accessory* accessory = At<Accessory>(ctx.r3.u32);
  accessory->model.model.vtable = Accessory::kVtable;
  g.Call(sub_820EFE58, &accessory->skeleton);  // AccessorySkeleton::~AccessorySkeleton
  g.Call(sub_820F0C48, &accessory->files[1]);  // AccessoryFile::~AccessoryFile
  g.Call(sub_820F0C48, &accessory->files[0]);
  g.Call(sub_820CE750, &accessory->model);  // PartModel::~PartModel
}

// AccessorySkeleton::~AccessorySkeleton. sub_82580088 is the base's destructor.
extern "C" REX_FUNC(sub_820EFE58) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFE58)
  AccessorySkeleton* skeleton = At<AccessorySkeleton>(ctx.r3.u32);
  skeleton->vtable = AccessorySkeleton::kVtable;
  skeleton->vtable_176 = AccessorySkeleton::kVtable176;
  skeleton->member_240 = 0x82000AC0;
  skeleton->member_220 = 0x82000AB8;
  skeleton->member_216 = 0x82000EB0;
  g.Call(sub_820F0C48, &skeleton->file);  // AccessoryFile::~AccessoryFile
  skeleton->vtable_176 = kEmptyVtable;
  g.Call(sub_82580088, skeleton);
}

// --- The set ---

// AccessoriesBase::AccessoriesBase
extern "C" REX_FUNC(sub_820F0648) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0648)
  Accessories* set = At<Accessories>(ctx.r3.u32);
  set->vtable = Accessories::kBaseVtable;
  for (auto& entry : set->entries) {
    entry = nullptr;
  }
}

// AccessoriesBase::~AccessoriesBase
extern "C" REX_FUNC(sub_820F09E8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F09E8)
  Accessories* set = At<Accessories>(ctx.r3.u32);
  set->vtable = Accessories::kBaseVtable;
  g.Call(sub_820F0968, set);  // Accessories::ReleaseAll
  set->vtable = kEmptyVtable;
}

// Accessories::Accessories
extern "C" REX_FUNC(sub_820F0CF0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0CF0)
  ConstructSet(At<Accessories>(ctx.r3.u32));
}

// Accessories::New
extern "C" REX_FUNC(sub_820F0DD8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0DD8)
  const uint32_t set = AllocPages(g, sizeof(Accessories));
  if (set != 0) {
    ConstructSet(At<Accessories>(set));
  }
  ctx.r3.u64 = set;
}

// Accessories::Create
extern "C" REX_FUNC(sub_820F0EC8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0EC8)
  u32_be& slot = *At<u32_be>(kSet);
  if (slot != 0) {
    return;
  }
  const uint32_t set = AllocPages(g, sizeof(Accessories));
  if (set != 0) {
    ConstructSet(At<Accessories>(set));
  }
  ctx.r3.u64 = set;
  slot = set;
}

// Accessories::SetScale
extern "C" REX_FUNC(sub_820F0D90) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0D90)
  Accessories* set = At<Accessories>(ctx.r3.u32);
  const Vector& scale = *At<Vector>(ctx.r4.u32);
  for (auto& entry : set->entries) {
    if (entry != nullptr) {
      entry->accessory.scale = scale;
    }
  }
  set->scale = scale;
}

// Accessories::Free
extern "C" REX_FUNC(sub_820F0E20) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0E20)
  FreeSet(g, *At<u32_be>(ctx.r3.u32));
}

// Accessories::Destroy: r3 is left as the slot's address, sign-extended as the
// original's lis/addi leave it.
extern "C" REX_FUNC(sub_820F0F08) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0F08)
  ctx.r3.u64 = uint64_t(int64_t(int32_t(kSet)));
  u32_be& slot = *At<u32_be>(kSet);
  if (slot == 0) {
    return;
  }
  FreeSet(g, slot);
}

// Accessories::ReleaseAll
extern "C" REX_FUNC(sub_820F0968) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0968)
  for (auto& entry : At<Accessories>(ctx.r3.u32)->entries) {
    ReleaseEntry(g, entry);
  }
}

// Accessories::Release: r3 is left as the entry's slot unless it's destroyed.
extern "C" REX_FUNC(sub_820F0920) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0920)
  if (ctx.r4.u32 == Accessories::kNone) {
    return;
  }
  ptr<AccessoryEntry>& slot = EntrySlot(At<Accessories>(ctx.r3.u32), ctx.r4.u32);
  ctx.r3.u64 = guest::AddressOf(&slot);
  ReleaseEntry(g, slot);
}

// Accessories::AcquireEntry
extern "C" REX_FUNC(sub_820F0870) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0870)
  Accessory* accessory = AcquireEntry(g, At<Accessories>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = guest::AddressOf(accessory);
}

// Accessories::Acquire
extern "C" REX_FUNC(sub_820F0D48) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0D48)
  Accessories* set = At<Accessories>(ctx.r3.u32);
  Accessory* accessory = AcquireEntry(g, set, ctx.r4.u32, ctx.r5.u32);
  if (accessory != nullptr) {
    accessory->scale = set->scale;
  }
  ctx.r3.u64 = guest::AddressOf(accessory);
}

// --- The entries ---

// AccessoryEntry::New
extern "C" REX_FUNC(sub_820F07B0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F07B0)
  ctx.r3.u64 = NewEntry(g);
}

// AccessoryEntry::Destroy
extern "C" REX_FUNC(sub_820F0818) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0818)
  DestroyEntry(g, *At<u32_be>(ctx.r3.u32));
}

// AccessoryEntry::OnLoaded: the entry file's callback.
extern "C" REX_FUNC(sub_820F06B0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F06B0)
  OnEntryLoaded(g, At<AccessoryEntry>(ctx.r6.u32));
}

// --- The accessory ---

// Accessory::Step
extern "C" REX_FUNC(sub_820EF0C0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF0C0)
  StepSkeleton(g, &At<Accessory>(ctx.r3.u32)->skeleton, ctx.r4.u32);
}

// AccessorySkeleton::Step
extern "C" REX_FUNC(sub_820F05A8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F05A8)
  StepSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32), ctx.r4.u32);
}

// Accessory::Finish
extern "C" REX_FUNC(sub_820EF1D8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF1D8)
  ctx.r3.u64 = FinishAccessory(g, At<Accessory>(ctx.r3.u32), ctx.r4.s32 != 0);
}

// Accessory::SetAnchor
extern "C" REX_FUNC(sub_820EF288) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF288)
  Accessory* accessory = At<Accessory>(ctx.r3.u32);
  const uint32_t matrix = ctx.r4.u32;
  MoveSkeleton(g, &accessory->skeleton, matrix);
  accessory->position = At<game::Matrix>(matrix)->position;
}

// Accessory::BindSkin
extern "C" REX_FUNC(sub_820EF2D8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF2D8)
  BindSkin(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Accessory::RecordEntry
extern "C" REX_FUNC(sub_820EF358) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF358)
  ctx.r3.u64 = RecordEntry(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// AccessorySkeleton::WaitForStep: a tail call; the other registers pass through.
extern "C" REX_FUNC(sub_820EF9A8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF9A8)
  g.Call(sub_82095138, &At<AccessorySkeleton>(ctx.r3.u32)->member_216);  // Job::Wait
}

// AccessorySkeleton::Move
extern "C" REX_FUNC(sub_820EFB78) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFB78)
  MoveSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32), ctx.r4.u32);
}

// AccessorySkeleton::SetUp
extern "C" REX_FUNC(sub_820EFEF0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFEF0)
  ctx.r3.u64 = SetUpSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

// The deleting destructors: r4 bit 0 frees the object.
extern "C" REX_FUNC(sub_820EF5C0) {  // Accessory
  SBX_ACCESSORIES_FALLBACK(sub_820EF5C0)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  g.Call(sub_820EF180, object);  // Accessory::~Accessory
  ctx.r3.u64 = DeleteIf(g, object, flags);
}

extern "C" REX_FUNC(sub_820F0458) {  // AccessorySkeleton
  SBX_ACCESSORIES_FALLBACK(sub_820F0458)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  g.Call(sub_820EFE58, object);  // AccessorySkeleton::~AccessorySkeleton
  ctx.r3.u64 = DeleteIf(g, object, flags);
}

extern "C" REX_FUNC(sub_820EFEE8) {  // AccessorySkeleton, through its +176 base
  SBX_ACCESSORIES_FALLBACK(sub_820EFEE8)
  const uint32_t object = ctx.r3.u32 - 176, flags = ctx.r4.u32;
  g.Call(sub_820EFE58, object);
  ctx.r3.u64 = DeleteIf(g, object, flags);
}

extern "C" REX_FUNC(sub_820F0A30) {  // AccessoriesBase
  SBX_ACCESSORIES_FALLBACK(sub_820F0A30)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  g.Call(sub_820F09E8, object);  // AccessoriesBase::~AccessoriesBase
  ctx.r3.u64 = DeleteIf(g, object, flags);
}

extern "C" REX_FUNC(sub_820F0C90) {  // AccessoryFile
  SBX_ACCESSORIES_FALLBACK(sub_820F0C90)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  g.Call(sub_820F0C48, object);  // AccessoryFile::~AccessoryFile
  ctx.r3.u64 = DeleteIf(g, object, flags);
}

extern "C" REX_FUNC(sub_820F0E70) {  // Accessories
  SBX_ACCESSORIES_FALLBACK(sub_820F0E70)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  At<Accessories>(object)->vtable = Accessories::kVtable;
  g.Call(sub_820F09E8, object);
  ctx.r3.u64 = DeleteIf(g, object, flags);
}

// An empty slot.
extern "C" REX_FUNC(sub_820F0960) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0960)
}

// Accessory::SetTexture
extern "C" REX_FUNC(sub_820EF3D8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF3D8)
  SetAccessoryTexture(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// Matrix::FromScaleRotationTranslation
extern "C" REX_FUNC(sub_820EF4D0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF4D0)
  FromScaleRotationTranslation(g, ctx.r3.u32, At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                               At<Vector>(ctx.r6.u32));
}

// Accessory::Draw
extern "C" REX_FUNC(sub_820EF8F8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF8F8)
  DrawAccessory(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32);
}

// AccessorySkeleton::AccessorySkeleton
extern "C" REX_FUNC(sub_820F0270) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0270)
  AccessorySkeleton* skeleton = At<AccessorySkeleton>(ctx.r3.u32);
  ConstructSkeleton(g, skeleton);
  ctx.r3.u64 = guest::AddressOf(skeleton);
}

// --- The skeleton's pose and swing, the skin and the draws ---

// AccessorySkeleton::Reset, NodeMatrices, BoneMatrices, Swing and Update
extern "C" REX_FUNC(sub_820EF9B0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF9B0)
  ResetSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82580398) {
  SBX_ACCESSORIES_FALLBACK(sub_82580398)
  NodeMatrices(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_825805F0) {
  SBX_ACCESSORIES_FALLBACK(sub_825805F0)
  BoneMatrices(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820EFFA0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFFA0)
  SwingSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820F04A8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F04A8)
  UpdateSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

// AccessorySkeleton::SwingNode
extern "C" REX_FUNC(sub_820EFBF0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFBF0)
  SwingNode(g, At<AccessorySkeleton>(ctx.r3.u32), ctx.r4.s32, *At<Vector>(ctx.r5.u32));
}

// SkinMatrices::Allocate
extern "C" REX_FUNC(sub_8256F630) {
  SBX_ACCESSORIES_FALLBACK(sub_8256F630)
  ctx.r3.u64 = AllocateSkinMatrices(g, ctx.r3.u32);
}

// The skin's matrices
extern "C" REX_FUNC(sub_82570698) {
  SBX_ACCESSORIES_FALLBACK(sub_82570698)
  ctx.r3.u64 = SkinMatrices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32);
}

// Accessory::DrawShapes
extern "C" REX_FUNC(sub_820EF838) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF838)
  DrawShapes(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
             ctx.r8.u32, ctx.r9.u32, ctx.r10.s32);
}

// Accessory::DrawShape: r8 is unused; the last sort key is a stack argument.
extern "C" REX_FUNC(sub_820EF610) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF610)
  const uint32_t second_sort_key_1 = *At<u32_be>(ctx.r1.u32 + 84);
  DrawShape(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
            ctx.r9.u32, ctx.r10.u32, second_sort_key_1, float(ctx.f1.f64));
}
