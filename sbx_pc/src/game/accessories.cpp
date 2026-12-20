// Interior accessories: the set at [0x826B51F0], its entries, skeleton swing,
// skin matrices and draws, and the skeletons' aimed nodes, two-bone chains
// and swing step. Still recompiled: the archive, VirtualAlloc/VirtualFree,
// the skeleton base's construction, the vector library's matrices, atan2 and pow.

#include "game/accessories.h"
#include "base/float_convert.h"
#include "game/app.h"
#include "game/archive.h"
#include "game/c_runtime.h"
#include "game/command_list.h"
#include "game/course_scenery.h"
#include "game/critical_section.h"
#include "game/data_file.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/model_animation.h"
#include "game/vector_unit.h"

#include "base/settings.h"
#include "renderer/buffers.h"
#include "subtick/car_transforms.h"

#include <simde/x86/sse4.1.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>


namespace {
using game::StepSkeleton;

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
  return game::memory::AllocateVirtual(g, 0u, bytes, kAllocType, kPageReadWrite);
}

// AccessoryFile::FreeData (sub_820F0760): r3 is left as the word, as the original leaves it.
void FreeData(Guest& g, u32_be& block) {
  g.ctx.r3.u64 = block;
  if (block == 0) {
    return;
  }
  game::memory::FreeVirtual(g, block, 0u, kMemRelease);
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
  file->size = game::ArchiveAssetSize(asset);
  if (buffer != 0) {
    file->data = buffer;
    file->owns_data = 0;
  } else {
    file->data = AllocPages(g, file->size);
    file->owns_data = 1;
  }
  // OnArchiveDone matches the serial and calls the file's callback.
  game::ArchiveCallbackHold hold;
  const uint32_t serial = game::ArchiveLoad(g, file->asset, file->data, kFileOnArchiveDone,
                                            guest::AddressOf(file), 0u, 0u);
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
  g.CallVirtual(At<Accessories>(slot), guest::kDeletingDestructorSlot, 0);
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
    game::SkeletonSetUp(g, skeleton, skeleton->file.data, 0, 1);
    if (skeleton->node_file.file->node_count > 0) {
      for (int32_t i = 0; i < skeleton->node_file.file->node_count; i++) {
        const uint32_t name = skeleton->node_file.nodes.address + uint32_t(sizeof(game::NodeRecord)) * uint32_t(i);
        if (game::crt::FindString(name, kAnchorNodeName) != 0) {  // strstr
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
    game::ModelLoad(g, &accessory->model.model, accessory->files[0].data, accessory->files[1].data);
    if (release_files) {
      game::AccessoryFileReset(g, &accessory->files[0]);
      game::AccessoryFileReset(g, &accessory->files[1]);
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
  game::MatrixCopy(g, &skeleton->anchor_matrix, At<game::Matrix>(matrix));  // Matrix::Copy
  if (int32_t(skeleton->steps()) == 0) {
    game::MatrixCopy(g, &skeleton->start_matrix, At<game::Matrix>(matrix));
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
      At<ConstantSlot>(game::CommandListTake(g, At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))), 1u));  // CommandList::AllocateSlots
  slot->address = address;
  slot->kind = kind;
  return slot;
}

// Accessory::RecordEntry: kind 3 is a constant block, kind 4 a shape's record.
uint32_t RecordEntry(Guest& g, uint32_t constants, uint32_t constants_2, uint32_t record) {
  game::CommandListOpenChunk(g, At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::OpenChunk
  ConstantSlot* first = NewConstantSlot(g, 3, constants);
  NewConstantSlot(g, 3, constants_2);
  NewConstantSlot(g, 4, record);
  game::CommandListCloseChunk(At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::CloseChunk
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
      game::ModelSkinShape(g, &accessory->model.model, bound, node_count, shape);
    }
  }
}

using game::memory::DeleteIfFlagged;

// AccessoryEntry::New
uint32_t NewEntry(Guest& g) {
  AccessoryEntry* entry = At<AccessoryEntry>(AllocPages(g, 1104));
  if (entry == nullptr) {
    return 0;
  }
  entry->count = 1;
  game::AccessoryFileConstruct(&entry->file);
  game::AccessoryConstruct(g, &entry->accessory);
  return guest::AddressOf(entry);
}

void DestroyEntry(Guest& g, u32_be& slot) {
  AccessoryEntry* entry = At<AccessoryEntry>(slot);
  if (entry == nullptr) {
    return;
  }
  game::AccessoryDestruct(g, &entry->accessory);  // Accessory::~Accessory
  game::AccessoryFileDestruct(g, &entry->file);       // AccessoryFile::~AccessoryFile
  FreeData(g, slot);
}

// AccessoryEntry::OnLoaded: the entry file holds the part model, its XPR and the node file.
void OnEntryLoaded(Guest& g, AccessoryEntry* entry) {
  Accessory* accessory = &entry->accessory;
  const uint32_t data = entry->file.data;
  AccessoryFile* files[3] = {&accessory->files[0], &accessory->files[1], &accessory->skeleton.file};
  for (uint32_t i = 0; i < 3; i++) {
    const uint32_t part = guest::AddressOf(At<game::DataFile>(data)->Entry(i, false));
    game::AccessoryFileSetData(files[i], part, 0);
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
      const int32_t count = int32_t(game::MaterialCount(&accessory->model.model, s, group));
      for (int32_t i = 0; i < count; i++) {
        game::Material* material = game::ModelMaterial(&accessory->model.model, s, i, group);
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
  renderer::Memcpy(g, out_address, rotation, 64u);  // memcpy (wrapped)
  game::Matrix* out = At<game::Matrix>(out_address);
  out->right.x.raw = scale->x.raw;
  out->up.y.raw = scale->y.raw;
  out->forward.z.raw = scale->z.raw;
  void (*rotations[3])(Guest&, game::Matrix*, double) = {
      game::MatrixRotationX, game::MatrixRotationY, game::MatrixRotationZ};  // Matrix::RotateX, Y, Z
  const guest::f32_be* angle[3] = {&angles->x, &angles->y, &angles->z};
  for (int i = 0; i < 3; i++) {
    rotations[i](g, At<game::Matrix>(rotation), double(float(*angle[i])));
    game::MatrixMultiply(g, At<game::Matrix>(out_address), At<game::Matrix>(out_address), At<game::Matrix>(rotation));  // Matrix::Multiply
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
  game::app::WaitForJob(g, At<game::app::PoolJob>(AddressOf(&skeleton->member_216)));  // Job::Wait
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

// AccessorySkeleton::AccessorySkeleton
void ConstructSkeleton(Guest& g, AccessorySkeleton* skeleton) {
  constexpr uint32_t kJobVtable = 0x82002820;
  constexpr uint32_t kJobBaseVtable = 0x82000AB8;
  constexpr uint32_t kJobVtable2 = 0x82002818;
  constexpr uint32_t kJobDelegateVtable = 0x82000BAC;
  guest::StackFrame frame(g.ctx, 224);
  game::SkeletonBaseConstruct(g, skeleton);
  skeleton->vtable_176 = kEmptyVtable;
  skeleton->vtable = AccessorySkeleton::kVtable;
  skeleton->vtable_176 = AccessorySkeleton::kVtable176;
  game::AccessoryFileConstruct(&skeleton->file);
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
    renderer::Memcpy(g, guest::AddressOf(m), guest::AddressOf(identity), 64u);  // memcpy (wrapped)
  }
  SetPoint(skeleton->unknown_416, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(skeleton->swing, 0.0f, 0.0f, 0.0f, 1.0f);
}

// --- The skeleton's pose and swing ---

// The generated code runs scalar float math with flush-to-zero off and the
// vector unit's with it on; ours does the same before each part.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }
void VectorFloats(Guest& g) { g.ctx.fpscr.enableFlushMode(); }

// Fused steps: a * b + c and a * b - c (rounded once, to float).
float MultiplyAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MultiplySubtract(float a, float b, float c) {
  return float(std::fma(double(a), double(b), -double(c)));
}

constexpr float kInverseTwoPi = std::bit_cast<float>(0x3E22F983u);  // 0x82001F7C
constexpr float kTwoPi = std::bit_cast<float>(0x40C90FDBu);         // 0x82001F80
constexpr uint32_t kPiBits = 0x40490FDB;

// An angle brought into [-pi, pi] as the game does it.
float WrapAngle(float angle) {
  const float half_turn = std::bit_cast<float>((std::bit_cast<uint32_t>(angle) & 0x80000000u) | kPiBits);
  const float shifted = half_turn + angle;
  const float turns = shifted * kInverseTwoPi;
  const float whole = float(double(int64_t(base::TruncateToInt32(double(turns)))));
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

// Below, with the other skeleton steps.
void SumBoneNormals(Guest& g, game::SkeletonBase* skeleton);
void AimBonesAlongNormals(Guest& g, game::SkeletonBase* skeleton);

void MultiplyInto(Guest& g, game::Matrix* matrix, game::Matrix* by) {
  game::MatrixMultiply(g, matrix, matrix, by);  // Matrix::Multiply
}

// `angle(k)` is read only when its turn comes.
template <typename Angle>
void PoseMatrix(Guest& g, game::Matrix* matrix, game::Matrix* rotation, Angle angle,
                game::Matrix* by, const Vector& translation) {
  *matrix = kIdentity;
  game::MatrixRotationX(g, rotation, double(angle(0)));  // Matrix::RotateX
  MultiplyInto(g, matrix, rotation);
  game::MatrixRotationY(g, rotation, double(angle(1)));  // Matrix::RotateY
  MultiplyInto(g, matrix, rotation);
  game::MatrixRotationZ(g, rotation, double(angle(2)));  // Matrix::RotateZ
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
  renderer::Memcpy(g, guest::AddressOf(&skeleton->anchor_matrix), guest::AddressOf(identity), 64u);  // memcpy (wrapped)
  renderer::Memcpy(g, guest::AddressOf(&skeleton->start_matrix), guest::AddressOf(identity), 64u);
  SetPoint(skeleton->unknown_416, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(skeleton->swing, 0.0f, 0.0f, 0.0f, 1.0f);
  skeleton->steps() = 0;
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
float CallMath(Guest& g, double (*function)(Guest&, double, double), double x, double y) {
  g.ctx.f1.f64 = x;
  g.ctx.f2.f64 = y;
  g.ctx.f1.f64 = function(g, g.ctx.f1.f64, g.ctx.f2.f64);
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
  game::MatrixCopy(g, matrix, MatrixOf(skeleton, uint32_t(node->parent)));  // Matrix::Copy
  ScalarFloats(g);
  Vector& position = point->position;
  Vector& velocity = point->velocity;
  if (skeleton->steps() == 0 || skeleton->unknown_264 == 0) {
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
  float rise = CallMath(g, game::crt::Pow, kPowBase, double(moved_y));  // pow
  if (rise > 1.0f) {
    rise = CallMath(g, game::crt::Pow, kPowBase, double(moved_y));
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

  if (skeleton->steps() != 0 && skeleton->unknown_264 != 0) {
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
    game::MatrixCopy(g, &skeleton->start_matrix, &skeleton->anchor_matrix);  // Matrix::Copy
  }
  SumBoneNormals(g, skeleton);
  AimBonesAlongNormals(g, skeleton);
  skeleton->steps() = 1;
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
      const float heading = CallMath(g, game::crt::ArcTan2, double(float(skeleton->anchor_matrix.forward.x)),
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
  game::ScopedLockConstruct(g, At<game::ScopedLock>(lock), kSkinMatrixLock);  // ScopedLock::ScopedLock
  SkinMatrixPool* pool = At<SkinMatrixPool>(kSkinMatrixPool);
  const uint32_t index = pool->index;
  const uint32_t used = *guest::Element<u32_be>(guest::AddressOf(pool->used), index);
  const uint32_t new_used = used + count;
  if (new_used >= pool->limit) {
    game::DebugPrintf(g, kSkinPoolFullMessage);  // The error print
    game::ScopedLockDestruct(g, At<game::ScopedLock>(lock));  // ScopedLock::~ScopedLock
    return 0;
  }
  const uint32_t block = *guest::Element<u32_be>(guest::AddressOf(pool->blocks), index);
  *guest::Element<u32_be>(guest::AddressOf(pool->used), index) = new_used;
  game::ScopedLockDestruct(g, At<game::ScopedLock>(lock));
  return block + used * uint32_t(sizeof(game::Matrix));
}

// A matrix's row as the vector unit holds it (lane 0 the w, lane 3 the x).
simde__m128 Lanes(float x, float y, float z, float w) { return simde_mm_set_ps(x, y, z, w); }
simde__m128 Lanes(const Vector& v) { return Lanes(v.x, v.y, v.z, v.w); }

// The dot of all four, as the game reads it: its element 0 (lane 3). The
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
    const uint32_t record_2 = group == 0 ? (game::RecordShapeDepth(g, model, shape, 0, 0,
                                0u))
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
  const uint32_t object = subtick::RecordObject(g, guest::AddressOf(accessory), view_projection,
                                                world);
  const uint32_t world_constants = game::RecordSceneLights(g);
  uint32_t object_2 = 0;
  if (view_projection_2 != 0) {
    object_2 = subtick::RecordObject(g, guest::AddressOf(accessory), view_projection_2, world_2);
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


// --- Skeletons: bone normals, aimed bones, bones kept at their length ---

// a x b as the vector unit does it: a.yzx b.zxy less a.zxy b.yzx.
simde__m128 CrossLanes(simde__m128 a, simde__m128 b) {
  const simde__m128 a_yzx = simde_mm_shuffle_ps(a, a, 0x9C), a_zxy = simde_mm_shuffle_ps(a, a, 0x78);
  const simde__m128 b_yzx = simde_mm_shuffle_ps(b, b, 0x9C), b_zxy = simde_mm_shuffle_ps(b, b, 0x78);
  return game::vu::NegativeMultiplySubtract(a_zxy, b_yzx, simde_mm_mul_ps(a_yzx, b_zxy));
}

game::BoneMatrix* BoneOf(game::SkeletonBase* skeleton, uint32_t index) {
  return At<game::BoneMatrix>(skeleton->bone_matrices.address + index * uint32_t(sizeof(game::BoneMatrix)));
}

game::Matrix* SkeletonMatrix(game::SkeletonBase* skeleton, uint32_t index) {
  return At<game::Matrix>(skeleton->matrices + index * uint32_t(sizeof(game::Matrix)));
}

// sub_8257FBD8: each bone's normal: every face's normal (the cross of its
// first two edges) added to the bones among its four nodes that swing.
void SumBoneNormals(Guest& g, game::SkeletonBase* skeleton) {
  const int32_t bone_count = skeleton->node_file.file->bone_count;
  for (int32_t i = 0; i < bone_count; i++) {
    game::BoneMatrix* bone = BoneOf(skeleton, uint32_t(i));
    ScalarFloats(g);
    bone->normal = Vector{0.0f, 0.0f, 0.0f, 1.0f};
    bone->normal_count = 0;
  }
  uint32_t entry = skeleton->node_file.faces + 16;
  for (int32_t face = 0; face < *At<guest::i32_be>(skeleton->node_file.faces); face++, entry += 16) {
    const u32_be* corners = At<u32_be>(entry);
    const game::Matrix* a = SkeletonMatrix(skeleton, corners[0]);
    const game::Matrix* b = SkeletonMatrix(skeleton, corners[1]);
    const game::Matrix* c = SkeletonMatrix(skeleton, corners[3]);
    ScalarFloats(g);
    const Vector edge_1 = {float(a->position.x) - float(b->position.x),
                           float(a->position.y) - float(b->position.y),
                           float(a->position.z) - float(b->position.z), 1.0f};
    const Vector edge_2 = {float(b->position.x) - float(c->position.x),
                           float(b->position.y) - float(c->position.y),
                           float(b->position.z) - float(c->position.z), 1.0f};
    VectorFloats(g);
    const simde__m128 normal = CrossLanes(game::vu::Load(edge_1), game::vu::Load(edge_2));
    for (int k = 0; k < 4; k++) {
      const game::NodeFile* file = skeleton->node_file.file;
      const uint32_t bone_index = uint32_t(corners[k]) - uint32_t(file->first_bone);
      const uint32_t node_index = uint32_t(file->first_bone) + bone_index;
      const game::NodeRecord* node =
          At<game::NodeRecord>(skeleton->node_file.nodes.address + node_index * uint32_t(sizeof(game::NodeRecord)));
      if ((node->kind & game::NodeRecord::kSwings) == 0) {
        continue;
      }
      game::BoneMatrix* bone = BoneOf(skeleton, bone_index);
      game::vu::Store(bone->normal, game::vu::Add(game::vu::Load(bone->normal), normal));
      bone->normal_count = bone->normal_count + 1;
    }
  }
}

// sub_82580878: `m` the identity turned about x then y so its z axis points
// along `direction`.
void TurnZAxisTo(Guest& g, game::Matrix* m, const Vector* direction) {
  guest::StackFrame frame(g.ctx, 192);
  game::Matrix* turn = At<game::Matrix>(frame.Local(80));
  ScalarFloats(g);
  const float z = direction->z;
  const float across = float(std::sqrt(double(MultiplyAdd(direction->x, direction->x, z * z))));
  const float pitch = -CallMath(g, game::crt::ArcTan2, double(float(direction->y)), double(across));  // atan2
  const float yaw = CallMath(g, game::crt::ArcTan2, double(float(direction->x)), double(z));            // atan2
  *m = kIdentity;
  game::MatrixRotationX(turn, double(pitch));
  game::MatrixMultiply(g, m, m, turn);
  ScalarFloats(g);
  game::MatrixRotationY(turn, double(yaw));
  game::MatrixMultiply(g, m, m, turn);
}

// sub_82580768: `m` the identity turned about y then z so its x axis points
// along `direction`.
void TurnXAxisTo(Guest& g, game::Matrix* m, const Vector* direction) {
  guest::StackFrame frame(g.ctx, 192);
  game::Matrix* turn = At<game::Matrix>(frame.Local(80));
  ScalarFloats(g);
  const float y = direction->y;
  const float across = float(std::sqrt(double(MultiplyAdd(direction->x, direction->x, y * y))));
  const float pitch = -CallMath(g, game::crt::ArcTan2, double(float(direction->z)), double(across));  // atan2
  const float yaw = CallMath(g, game::crt::ArcTan2, double(y), double(float(direction->x)));             // atan2
  *m = kIdentity;
  game::MatrixRotationY(turn, double(pitch));
  game::MatrixMultiply(g, m, m, turn);
  ScalarFloats(g);
  game::MatrixRotationZ(turn, double(yaw));
  game::MatrixMultiply(g, m, m, turn);
}

// sub_82581168: a two-bone chain (lengths[0] then lengths[1]) reaching for
// `target`: `aim` the identity turned so x points at it (TurnXAxisTo); when
// the target is nearer than the two lengths together, the bend from the law
// of cosines as two turns about z: `first` by the first bone's angle,
// `second` by the second's (cosines clamped to -1..1).
void SolveTwoBones(Guest& g, game::Matrix* aim, game::Matrix* first, game::Matrix* second, const Vector* target,
                   const f32_be* lengths) {
  guest::StackFrame frame(g.ctx, 128);
  ScalarFloats(g);
  const float reach = lengths[0] + lengths[1];
  TurnXAxisTo(g, aim, target);
  ScalarFloats(g);
  const float squared = MultiplyAdd(target->z, target->z, MultiplyAdd(target->x, target->x, target->y * target->y));
  const float distance = float(std::sqrt(double(squared)));
  if (!(distance < reach)) {
    return;
  }
  const float a = lengths[0];
  const float b = lengths[1];
  const float aa = a * a;
  const float bb = b * b;
  float cos_first = ((aa - bb) + squared) / ((a * distance) * 2.0f);
  float cos_second = ((bb + aa) - squared) / ((b * a) * 2.0f);
  if (cos_first > 1.0f) {
    cos_first = 1.0f;
  } else if (cos_first < -1.0f) {
    cos_first = -1.0f;
  }
  if (cos_second > 1.0f) {
    cos_second = 1.0f;
  } else if (cos_second < -1.0f) {
    cos_second = -1.0f;
  }
  const float sin_first = float(std::sqrt(double(float(-std::fma(double(cos_first), double(cos_first), -1.0)))));
  const float sin_second = float(std::sqrt(double(float(-std::fma(double(cos_second), double(cos_second), -1.0)))));
  f32_be* f = &first->right.x;
  f32_be* s = &second->right.x;
  f[0] = cos_first;
  f[5] = cos_first;
  f[4] = -sin_first;
  f[1] = sin_first;
  s[0] = -cos_second;
  s[1] = -sin_second;
  s[4] = sin_second;
  s[5] = -cos_second;
}

// sub_82580D60: each bone with faces around it: its normal normalized and
// its matrix turned to it (z along the normal), its position kept.
void AimBonesAlongNormals(Guest& g, game::SkeletonBase* skeleton) {
  const uint32_t bones = skeleton->bone_matrices.address;
  for (int32_t i = 0; i < skeleton->node_file.file->bone_count; i++) {
    game::BoneMatrix* bone = At<game::BoneMatrix>(bones + uint32_t(i) * uint32_t(sizeof(game::BoneMatrix)));
    if (bone->normal_count == 0) {
      continue;
    }
    VectorFloats(g);
    game::vu::Store(bone->normal, game::vu::Normalize(game::vu::Load(bone->normal)));
    game::Matrix* m = SkeletonMatrix(skeleton, uint32_t(skeleton->node_file.file->first_bone) + uint32_t(i));
    const Vector position = m->position;
    TurnZAxisTo(g, m, &bone->normal);
    m->position = position;
  }
}

// sub_8257FA88: each swinging bone's matrix copied from its parent's, its
// point pulled to within its length of the parent's position, and the
// matrix moved to the point.
void KeepBonesAtLength(Guest& g, game::SkeletonBase* skeleton) {
  const game::NodeFile* file = skeleton->node_file.file;
  const uint32_t first = file->first_bone;
  for (int32_t i = 0; i < skeleton->node_file.file->bone_count; i++) {
    const uint32_t node_index = first + uint32_t(i);
    const game::NodeRecord* node =
        At<game::NodeRecord>(skeleton->node_file.nodes.address + node_index * uint32_t(sizeof(game::NodeRecord)));
    if ((node->kind & game::NodeRecord::kSwings) == 0 || node->parent == -1) {
      continue;
    }
    game::BoneMatrix* bone = BoneOf(skeleton, uint32_t(i));
    game::Matrix* m = SkeletonMatrix(skeleton, node_index);
    ScalarFloats(g);
    const float length = node->length;
    game::MatrixCopy(g, m, SkeletonMatrix(skeleton, uint32_t(int32_t(node->parent))));
    ScalarFloats(g);
    Vector& point = bone->position;
    const float dy = float(m->position.y) - float(point.y);
    const float dz = float(m->position.z) - float(point.z);
    const float dx = float(m->position.x) - float(point.x);
    const float distance =
        float(std::sqrt(double(MultiplyAdd(dx, dx, MultiplyAdd(dz, dz, dy * dy)))));
    if (!(distance < length)) {
      const float pull = (1.0f / distance) * length;
      point.x = -MultiplySubtract(dx, pull, m->position.x);
      point.y = -MultiplySubtract(dy, pull, m->position.y);
      point.z = -MultiplySubtract(dz, pull, m->position.z);
    }
    m->position.x = point.x;
    m->position.y = point.y;
    m->position.z = point.z;
  }
}

// --- Skeletons: aimed nodes, two-bone chains, the swing step ---

using base::QuietNaN;

void SetReloaded(Vector& to, const Vector& from) {
  to.x = QuietNaN(from.x);
  to.y = QuietNaN(from.y);
  to.z = QuietNaN(from.z);
}

// The vector unit loads and stores 16-byte aligned.
template <typename T>
T* Aligned(T* object) {
  return At<T>(guest::AddressOf(object) & ~0xFu);
}

// sub_82580988: `out` the turn about `axis` that takes `from` onto `to` (each
// taken across the axis, its part along it removed; opposite directions turn
// half a turn), then turned by `angle` about the axis. Row 3 is (0, 0, 0, 1).
// When `to` lies along the axis or the axis has no length the first turn's
// x, y and z are left as the frame held them (only w set to 1), as the game
// leaves them: the frame is the original's, so they're the stack's words.
void TwistMatrix(Guest& g, game::Matrix* out, const Vector* from, const Vector* axis, const Vector* to,
                 double angle) {
  namespace vu = game::vu;
  constexpr uint32_t kFrameBytes = 288;
  constexpr float kAlongAxis = 1e-5f;  // 0x82002A20: Parallel's tolerance.
  constexpr double kOpposite = 1e-5;   // 0x82069C50
  constexpr float kHalfTurn = std::bit_cast<float>(0x40490FDBu);  // 0x82002200, pi
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Vector* first_turn = At<Vector>(frame.Local(80));
  Vector* axis_copy = At<Vector>(frame.Local(96));
  Vector* to_across = At<Vector>(frame.Local(112));
  Vector* from_across = At<Vector>(frame.Local(128));
  Vector* from_copy = At<Vector>(frame.Local(144));
  Vector* half_turn = At<Vector>(frame.Local(160));
  Vector* between = At<Vector>(frame.Local(176));
  Vector* spin = At<Vector>(frame.Local(192));
  ScalarFloats(g);
  *axis_copy = *axis;
  *from_copy = *from;
  first_turn->w = 1.0f;
  const float ax = axis_copy->x, ay = axis_copy->y, az = axis_copy->z;
  const float axis_length = float(std::sqrt(double(MultiplyAdd(ax, ax, MultiplyAdd(az, az, ay * ay)))));
  const float axis_squared = axis_length * axis_length;
  const bool along_axis = game::Parallel(g, to, axis_copy, double(kAlongAxis));
  ScalarFloats(g);
  if (!along_axis && !(axis_squared == 0.0f)) {
    const float inverse = 1.0f / axis_squared;
    VectorFloats(g);
    const vu::Vec axis_lanes = vu::Load(*axis_copy);
    const vu::Vec to_dot = vu::Dot3(vu::Load(*Aligned(to)), axis_lanes);
    const vu::Vec from_dot = vu::Dot3(vu::Load(*from_copy), axis_lanes);
    // The dots go through the frame, where the turns are made later.
    vu::Store(*between, to_dot);
    vu::Store(*spin, from_dot);
    const float to_along = vu::X(to_dot);
    const float from_along = vu::X(from_dot);
    ScalarFloats(g);
    from_across->w = 1.0f;
    to_across->w = 1.0f;
    const float from_scale = inverse * from_along;
    const float to_scale = inverse * to_along;
    from_across->x = from_copy->x - ax * from_scale;
    from_across->y = from_copy->y - ay * from_scale;
    from_across->z = from_copy->z - az * from_scale;
    to_across->x = to->x - ax * to_scale;
    to_across->y = to->y - ay * to_scale;
    to_across->z = to->z - az * to_scale;
    VectorFloats(g);
    vu::Store(*spin, vu::Dot3(vu::Load(*from_across), vu::Load(*to_across)));
    const float across_dot = spin->x;
    ScalarFloats(g);
    const float fx = from_across->x, fy = from_across->y, fz = from_across->z;
    const float tx = to_across->x, ty = to_across->y, tz = to_across->z;
    const float from_length = float(std::sqrt(double(MultiplyAdd(fz, fz, MultiplyAdd(fx, fx, fy * fy)))));
    const float to_length = float(std::sqrt(double(MultiplyAdd(tz, tz, MultiplyAdd(tx, tx, ty * ty)))));
    float opposite = across_dot / (to_length * from_length) + 1.0f;
    if (opposite < 0.0f) {
      opposite = -opposite;
    }
    if (double(opposite) < kOpposite) {
      half_turn->w = 1.0f;
      game::QuaternionAroundAxis(g, half_turn, axis_copy, double(kHalfTurn));
      *first_turn = *half_turn;
    } else {
      game::QuaternionBetween(g, between, from_across, to_across);
      *first_turn = *between;
    }
  }
  ScalarFloats(g);
  spin->w = 1.0f;
  game::QuaternionAroundAxis(g, spin, axis_copy, angle);

  // first_turn * spin, each part a four-term dot product on the vector unit,
  // then its rotation matrix.
  VectorFloats(g);
  const Vector a = *first_turn;
  const Vector b = *spin;
  const float x = Dot4(vu::Make(a.x, -a.y, a.z, a.w), vu::Make(b.w, b.z, b.y, b.x));
  const float w = Dot4(vu::Make(-a.x, -a.y, -a.z, a.w), vu::Make(b.x, b.y, b.z, b.w));
  const float y = Dot4(vu::Make(a.x, a.y, -a.z, a.w), vu::Make(b.z, b.w, b.x, b.y));
  const float z = Dot4(vu::Make(-a.x, a.y, a.z, a.w), vu::Make(b.y, b.x, b.w, b.z));
  const float x2 = x + x, y2 = y + y, z2 = z + z;
  const float xx = x * x2, yy = y * y2, zz = z * z2;
  const float xy = x * y2, xz = x * z2, yz = y * z2;
  const float wx = w * x2, wy = w * y2, wz = w * z2;
  game::Matrix* m = Aligned(out);
  SetPoint(m->right, (1.0f - yy) - zz, xy + wz, xz - wy, 0.0f);
  SetPoint(m->up, xy - wz, (1.0f - xx) - zz, yz + wx, 0.0f);
  SetPoint(m->forward, xz + wy, yz - wx, (1.0f - xx) - yy, 0.0f);
  SetPoint(m->position, 0.0f, 0.0f, 0.0f, 1.0f);
}

// The original sets a matrix's rows' w to 1 before the matrix is made (each
// maker writes all of it).
void SetRowsW(game::Matrix* m) {
  m->right.w = 1.0f;
  m->up.w = 1.0f;
  m->forward.w = 1.0f;
  m->position.w = 1.0f;
}

// SkeletonBase::Swing (sub_82581298, vtable slot 1): each swinging bone
// hangs from its parent: on the first step its point straight below the
// parent at its length, at rest; after that the point moves by its velocity
// (with `drift` added and 0.2 down once it's swinging), the velocity pulled
// toward the spot below the parent and damped, and the bone's matrix moved
// to the point. Then the bones kept at their lengths, the class's slots 2 and
// 3, again kept at their lengths, their normals summed and the bones turned
// to them.
void SkeletonSwing(Guest& g, game::SkeletonBase* skeleton, const Vector* drift) {
  constexpr float kDamping = std::bit_cast<float>(0x3F4CCCCDu);      // 0x82001068, 0.8
  constexpr float kVelocityStep = std::bit_cast<float>(0x3D4CCCCDu);  // 0x820021C4, 0.05
  constexpr double kDrop = 0.2;                                        // 0x82002A38
  constexpr uint32_t kFrameBytes = 240;
  constexpr uint32_t kOtherStep1 = 2;  // The class's other two steps.
  constexpr uint32_t kOtherStep2 = 3;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  ScalarFloats(g);
  float drift_x = 0.0f, drift_y = 0.0f, drift_z = 0.0f;
  if (drift != nullptr) {
    Vector* copy = At<Vector>(frame.Local(80));
    *copy = *drift;
    drift_z = copy->z;
    drift_y = copy->y;
    drift_x = copy->x;
  }
  const game::NodeFile* file = skeleton->node_file.file;
  const uint32_t first = file->first_bone;
  for (int32_t i = 0; i < skeleton->node_file.file->bone_count; i++) {
    const game::NodeRecord* node = skeleton->Node(first + uint32_t(i));
    if ((node->kind & game::NodeRecord::kSwings) == 0 || node->parent == -1) {
      continue;
    }
    game::BoneMatrix* bone = BoneOf(skeleton, uint32_t(i));
    game::Matrix* m = skeleton->MatrixAt(first + uint32_t(i));
    ScalarFloats(g);
    const float length = node->length;
    game::MatrixCopy(g, m, skeleton->MatrixAt(uint32_t(int32_t(node->parent))));
    ScalarFloats(g);
    Vector& point = bone->position;
    Vector& velocity = bone->velocity;
    if (skeleton->stepped == 0) {
      point.y = m->position.y - length;
      point.x = QuietNaN(m->position.x);
      point.z = QuietNaN(m->position.z);
      point.w = 1.0f;
      SetPoint(velocity, 0.0f, 0.0f, 0.0f, 1.0f);
      m->position.y = QuietNaN(point.y);
      continue;
    }
    if (bone->swinging == 1) {
      const float y = drift_y + point.y;
      point.x = point.x + drift_x;
      point.z = point.z + drift_z;
      point.y = float(double(y) - kDrop);
    }
    const float vx = velocity.x, vy = velocity.y, vz = velocity.z;
    const float y = MultiplyAdd(vy, kVelocityStep, point.y);
    const float x = MultiplyAdd(vx, kVelocityStep, point.x);
    const float z = MultiplyAdd(vz, kVelocityStep, point.z);
    point.y = y;
    point.z = z;
    point.x = x;
    velocity.y = ((m->position.y - length) - y) + vy;
    velocity.x = (m->position.x - x) + vx;
    velocity.z = (m->position.z - z) + vz;
    velocity.y = velocity.y * kDamping;
    velocity.x = velocity.x * kDamping;
    velocity.z = velocity.z * kDamping;
    m->position.x = QuietNaN(point.x);
    m->position.y = QuietNaN(point.y);
    m->position.z = QuietNaN(point.z);
    if (bone->swinging == 2) {
      bone->swinging = 1;
    }
  }
  KeepBonesAtLength(g, skeleton);
  g.CallVirtual(skeleton, kOtherStep1);
  g.CallVirtual(skeleton, kOtherStep2);
  KeepBonesAtLength(g, skeleton);
  SumBoneNormals(g, skeleton);
  AimBonesAlongNormals(g, skeleton);
  skeleton->stepped = 1;
}

}  // namespace

#define SBX_ACCESSORIES_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// --- AccessoryFile ---

namespace game {

// The aim's two directions (writable statics, set up on first use with
// their exit functions): the up it rolls toward and the side it rolls.
constexpr uint32_t kAimStatics = 0x82973070;  // Bit 0 up set up, bit 1 side.
constexpr uint32_t kAimUp = 0x82973060;       // (0, 2, 0, 1)
constexpr uint32_t kAimSide = 0x82973050;     // (1, 1, 0, 1)
constexpr uint32_t kAimUpExit = 0x825C0770;
constexpr uint32_t kAimSideExit = 0x825C0768;

// sub_82580E48: a kind 8 node's matrix: its translation from its parent,
// its x axis aimed at the target node (TurnXAxisTo, the target's position in
// the node's space) and rolled about that axis so its side (1, 1, 0) leans
// toward up (TwistMatrix).
void SkeletonAimNode(Guest& g, game::SkeletonBase* skeleton, uint32_t index) {
  constexpr uint32_t kFrameBytes = 432;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  game::Matrix* copy = At<game::Matrix>(frame.Local(80));
  Vector* target = At<Vector>(frame.Local(144));
  Vector* side = At<Vector>(frame.Local(160));
  game::Matrix* inverse = At<game::Matrix>(frame.Local(176));
  game::Matrix* local = At<game::Matrix>(frame.Local(240));
  game::Matrix* twist = At<game::Matrix>(frame.Local(304));
  const game::NodeRecord* node = skeleton->Node(index);
  game::Matrix* matrix = skeleton->MatrixAt(index);
  const game::NodeState* state = skeleton->State(index);
  ScalarFloats(g);
  SetRowsW(inverse);
  *copy = kIdentity;
  *local = *copy;
  SetReloaded(local->position, state->translation);
  if (node->parent != -1) {
    game::MatrixMultiply(g, local, local, skeleton->MatrixAt(uint32_t(int32_t(node->parent))));
  }
  game::MatrixInverse(g, inverse, local);
  game::VectorTransform(g, target, inverse, &skeleton->MatrixAt(uint32_t(int32_t(node->target)))->position);
  TurnXAxisTo(g, matrix, target);

  ScalarFloats(g);
  u32_be& statics = *At<u32_be>(kAimStatics);
  Vector* up = At<Vector>(kAimUp);
  Vector* side_static = At<Vector>(kAimSide);
  uint32_t set_up = statics;
  if ((set_up & 1) == 0) {
    set_up |= 1;
    up->x = 0.0f;
    statics = set_up;
    up->y = 2.0f;
    up->z = 0.0f;
    up->w = 1.0f;
    game::crt::RegisterExitFunction(g, kAimUpExit);  // atexit
    set_up = statics;
  }
  if ((set_up & 2) == 0) {
    set_up |= 2;
    SetPoint(*side_static, 1.0f, 1.0f, 0.0f, 1.0f);
    statics = set_up;
    game::crt::RegisterExitFunction(g, kAimSideExit);  // atexit
  }
  *copy = *matrix;
  game::VectorTransform(g, side, copy, side_static);
  TwistMatrix(g, twist, side, target, up, 0.0);
  game::MatrixMultiply(g, matrix, matrix, twist);
  game::MatrixMultiply(g, matrix, matrix, local);
}

// sub_82581540: a kind 16 node's two-bone chain (its upper and lower bones)
// reaching for its target node: the upper bone at its translation from the
// node's parent, the target taken into that space; the two bones bent to
// reach it (SolveTwoBones; the lower bone at the upper's length along x), the
// upper rolled about the line to the target so its (length, 1, 0) leans
// toward the target state's extra (in the same space; with an extra source,
// that node's position). The node's own matrix is left as it is.
void SkeletonChainNode(Guest& g, game::SkeletonBase* skeleton, uint32_t index) {
  constexpr uint32_t kFrameBytes = 608;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  game::Matrix* copy = At<game::Matrix>(frame.Local(80));
  Vector* side = At<Vector>(frame.Local(144));
  Vector* toward = At<Vector>(frame.Local(160));  // First the two bones' lengths (x, y).
  game::Matrix* inverse = At<game::Matrix>(frame.Local(176));
  game::Matrix* parent_space = At<game::Matrix>(frame.Local(240));
  game::Matrix* reach = At<game::Matrix>(frame.Local(304));
  game::Matrix* aim = At<game::Matrix>(frame.Local(368));
  game::Matrix* twist = At<game::Matrix>(frame.Local(432));
  const game::NodeRecord* node = skeleton->Node(index);
  const uint32_t upper_index = uint32_t(int32_t(node->chain_upper));
  const uint32_t lower_index = uint32_t(int32_t(node->chain_lower));
  const uint32_t target_index = uint32_t(int32_t(node->target));
  const int32_t parent = node->parent;
  game::Matrix* upper = skeleton->MatrixAt(upper_index);
  game::Matrix* lower = skeleton->MatrixAt(lower_index);
  game::Matrix* target = skeleton->MatrixAt(target_index);
  const game::NodeRecord* target_node = skeleton->Node(target_index);
  game::NodeState* target_state = skeleton->State(target_index);
  ScalarFloats(g);
  SetRowsW(parent_space);
  SetRowsW(reach);
  SetRowsW(inverse);
  toward->w = 1.0f;
  const float upper_length = QuietNaN(skeleton->Node(upper_index)->bone_length);
  toward->y = QuietNaN(skeleton->Node(lower_index)->bone_length);
  toward->x = upper_length;
  *copy = kIdentity;
  *upper = *copy;
  SetReloaded(upper->position, skeleton->State(upper_index)->translation);
  if (parent != -1) {
    game::MatrixCopy(g, parent_space, skeleton->MatrixAt(uint32_t(parent)));
  } else {
    *copy = kIdentity;
    *parent_space = *copy;
  }
  game::MatrixMultiply(g, parent_space, upper, parent_space);

  ScalarFloats(g);
  *copy = kIdentity;
  *target = *copy;
  if (target_node->translation_source == -1) {
    SetReloaded(target->position, target_state->translation);
  } else {
    target->position = skeleton->MatrixAt(uint32_t(int32_t(target_node->translation_source)))->position;
  }
  if (target_node->extra_source != -1) {
    target_state->extra = skeleton->MatrixAt(uint32_t(int32_t(target_node->extra_source)))->position;
  }
  game::MatrixInverse(g, inverse, parent_space);
  game::MatrixMultiply(g, reach, target, inverse);

  ScalarFloats(g);
  *copy = kIdentity;
  *upper = *copy;
  *copy = kIdentity;
  *lower = *copy;
  lower->position.x = upper_length;
  lower->position.y = 0.0f;
  lower->position.z = 0.0f;
  SolveTwoBones(g, aim, upper, lower, &reach->position, &toward->x);
  game::MatrixMultiply(g, upper, upper, aim);

  game::VectorTransform(g, toward, inverse, &target_state->extra);
  ScalarFloats(g);
  SetPoint(*side, upper_length, 1.0f, 0.0f, 1.0f);
  *copy = *upper;
  game::VectorTransform(g, side, copy, side);
  TwistMatrix(g, twist, side, &reach->position, toward, 0.0);
  game::MatrixMultiply(g, upper, upper, twist);
  game::MatrixMultiply(g, upper, upper, parent_space);
  game::MatrixMultiply(g, lower, lower, upper);
}

// AccessoryFile::SetData
void AccessoryFileSetData(AccessoryFile* file, uint32_t data, uint32_t owns_data) {
  file->data = data;
  file->owns_data = owns_data;
  file->size = 0;
  file->asset = -1;
  file->serial = -1;
  file->state = AccessoryFile::kLoaded;
  file->callback = 0;
  file->context = 0;
}

// AccessoryFile::AccessoryFile
void AccessoryFileConstruct(AccessoryFile* file) {
  file->vtable = AccessoryFile::kVtable;
  ClearFile(file);
}

// Accessories::SetScale
void AccessoriesSetScale(Accessories* set, Vector* vector) {
  const Vector& scale = *vector;
  for (auto& entry : set->entries) {
    if (entry != nullptr) {
      entry->accessory.scale = scale;
    }
  }
  set->scale = scale;
}

// Accessory::Accessory
uint32_t AccessoryConstruct(Guest& g, Accessory* accessory) {
  game::PartModelConstruct(g, &accessory->model);
  accessory->model.model.vtable = Accessory::kVtable;
  game::AccessoryFileConstruct(&accessory->files[0]);
  game::AccessoryFileConstruct(&accessory->files[1]);
  ConstructSkeleton(g, &accessory->skeleton);
  SetPoint(accessory->position, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(accessory->rotation, 0.0f, 0.0f, 0.0f, 1.0f);
  SetPoint(accessory->scale, 1.0f, 1.0f, 1.0f, 1.0f);
  accessory->unknown_1044 = 1;
  accessory->unknown_1040 = 0;
  accessory->unknown_1048 = 0;
  return guest::AddressOf(accessory);
}

// Accessory::~Accessory
void AccessoryDestruct(Guest& g, Accessory* accessory) {
  accessory->model.model.vtable = Accessory::kVtable;
  game::AccessorySkeletonDestruct(g, &accessory->skeleton);  // AccessorySkeleton::~AccessorySkeleton
  game::AccessoryFileDestruct(g, &accessory->files[1]);  // AccessoryFile::~AccessoryFile
  game::AccessoryFileDestruct(g, &accessory->files[0]);
  game::PartModelDestruct(g, &accessory->model);  // PartModel::~PartModel
}

// AccessorySkeleton::~AccessorySkeleton: sub_82580088 is the base's destructor.
void AccessorySkeletonDestruct(Guest& g, AccessorySkeleton* skeleton) {
  skeleton->vtable = AccessorySkeleton::kVtable;
  skeleton->vtable_176 = AccessorySkeleton::kVtable176;
  skeleton->member_240 = 0x82000AC0;
  skeleton->member_220 = 0x82000AB8;
  skeleton->member_216 = 0x82000EB0;
  game::AccessoryFileDestruct(g, &skeleton->file);  // AccessoryFile::~AccessoryFile
  skeleton->vtable_176 = kEmptyVtable;
  game::SkeletonBaseDestruct(g, skeleton);
}

// Accessories::ReleaseAll
void AccessoriesReleaseAll(Guest& g, Accessories* accessories) {
  for (auto& entry : accessories->entries) {
    ReleaseEntry(g, entry);
  }
}

// AccessoriesBase::~AccessoriesBase
void AccessoriesBaseDestruct(Guest& g, Accessories* set) {
  set->vtable = Accessories::kBaseVtable;
  game::AccessoriesReleaseAll(g, set);
  set->vtable = kEmptyVtable;
}

// AccessoryFile::Reset: sub_8209DC40 is Archive::Cancel.
void AccessoryFileReset(Guest& g, AccessoryFile* file) {
  if (file->owns_data != 0) {
    if (file->state == AccessoryFile::kLoading) {
      ArchiveCancel(g, file->serial);
    } else if (file->state == AccessoryFile::kLoaded) {
      FreeData(g, file->data);
    }
  }
  ClearFile(file);
}

// AccessoryFile::~AccessoryFile
void AccessoryFileDestruct(Guest& g, AccessoryFile* file) {
  file->vtable = AccessoryFile::kVtable;
  game::AccessoryFileReset(g, file);
  file->vtable = kEmptyVtable;
}

// AccessorySkeleton::Step: queues AccessorySkeleton::Update, or runs it at once when `queue` is 0.
void StepSkeleton(Guest& g, AccessorySkeleton* skeleton, uint32_t queue) {
  constexpr uint32_t kQueueAddSlot = 1;
  constexpr uint32_t kUpdate = 0x820F04A8;  // AccessorySkeleton::Update
  guest::StackFrame frame(g.ctx, 144);  // The original's frame; its +116 is never set.
  skeleton->unknown_224 = 0;
  skeleton->unknown_228 = 0;
  skeleton->unknown_232 = 0;
  skeleton->unknown_233 = 1;
  skeleton->job_queued = 0;
  // The queue word is copied from the frame (+116), as the original does;
  // it's read only while the job is queued, which sets it.
  skeleton->job_queue = *At<u32_be>(frame.Local(116));
  skeleton->job_object = guest::AddressOf(skeleton);
  skeleton->job_function = kUpdate;
  skeleton->job_adjustment = 0;
  if (queue != 0) {
    g.CallVirtual(At<void>(queue), kQueueAddSlot, guest::AddressOf(&skeleton->member_216), 1u);
  } else {
    UpdateSkeleton(g, skeleton);
  }
}

// Accessories::Create: one set, kept at kSet.
uint32_t AccessoriesCreate(Guest& g) {
  u32_be& slot = *At<u32_be>(kSet);
  if (slot != 0) {
    return 0;
  }
  const uint32_t set = AllocPages(g, sizeof(Accessories));
  if (set != 0) {
    ConstructSet(At<Accessories>(set));
  }
  slot = set;
  return set;
}

// Accessories::Release: kNone does nothing.
void AccessoriesRelease(Guest& g, Accessories* set, uint32_t index) {
  if (index == Accessories::kNone) {
    return;
  }
  ReleaseEntry(g, EntrySlot(set, index));
}

// Accessories::Destroy
void AccessoriesDestroy(Guest& g) {
  u32_be& slot = *At<u32_be>(kSet);
  if (slot != 0) {
    FreeSet(g, slot);
  }
}

}  // namespace game

// AccessoryFile::AccessoryFile
extern "C" GUEST_FUNC(sub_820F0AE0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0AE0)
  game::AccessoryFileConstruct(At<AccessoryFile>(ctx.r3.u32));
}

// AccessoryFile::~AccessoryFile
extern "C" GUEST_FUNC(sub_820F0C48) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0C48)
  game::AccessoryFileDestruct(g, At<AccessoryFile>(ctx.r3.u32));
}

// AccessoryFile::SetData
extern "C" GUEST_FUNC(sub_820F0A80) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0A80)
  game::AccessoryFileSetData(At<AccessoryFile>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// AccessoryFile::Load
extern "C" GUEST_FUNC(sub_820F0B20) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0B20)
  LoadFile(g, At<AccessoryFile>(ctx.r3.u32), int32_t(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32,
           ctx.r7.u32);
}

// AccessoryFile::OnArchiveDone: the archive's callback. r3 to r5 pass through to the file's.
extern "C" GUEST_FUNC(sub_820F0AB0) {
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
extern "C" GUEST_FUNC(sub_820F0760) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0760)
  FreeData(g, *At<u32_be>(ctx.r3.u32));
}

// AccessoryFile::Reset
extern "C" GUEST_FUNC(sub_820F0BC0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0BC0)
  game::AccessoryFileReset(g, At<AccessoryFile>(ctx.r3.u32));
}

// --- The accessory ---

// Accessory::Accessory
extern "C" GUEST_FUNC(sub_820EF0C8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF0C8)
  ctx.r3.u64 = game::AccessoryConstruct(g, At<Accessory>(ctx.r3.u32));
}

// Accessory::~Accessory
extern "C" GUEST_FUNC(sub_820EF180) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF180)
  game::AccessoryDestruct(g, At<Accessory>(ctx.r3.u32));
}

// AccessorySkeleton::~AccessorySkeleton
extern "C" GUEST_FUNC(sub_820EFE58) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFE58)
  game::AccessorySkeletonDestruct(g, At<AccessorySkeleton>(ctx.r3.u32));
}

// --- The set ---

// AccessoriesBase::AccessoriesBase
extern "C" GUEST_FUNC(sub_820F0648) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0648)
  Accessories* set = At<Accessories>(ctx.r3.u32);
  set->vtable = Accessories::kBaseVtable;
  for (auto& entry : set->entries) {
    entry = nullptr;
  }
}

