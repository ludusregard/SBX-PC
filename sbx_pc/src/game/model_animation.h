// Model animation data: track sets over a part file's animation sections,
// and the skeleton built over a node file. Recompiled code reads these too.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

#include <cstdint>

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// --- Animation sections (part file data) ---

struct AnimationKey {
  f32_be time;
  u32_be flags;  // Interpolation to the next key.
  f32_be value;
  f32_be in_tangent;
  f32_be out_tangent;
};
GUEST_SIZE(AnimationKey, 20);

// The next channel follows its last key.
struct AnimationChannel {
  u32_be key_count;
  u32_be component;  // Index of the float it writes.
  AnimationKey keys[1];

  AnimationKey* Key(uint32_t index) { return guest::Element<AnimationKey>(guest::AddressOf(keys), index); }
  AnimationChannel* Next() { return reinterpret_cast<AnimationChannel*>(Key(key_count)); }
};
GUEST_OFFSET(AnimationChannel, keys, 8);

// Its value loops between the start and end times.
struct AnimationTrack {
  uint8_t unknown_0[64];
  u32_be channel_count;
  u32_be channels_offset;  // From the section.
  f32_be start_time;
  f32_be end_time;
};
GUEST_SIZE(AnimationTrack, 80);

// The times are the defaults, for track -1.
struct AnimationSection {
  u32_be unknown_0;
  f32_be start_time;
  f32_be end_time;
  u32_be unknown_12;
  u32_be track_count;
  AnimationTrack tracks[1];
};
GUEST_OFFSET(AnimationSection, start_time, 4);
GUEST_OFFSET(AnimationSection, track_count, 16);
GUEST_OFFSET(AnimationSection, tracks, 20);

// --- Track sets (a model's +304 to +384) ---

// One of Model::tracks: a section's view and one value per track.
struct TrackSet {
  ptr<AnimationSection> section;  // 0: none.
  ptr<u32_be> track_count;        // The section's.
  ptr<AnimationTrack> tracks;
  f32_be start_time;  // The section's default.
  u32_be values;      // One per track.

  bool HasSection() const { return section.address != 0; }
  uint32_t Count() const { return HasSection() ? uint32_t(*track_count.get()) : 0; }
  AnimationTrack& Track(uint32_t index) { return *guest::Element<AnimationTrack>(tracks.address, index); }
  AnimationChannel* Channels(uint32_t index) {
    return guest::At<AnimationChannel>(section.address + Track(index).channels_offset);
  }
};
GUEST_SIZE(TrackSet, 20);
GUEST_OFFSET(TrackSet, start_time, 12);
GUEST_OFFSET(TrackSet, values, 16);

// The values the set-ups allocate, after a count header. Channels write
// floats by component index.

// The +304 set's.
struct TrackValue16 {
  f32_be x, y, z;
  f32_be time;

  f32_be& Float(uint32_t component) {
    return *guest::Element<f32_be>(guest::AddressOf(this), component);
  }
};
GUEST_SIZE(TrackValue16, 16);

// The +364 set's.
struct TrackValue32 {
  f32_be floats[4];
  f32_be time;
  u32_be written;  // Mask of the components the channels wrote.
  uint8_t unknown_24[8];

  f32_be& Float(uint32_t component) {
    return *guest::Element<f32_be>(guest::AddressOf(this), component);
  }
};
GUEST_SIZE(TrackValue32, 32);
GUEST_OFFSET(TrackValue32, time, 16);
GUEST_OFFSET(TrackValue32, written, 20);

// The +384 set's: the rows' w start at 1.0.
struct TrackValue208 {
  Vector rows[11];
  f32_be unknown_176[4];
  f32_be unknown_192;
  f32_be time;
  u32_be unknown_200;
  uint8_t unknown_204[4];
};
GUEST_SIZE(TrackValue208, 208);
GUEST_OFFSET(TrackValue208, time, 196);
GUEST_OFFSET(TrackValue208, unknown_200, 200);

