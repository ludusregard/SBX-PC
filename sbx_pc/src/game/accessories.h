// Interior accessories: the set at [0x826B51F0], its entries, their accessories and files.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/model.h"
#include "game/model_animation.h"

namespace game {

using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// A file loaded through the archive.
struct AccessoryFile {
  static constexpr uint32_t kVtable = 0x82006710;
  enum State : uint32_t { kNone = 0, kLoading = 1, kLoaded = 2 };

  u32_be vtable;
  i32_be asset;
  i32_be serial;  // The archive's, while loading.
  u32_be state;
  u32_be data;
  u32_be size;
  u32_be owns_data;  // The data is the file's own VirtualAlloc'd pages.
  u32_be callback;
  u32_be context;
};
GUEST_SIZE(AccessoryFile, 36);

// The accessory's skeleton. Its first 176 bytes are a game::Skeleton, up to its node values.
struct AccessorySkeleton {
  static constexpr uint32_t kVtable = 0x820066D8;
  static constexpr uint32_t kVtable176 = 0x820066D4;

  u32_be vtable;
  uint8_t unknown_4[76];
  NodeFileView node_file;  // The skeleton's (Skeleton::node_file).
  u32_be cursors;
  u32_be own_matrices;
  ptr<NodeState> node_states;  // One a node (Skeleton::node_states).
  ptr<NodeState> bone_states;  // The first bone's state.
  ptr<BoneMatrix> bone_matrices;  // One a bone.
  u32_be matrices;  // The nodes' matrices (Skeleton::matrices).
  u32_be steps;  // 0 before its first step.
  uint8_t unknown_156[20];
  u32_be vtable_176;
  AccessoryFile file;  // Its node file.
  // The step's job (+216 to +255) calls `job_function` on `job_object`.
  u32_be member_216;  // The job's vtable.
  u32_be member_220;  // The job's data (AccessorySkeleton::Update's second argument).
  u32_be unknown_224;
  u32_be unknown_228;
  uint8_t unknown_232;
  uint8_t unknown_233;
  uint8_t job_queued;   // Set while the job is on a queue: Job::Wait waits on job_queue.
  uint8_t unknown_235;
  u32_be job_queue;     // Read only while job_queued is set.
  u32_be member_240;    // The job's delegate's vtable.
  u32_be job_object;    // The delegate's object.
  u32_be job_function;
  u32_be job_adjustment;
  i32_be anchor_node;  // The node the accessory hangs from.
  u32_be set_up;
  u32_be unknown_264;  // 1 from the constructor: the swing moves the bones.
  f32_be angle;        // The swing's angle and its speed.
  f32_be angle_speed;
  uint8_t unknown_276[12];
  Matrix anchor_matrix;
  Matrix start_matrix;  // The anchor before the first step.
  Vector unknown_416;
  Vector swing;
};
GUEST_OFFSET(AccessorySkeleton, vtable_176, 176);
GUEST_OFFSET(AccessorySkeleton, file, 180);
GUEST_OFFSET(AccessorySkeleton, member_240, 240);
GUEST_OFFSET(AccessorySkeleton, node_file, 80);
GUEST_OFFSET(AccessorySkeleton, node_states, 136);
GUEST_OFFSET(AccessorySkeleton, bone_matrices, 144);
GUEST_OFFSET(AccessorySkeleton, matrices, 148);
GUEST_OFFSET(AccessorySkeleton, steps, 152);
GUEST_OFFSET(AccessorySkeleton, anchor_node, 256);
GUEST_OFFSET(AccessorySkeleton, anchor_matrix, 288);
GUEST_OFFSET(AccessorySkeleton, start_matrix, 352);
GUEST_OFFSET(AccessorySkeleton, unknown_416, 416);
GUEST_OFFSET(AccessorySkeleton, angle, 268);
GUEST_OFFSET(AccessorySkeleton, swing, 432);
GUEST_SIZE(AccessorySkeleton, 448);

struct Accessory {
  static constexpr uint32_t kVtable = 0x820066C0;

  PartModel model;
  AccessoryFile files[2];
  uint8_t unknown_536[8];
  AccessorySkeleton skeleton;
  Vector position;
  Vector rotation;
  Vector scale;
  u32_be unknown_1040;  // The texture (Accessory::SetTexture).
  u32_be unknown_1044;
  u32_be unknown_1048;  // 1 once loaded and set up (Accessory::Finish).
};
GUEST_OFFSET(Accessory, files, 464);
GUEST_OFFSET(Accessory, skeleton, 544);
GUEST_OFFSET(Accessory, position, 992);
GUEST_OFFSET(Accessory, scale, 1024);
GUEST_OFFSET(Accessory, unknown_1048, 1048);

// One of the set's entries; `count` is how many hold it.
struct AccessoryEntry {
  u32_be count;
  AccessoryFile file;
  uint8_t unknown_40[8];
  Accessory accessory;
};
GUEST_OFFSET(AccessoryEntry, file, 4);
GUEST_OFFSET(AccessoryEntry, accessory, 48);

// The set. Its scale is given to every entry.
struct Accessories {
  static constexpr uint32_t kBaseVtable = 0x82006704;
  static constexpr uint32_t kVtable = 0x82006718;
  static constexpr int kEntries = 3;
  static constexpr uint32_t kNone = 3;

  u32_be vtable;
  ptr<AccessoryEntry> entries[kEntries];
  Vector scale;
};
GUEST_SIZE(Accessories, 32);
GUEST_OFFSET(Accessories, scale, 16);

}  // namespace game