// AccessoriesBase::~AccessoriesBase
extern "C" GUEST_FUNC(sub_820F09E8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F09E8)
  game::AccessoriesBaseDestruct(g, At<Accessories>(ctx.r3.u32));
}

// Accessories::Accessories
extern "C" GUEST_FUNC(sub_820F0CF0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0CF0)
  ConstructSet(At<Accessories>(ctx.r3.u32));
}

// Accessories::New
extern "C" GUEST_FUNC(sub_820F0DD8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0DD8)
  const uint32_t set = AllocPages(g, sizeof(Accessories));
  if (set != 0) {
    ConstructSet(At<Accessories>(set));
  }
  ctx.r3.u64 = set;
}

// Accessories::Create
extern "C" GUEST_FUNC(sub_820F0EC8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0EC8)
  if (*At<u32_be>(kSet) != 0) {
    return;
  }
  ctx.r3.u64 = game::AccessoriesCreate(g);
}

// Accessories::SetScale
extern "C" GUEST_FUNC(sub_820F0D90) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0D90)
  game::AccessoriesSetScale(At<Accessories>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Accessories::Free
extern "C" GUEST_FUNC(sub_820F0E20) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0E20)
  FreeSet(g, *At<u32_be>(ctx.r3.u32));
}

// Accessories::Destroy: r3 is left as the slot's address, sign-extended as the
// original's lis/addi leave it.
extern "C" GUEST_FUNC(sub_820F0F08) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0F08)
  ctx.r3.u64 = uint64_t(int64_t(int32_t(kSet)));
  game::AccessoriesDestroy(g);
}