// The +384 set's tracks: 352 bytes each (TrackSet208::Track, sub_8258BE08).
struct AnimationTrack208 {
  uint8_t unknown_0[64];
  Vector rows[7];  // Copied to the value's rows 4 to 10.
  f32_be unknown_176[4];
  uint8_t unknown_192[12];
  f32_be start_time;
  uint8_t unknown_208[4];
  f32_be unknown_212;
  u32_be unknown_216;
  uint8_t unknown_220[132];
};
GUEST_SIZE(AnimationTrack208, 352);
GUEST_OFFSET(AnimationTrack208, rows, 64);
GUEST_OFFSET(AnimationTrack208, start_time, 204);
GUEST_OFFSET(AnimationTrack208, unknown_212, 212);

// operator new[]'s header before the values.
struct ValueArrayHeader {
  u32_be count;
  uint8_t unknown_4[12];
};
GUEST_SIZE(ValueArrayHeader, 16);

// --- The skeleton ---

struct NodeFile {
  u32_be unknown_0;
  i32_be node_count;
  i32_be bone_count;
  u32_be first_bone;  // The first bone's node.
  u32_be offsets[9];  // Sections, from the file.
};
GUEST_SIZE(NodeFile, 52);

struct NodeRecord {
  static constexpr uint32_t kRestExtra = 0x40;  // ResetPose copies `extra`.
  static constexpr uint32_t kBone = 0x80;
  static constexpr uint32_t kSwings = 0x100;  // An accessory's bone that swings.
  static constexpr int32_t kLastPlainKind = 4;
  static constexpr int32_t kKind8 = 8;    // Aimed at its target (SkeletonAimNode, sub_82580E48).
  static constexpr int32_t kKind16 = 16;  // A two-bone chain reaching for its target (sub_82581540).

  uint8_t unknown_0[64];
  Vector extra;
  uint8_t unknown_80[12];
  i32_be translation_source;  // Node to take the translation from; -1 none.
  uint8_t unknown_96[28];
  i32_be extra_source;  // A chain's target: the node whose position its state's extra takes; -1 none.
  i32_be parent;  // -1 for none.
  i32_be kind;    // 0 to 4 plain nodes, 8 and 16 special; bits 0x40, 0x80, 0x100.
  i32_be chain_upper;  // Kind 16: the chain's first bone.
  union {
    f32_be length;       // A swinging bone's distance from its parent.
    i32_be chain_lower;  // Kind 16: the chain's second bone.
  };
  i32_be target;        // Kind 8: the node aimed at; kind 16: the node the chain reaches for.
  f32_be bone_length;   // A chain bone's length.
  uint8_t unknown_152[8];
};
GUEST_SIZE(NodeRecord, 160);
GUEST_OFFSET(NodeRecord, extra, 64);
GUEST_OFFSET(NodeRecord, translation_source, 92);
GUEST_OFFSET(NodeRecord, parent, 128);
GUEST_OFFSET(NodeRecord, kind, 132);
GUEST_OFFSET(NodeRecord, extra_source, 124);
GUEST_OFFSET(NodeRecord, chain_upper, 136);
GUEST_OFFSET(NodeRecord, length, 140);
GUEST_OFFSET(NodeRecord, chain_lower, 140);
GUEST_OFFSET(NodeRecord, target, 144);
GUEST_OFFSET(NodeRecord, bone_length, 148);

// NodeFile::View: the sections as addresses.
struct NodeFileView {
  ptr<NodeFile> file;
  ptr<NodeRecord> nodes;
  u32_be translations;  // A Vector per node.
  u32_be angles;        // A Vector per node.
  u32_be scales;        // A Vector per node.
  u32_be unknown_20;
  u32_be matrices;  // A Matrix per node.
  u32_be unknown_28;
  u32_be unknown_32;
  u32_be unknown_36;  // unknown_32 + 16.
  u32_be faces;  // A count, then from +16 four node indices a face.
  u32_be node_minus_bone_count;
};
GUEST_SIZE(NodeFileView, 48);

// A node's pose and a key cursor per animated float.
struct NodeState {
  Vector translation;
  Vector angles;
  Vector scale;
  Vector extra;
  i32_be channel_cursors[16];  // One per float above.
  uint8_t unknown_128[4];
  u32_be unknown_132;
  uint8_t unknown_136[8];