// Accessories::ReleaseAll
extern "C" GUEST_FUNC(sub_820F0968) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0968)
  game::AccessoriesReleaseAll(g, At<Accessories>(ctx.r3.u32));
}

// Accessories::Release: r3 is left as the entry's slot unless it's destroyed.
extern "C" GUEST_FUNC(sub_820F0920) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0920)
  if (ctx.r4.u32 == Accessories::kNone) {
    return;
  }
  Accessories* set = At<Accessories>(ctx.r3.u32);
  ctx.r3.u64 = guest::AddressOf(&EntrySlot(set, ctx.r4.u32));
  game::AccessoriesRelease(g, set, ctx.r4.u32);
}

// Accessories::AcquireEntry
extern "C" GUEST_FUNC(sub_820F0870) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0870)
  Accessory* accessory = AcquireEntry(g, At<Accessories>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = guest::AddressOf(accessory);
}

// Accessories::Acquire
extern "C" GUEST_FUNC(sub_820F0D48) {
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
extern "C" GUEST_FUNC(sub_820F07B0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F07B0)
  ctx.r3.u64 = NewEntry(g);
}

// AccessoryEntry::Destroy
extern "C" GUEST_FUNC(sub_820F0818) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0818)
  DestroyEntry(g, *At<u32_be>(ctx.r3.u32));
}

// AccessoryEntry::OnLoaded: the entry file's callback.
extern "C" GUEST_FUNC(sub_820F06B0) {
  SBX_ACCESSORIES_FALLBACK(sub_820F06B0)
  OnEntryLoaded(g, At<AccessoryEntry>(ctx.r6.u32));
}

// --- The accessory ---

// Accessory::Step
extern "C" GUEST_FUNC(sub_820EF0C0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF0C0)
  StepSkeleton(g, &At<Accessory>(ctx.r3.u32)->skeleton, ctx.r4.u32);
}

// AccessorySkeleton::Step
extern "C" GUEST_FUNC(sub_820F05A8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F05A8)
  StepSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32), ctx.r4.u32);
}

// Accessory::Finish
extern "C" GUEST_FUNC(sub_820EF1D8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF1D8)
  ctx.r3.u64 = FinishAccessory(g, At<Accessory>(ctx.r3.u32), ctx.r4.s32 != 0);
}

// Accessory::SetAnchor
void game::AccessorySetAnchor(Guest& g, Accessory* accessory, const Matrix* matrix) {
  MoveSkeleton(g, &accessory->skeleton, guest::AddressOf(matrix));
  accessory->position = matrix->position;
}

extern "C" GUEST_FUNC(sub_820EF288) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF288)
  game::AccessorySetAnchor(g, At<Accessory>(ctx.r3.u32), At<game::Matrix>(ctx.r4.u32));
}