  i32_be* Cursor(uint32_t component) {
    return guest::Element<i32_be>(guest::AddressOf(channel_cursors), component);
  }
  f32_be& Float(uint32_t component) {
    return *guest::Element<f32_be>(guest::AddressOf(this), component);
  }
};
GUEST_SIZE(NodeState, 144);
GUEST_OFFSET(NodeState, channel_cursors, 64);
GUEST_OFFSET(NodeState, unknown_132, 132);

// Skeleton +144's per-bone block. The accessories' swing moves the point
// with a velocity.
struct BoneMatrix {
  Vector position;  // w 1.
  Vector normal;    // The faces' normals around the bone, summed (w 1, then 0 after the sum).
  Vector velocity;  // w 1.
  u32_be normal_count;  // Faces summed into `normal`.
  u32_be swinging;  // 1 after SetUp; the swing's first step sets it too.
  uint8_t unknown_56[8];
};
GUEST_SIZE(BoneMatrix, 64);
GUEST_OFFSET(BoneMatrix, velocity, 32);
GUEST_OFFSET(BoneMatrix, swinging, 52);

// A node animation section entry.
struct SkeletonNodeEntry {
  u32_be node;
  i32_be channel_count;
  u32_be channels_offset;  // From the section.
  f32_be time;
  f32_be unknown_16;
};
GUEST_SIZE(SkeletonNodeEntry, 20);

// An instance's cursor over the node animation section: a TrackSet's layout
// with +16 = 0.
struct SkeletonCursor {
  ptr<AnimationSection> section;
  ptr<i32_be> entry_count;
  ptr<SkeletonNodeEntry> entries;
  f32_be start_time;
  u32_be unknown_16;

  bool HasSection() const { return section.address != 0; }
};
GUEST_SIZE(SkeletonCursor, 20);

// The skeleton's base class: what Skeleton and AccessorySkeleton share.
struct SkeletonBase {
  static constexpr uint32_t kVtable = 0x82069C40;

  u32_be vtable;
  uint8_t unknown_4[12];
  Matrix matrix;  // The root's matrix is multiplied by it.
  NodeFileView node_file;
  ptr<SkeletonCursor> cursors;  // One per instance.
  u32_be own_matrices;          // A Matrix per node (count header), when none were given.
  ptr<NodeState> node_states;   // One per node (count header).
  ptr<NodeState> bone_states;   // The first bone's state.
  ptr<BoneMatrix> bone_matrices;  // One per bone (count header).
  u32_be matrices;                // Given, or own_matrices.
  u32_be stepped;                 // 0 before the first swing step, then 1.
  u32_be root_index;
  i32_be instance_count;
  uint8_t unknown_164[12];

  Matrix* MatrixAt(uint32_t index) { return guest::Element<Matrix>(matrices, index); }
  NodeRecord* Node(uint32_t index) { return guest::Element<NodeRecord>(node_file.nodes.address, index); }
  NodeState* State(uint32_t index) { return guest::Element<NodeState>(node_states.address, index); }
};
GUEST_SIZE(SkeletonBase, 176);
GUEST_OFFSET(SkeletonBase, matrix, 16);
GUEST_OFFSET(SkeletonBase, node_file, 80);
GUEST_OFFSET(SkeletonBase, cursors, 128);
GUEST_OFFSET(SkeletonBase, matrices, 148);
GUEST_OFFSET(SkeletonBase, instance_count, 160);

// A model's +112.
struct Skeleton : SkeletonBase {
  static constexpr uint32_t kVtable = 0x82069C30;

  ptr<Vector> node_values;  // A Vector per node; z the animation time.

  Vector* Value(uint32_t index) { return guest::Element<Vector>(node_values.address, index); }
};
GUEST_SIZE(Skeleton, 180);
GUEST_OFFSET(Skeleton, node_values, 176);

struct PrimitiveDrawer {
  static constexpr uint32_t kVtable = 0x8206EFB4;

  u32_be vtable;
  u32_be declaration;
};
GUEST_SIZE(PrimitiveDrawer, 8);