// Accessory::BindSkin
extern "C" GUEST_FUNC(sub_820EF2D8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF2D8)
  BindSkin(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Accessory::RecordEntry
extern "C" GUEST_FUNC(sub_820EF358) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF358)
  ctx.r3.u64 = RecordEntry(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// AccessorySkeleton::WaitForStep: a tail call; the other registers pass through.
extern "C" GUEST_FUNC(sub_820EF9A8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF9A8)
  game::app::WaitForJob(g,  // Job::Wait
                        At<game::app::PoolJob>(guest::AddressOf(&At<AccessorySkeleton>(ctx.r3.u32)->member_216)));
}

// AccessorySkeleton::Move
extern "C" GUEST_FUNC(sub_820EFB78) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFB78)
  MoveSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32), ctx.r4.u32);
}

// AccessorySkeleton::SetUp
extern "C" GUEST_FUNC(sub_820EFEF0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFEF0)
  ctx.r3.u64 = SetUpSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

// The deleting destructors: r4 bit 0 frees the object.
extern "C" GUEST_FUNC(sub_820EF5C0) {  // Accessory
  SBX_ACCESSORIES_FALLBACK(sub_820EF5C0)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  game::AccessoryDestruct(g, At<Accessory>(object));  // Accessory::~Accessory
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

extern "C" GUEST_FUNC(sub_820F0458) {  // AccessorySkeleton
  SBX_ACCESSORIES_FALLBACK(sub_820F0458)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  game::AccessorySkeletonDestruct(g, At<AccessorySkeleton>(object));  // AccessorySkeleton::~AccessorySkeleton
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

extern "C" GUEST_FUNC(sub_820EFEE8) {  // AccessorySkeleton, through its +176 base
  SBX_ACCESSORIES_FALLBACK(sub_820EFEE8)
  const uint32_t object = ctx.r3.u32 - 176, flags = ctx.r4.u32;
  game::AccessorySkeletonDestruct(g, At<AccessorySkeleton>(object));
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

extern "C" GUEST_FUNC(sub_820F0A30) {  // AccessoriesBase
  SBX_ACCESSORIES_FALLBACK(sub_820F0A30)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  game::AccessoriesBaseDestruct(g, At<Accessories>(object));  // AccessoriesBase::~AccessoriesBase
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

extern "C" GUEST_FUNC(sub_820F0C90) {  // AccessoryFile
  SBX_ACCESSORIES_FALLBACK(sub_820F0C90)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  game::AccessoryFileDestruct(g, At<AccessoryFile>(object));  // AccessoryFile::~AccessoryFile
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

extern "C" GUEST_FUNC(sub_820F0E70) {  // Accessories
  SBX_ACCESSORIES_FALLBACK(sub_820F0E70)
  const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;
  At<Accessories>(object)->vtable = Accessories::kVtable;
  game::AccessoriesBaseDestruct(g, At<Accessories>(object));
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

// An empty slot.
extern "C" GUEST_FUNC(sub_820F0960) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0960)
}

// Accessory::SetTexture
void game::AccessorySetTexture(Guest& g, Accessory* accessory, uint32_t texture, int32_t shape) {
  SetAccessoryTexture(g, accessory, texture, shape);
}

extern "C" GUEST_FUNC(sub_820EF3D8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF3D8)
  game::AccessorySetTexture(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// Matrix::FromScaleRotationTranslation
void game::MatrixFromScaleRotationTranslation(Guest& g, Matrix* out, const Vector* angles,
                                              const Vector* position, const Vector* scale) {
  FromScaleRotationTranslation(g, guest::AddressOf(out), angles, position, scale);
}

extern "C" GUEST_FUNC(sub_820EF4D0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF4D0)
  game::MatrixFromScaleRotationTranslation(g, At<game::Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32),
                                           At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

// Accessory::Draw
void game::AccessoryDraw(Guest& g, Accessory* accessory,
                         uint32_t pass) { DrawAccessory(g, accessory, pass); }

extern "C" GUEST_FUNC(sub_820EF8F8) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF8F8)
  game::AccessoryDraw(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32);
}

// AccessorySkeleton::AccessorySkeleton
extern "C" GUEST_FUNC(sub_820F0270) {
  SBX_ACCESSORIES_FALLBACK(sub_820F0270)
  AccessorySkeleton* skeleton = At<AccessorySkeleton>(ctx.r3.u32);
  ConstructSkeleton(g, skeleton);
  ctx.r3.u64 = guest::AddressOf(skeleton);
}

// --- The skeleton's pose and swing, the skin and the draws ---

// AccessorySkeleton::Reset, NodeMatrices, BoneMatrices, Swing and Update
extern "C" GUEST_FUNC(sub_820EF9B0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF9B0)
  ResetSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82580398) {
  SBX_ACCESSORIES_FALLBACK(sub_82580398)
  NodeMatrices(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_825805F0) {
  SBX_ACCESSORIES_FALLBACK(sub_825805F0)
  BoneMatrices(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820EFFA0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFFA0)
  SwingSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820F04A8) {
  SBX_ACCESSORIES_FALLBACK(sub_820F04A8)
  UpdateSkeleton(g, At<AccessorySkeleton>(ctx.r3.u32));
}

// AccessorySkeleton::SwingNode
extern "C" GUEST_FUNC(sub_820EFBF0) {
  SBX_ACCESSORIES_FALLBACK(sub_820EFBF0)
  SwingNode(g, At<AccessorySkeleton>(ctx.r3.u32), ctx.r4.s32, *At<Vector>(ctx.r5.u32));
}

// SkinMatrices::Allocate
extern "C" GUEST_FUNC(sub_8256F630) {
  SBX_ACCESSORIES_FALLBACK(sub_8256F630)
  ctx.r3.u64 = AllocateSkinMatrices(g, ctx.r3.u32);
}

// The skin's matrices
extern "C" GUEST_FUNC(sub_82570698) {
  SBX_ACCESSORIES_FALLBACK(sub_82570698)
  ctx.r3.u64 = SkinMatrices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32);
}

// Accessory::DrawShapes
extern "C" GUEST_FUNC(sub_820EF838) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF838)
  DrawShapes(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
             ctx.r8.u32, ctx.r9.u32, ctx.r10.s32);
}

// Accessory::DrawShape: r8 is unused; the last sort key is a stack argument.
extern "C" GUEST_FUNC(sub_820EF610) {
  SBX_ACCESSORIES_FALLBACK(sub_820EF610)
  const uint32_t second_sort_key_1 = *At<u32_be>(ctx.r1.u32 + 84);
  DrawShape(g, At<Accessory>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
            ctx.r9.u32, ctx.r10.u32, second_sort_key_1, float(ctx.f1.f64));
}

// --- Skeletons: r3 the skeleton (the aims: r4 the matrix, r5 the direction) ---

extern "C" GUEST_FUNC(sub_8257FBD8) {
  SBX_ACCESSORIES_FALLBACK(sub_8257FBD8)
  SumBoneNormals(g, At<game::SkeletonBase>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82580D60) {
  SBX_ACCESSORIES_FALLBACK(sub_82580D60)
  AimBonesAlongNormals(g, At<game::SkeletonBase>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8257FA88) {
  SBX_ACCESSORIES_FALLBACK(sub_8257FA88)
  KeepBonesAtLength(g, At<game::SkeletonBase>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82580878) {
  SBX_ACCESSORIES_FALLBACK(sub_82580878)
  TurnZAxisTo(g, At<game::Matrix>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_82580768) {
  SBX_ACCESSORIES_FALLBACK(sub_82580768)
  TurnXAxisTo(g, At<game::Matrix>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// sub_82581168: r4 the aim matrix, r5 and r6 the bones' turns, r7 the target, r8 the two lengths.
extern "C" GUEST_FUNC(sub_82581168) {
  SBX_ACCESSORIES_FALLBACK(sub_82581168)
  SolveTwoBones(g, At<game::Matrix>(ctx.r4.u32), At<game::Matrix>(ctx.r5.u32), At<game::Matrix>(ctx.r6.u32),
                At<Vector>(ctx.r7.u32), At<f32_be>(ctx.r8.u32));
}

// sub_82580988: r4 the matrix, r5 the direction turned from, r6 the axis, r7
// the direction turned to, f1 the angle.
extern "C" GUEST_FUNC(sub_82580988) {
  SBX_ACCESSORIES_FALLBACK(sub_82580988)
  TwistMatrix(g, At<game::Matrix>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32),
              At<Vector>(ctx.r7.u32), ctx.f1.f64);
}

// sub_82580E48 and sub_82581540: r4 the node.
extern "C" GUEST_FUNC(sub_82580E48) {
  SBX_ACCESSORIES_FALLBACK(sub_82580E48)
  game::SkeletonAimNode(g, At<game::SkeletonBase>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82581540) {
  SBX_ACCESSORIES_FALLBACK(sub_82581540)
  game::SkeletonChainNode(g, At<game::SkeletonBase>(ctx.r3.u32), ctx.r4.u32);
}

// SkeletonBase::Swing: r4 the drift (0 for none).
extern "C" GUEST_FUNC(sub_82581298) {
  SBX_ACCESSORIES_FALLBACK(sub_82581298)
  SkeletonSwing(g, At<game::SkeletonBase>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}