// --- model_animation.cpp ---

void TrackSetConstruct(TrackSet* set);                         // sub_825866D8
void TrackSetReleaseArray(guest::Guest& g, TrackSet* set);     // sub_82587120
void TrackSetRelease(guest::Guest& g, TrackSet* set);          // sub_825872B8
void TrackSetSetupFloat4(guest::Guest& g, TrackSet* set, uint32_t section);  // sub_82587538
void TrackSetSetupFloat(guest::Guest& g, TrackSet* set, uint32_t section);   // sub_82587318
void TrackSetSetup32(guest::Guest& g, TrackSet* set, uint32_t section);      // sub_82586900
void TrackSetSetup208(guest::Guest& g, TrackSet* set, uint32_t section);     // sub_82587180
// The components the channels wrote into `out`'s four floats (sub_82586878).
void TrackSetApplyMaterial(TrackSet* set, guest::f32_be* out, uint32_t index);

Skeleton* SkeletonConstruct(guest::Guest& g, Skeleton* skeleton);  // sub_8257EEF0
void SkeletonDestruct(guest::Guest& g, Skeleton* skeleton);        // sub_8257F180
void SkeletonBaseFree(guest::Guest& g, SkeletonBase* skeleton);        // sub_8257FA00
uint32_t SkeletonNodeCount(Skeleton* skeleton);                    // sub_8257F038
void SkeletonLoadNodeValues(Skeleton* skeleton, uint32_t section);  // sub_8257EF98
void SkeletonApplyAnimation(guest::Guest& g, Skeleton* skeleton);   // sub_8257F070
void SkeletonCursorClear(SkeletonCursor* cursor);                   // sub_825877D8
void SkeletonUpdateMatrices(guest::Guest& g, Skeleton* skeleton);  // sub_8257F058
void SkeletonBaseDestruct(guest::Guest& g, SkeletonBase* skeleton);
void SkeletonFreeNodeValues(guest::Guest& g, Skeleton* skeleton);
// PrimitiveDrawer::PrimitiveDrawer (returns the drawer) and ~PrimitiveDrawer.
PrimitiveDrawer* ConstructPrimitiveDrawer(guest::Guest& g, PrimitiveDrawer* drawer);
void DestructPrimitiveDrawer(guest::Guest& g, PrimitiveDrawer* drawer);

// DebugPrintf: `format` (a guest string) and its arguments' words, spilled
// into the caller's frame (call it inside the caller's StackFrame) as the
// variable arguments are. Returns what the original leaves in r3.
uint32_t DebugPrintWords(guest::Guest& g, uint32_t format, const uint64_t* words, uint32_t count);
template <typename... Args>
uint32_t DebugPrintf(guest::Guest& g, uint32_t format, Args... args) {
  const uint64_t words[] = {guest::Guest::Word(args)..., 0};
  return DebugPrintWords(g, format, words, uint32_t(sizeof...(Args)));
}
void SkeletonBaseConstruct(guest::Guest& g, SkeletonBase* skeleton);
uint32_t LargestAxis(const Vector* v);  // sub_8257F7E8
bool Parallel(guest::Guest& g, const Vector* a, const Vector* b, double tolerance);  // sub_8257F830
// Quaternions (x, y, z, w); `out` is returned.
Vector* QuaternionAroundAxis(guest::Guest& g, Vector* out, const Vector* axis, double angle);  // sub_8257FDB0
Vector* QuaternionBetween(guest::Guest& g, Vector* out, const Vector* from, const Vector* to);   // sub_8257FEB0

// --- accessories.cpp (the skeletons' special nodes) ---

void SkeletonAimNode(guest::Guest& g, SkeletonBase* skeleton, uint32_t index);    // sub_82580E48, kind 8
void SkeletonChainNode(guest::Guest& g, SkeletonBase* skeleton, uint32_t index);  // sub_82581540, kind 16

// --- model_animation.cpp ---

struct Model;  // model.h
// Model::Animate (sub_8257A460), from subtick's wrapper.
void AnimateModel(guest::Guest& g, Model* model);

}  // namespace game
