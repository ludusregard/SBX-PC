// The race's screen object: the full-screen speed effect drawn in a camera
// pass. RaceScene::SetUp makes it.

#pragma once

#include "game/guest_types.h"

namespace game {

// The fan's and rings' vertices.
struct ScreenVertex {
  guest::f32_be x;
  guest::f32_be y;
  guest::u32_be color;
  guest::f32_be u;
  guest::f32_be v;
};
GUEST_SIZE(ScreenVertex, 20);

// A fan edge point's texture coordinates less the center's.
struct FanOffset {
  guest::f32_be u;
  guest::f32_be v;
};
GUEST_SIZE(FanOffset, 8);

// The ring points' texture coordinates: std::map<double, std::map<double, (u, v)>>
// on the game's heap, by x and then y rounded to 0.001 (uv_maps.cpp). Each tree
// is red-black, linked through a head node: the head's parent is the root, its
// left and right the first and last nodes, and they all point at the head while
// the tree is empty. Leaves' children are the head.
constexpr uint8_t kUvRed = 0;
constexpr uint8_t kUvBlack = 1;

// A column's value.
struct UvPoint {
  guest::be<double> key;  // y
  guest::f32_be u;
  guest::f32_be v;
};
GUEST_SIZE(UvPoint, 16);

struct UvColumnNode {
  guest::ptr<UvColumnNode> left;
  guest::ptr<UvColumnNode> parent;
  guest::ptr<UvColumnNode> right;
  uint8_t unknown_12[4];  // Never written.
  UvPoint value;
  uint8_t color;
  uint8_t is_head;
  uint8_t unknown_34[6];
};
GUEST_SIZE(UvColumnNode, 40);
GUEST_OFFSET(UvColumnNode, value, 16);
GUEST_OFFSET(UvColumnNode, color, 32);

// One x's points.
struct UvColumn {
  using Node = UvColumnNode;
  static constexpr uint32_t kMaxSize = 0x0FFFFFFE;

  guest::u32_be allocator;  // Never read or written.
  guest::ptr<UvColumnNode> head;
  guest::u32_be size;
};
GUEST_SIZE(UvColumn, 12);

// A map's value: x and its column.
struct UvMapEntry {
  guest::be<double> key;  // x
  UvColumn column;
  uint8_t unknown_20[4];  // Padding in a node; past the value on the stack.
};
GUEST_SIZE(UvMapEntry, 24);
GUEST_OFFSET(UvMapEntry, column, 8);

struct UvMapNode {
  guest::ptr<UvMapNode> left;
  guest::ptr<UvMapNode> parent;
  guest::ptr<UvMapNode> right;
  uint8_t unknown_12[4];  // Never written.
  UvMapEntry value;
  uint8_t color;
  uint8_t is_head;
  uint8_t unknown_42[6];
};
GUEST_SIZE(UvMapNode, 48);
GUEST_OFFSET(UvMapNode, value, 16);
GUEST_OFFSET(UvMapNode, color, 40);

struct UvMap {
  using Node = UvMapNode;
  static constexpr uint32_t kMaxSize = 0x0AAAAAA9;

  guest::u32_be allocator;  // Never read or written.
  guest::ptr<UvMapNode> head;
  guest::u32_be size;
};
GUEST_SIZE(UvMap, 12);

// An iterator as the game keeps it: its tree, then its node.
template <typename Tree>
struct UvIterator {
  guest::ptr<Tree> tree;
  guest::ptr<typename Tree::Node> node;
};

// InsertUnique's answer as the game keeps it (12 bytes; the last 3 are never written).
template <typename Tree>
struct UvInsertResult {
  UvIterator<Tree> where;
  uint8_t inserted;
};

// InsertUnique's answer: the key's node, and whether it was added.
template <typename Node>
struct UvInsertion {
  Node* node;
  bool inserted;
};

void UvColumnConstruct(guest::Guest& g, UvColumn* column);
void UvColumnDestroy(guest::Guest& g, UvColumn* column);
// UvColumn::Copy: into an empty column.
void UvColumnCopy(guest::Guest& g, UvColumn* to, const UvColumn* from);
// The key's node, or the head.
UvColumnNode* UvColumnFind(UvColumn* column, double key);
UvInsertion<UvColumnNode> UvColumnInsertUnique(guest::Guest& g, UvColumn* column,
                                               const UvPoint* value);
void UvMapConstruct(guest::Guest& g, UvMap* map);
void UvMapDestroy(guest::Guest& g, UvMap* map);
UvMapNode* UvMapFind(UvMap* map, double key);
UvInsertion<UvMapNode> UvMapInsertUnique(guest::Guest& g, UvMap* map, const UvMapEntry* value);

struct ScreenObject {
  guest::u32_be vertex_declaration;
  guest::u32_be texture;
  guest::u32_be width;
  guest::u32_be height;
  guest::u32_be x;
  guest::u32_be y;
  uint8_t running;
  uint8_t hidden;
  uint8_t stopping;  // Set by ScreenObject::Stop while it runs.
  uint8_t strength_set;
  // The source's virtual slots 13, 21 and 22, kept when it starts.
  guest::f32_be source_value_28;
  guest::f32_be source_value_32;
  guest::f32_be source_value_36;
  // What the source's values move toward with the strength (0.25, 0.035, 0.6).
  guest::f32_be source_target_40;
  guest::f32_be source_target_44;
  guest::f32_be source_target_48;
  guest::f32_be strength;  // 0.0 to 1.0.
  guest::i32_be camera_pass;
  guest::u32_be sort_key;  // The render queue's key for its chunk.
  guest::u32_be source;    // An object with a vtable, or 0.
  // A triangle a step: the center and two edge points.
  ScreenVertex fan[3000];
  guest::u32_be fan_count;
  FanOffset fan_offsets[1440];  // The edge points', in fan order.
  uint8_t unknown_71592[4480];
  guest::u32_be noise_toggle;  // BuildFan draws new noise when it's 0.
  guest::f32_be fan_noise;
  uint8_t rings_settled;  // The ring wave has died down.
  uint8_t unknown_76081[3];
  guest::u32_be fade_ticks;  // Counts up while it runs, down while it stops.
  guest::f32_be fade_in_seconds;
  guest::f32_be fade_out_seconds;
  UvMap uv_map;  // The ring points' texture coordinates.
  ScreenVertex rings[2592];
  guest::u32_be ring_count;
  guest::f32_be wave_ticks;
  guest::i32_be wave_offset;  // -5 to 5, by 2 a ring.
  uint8_t wave_rising;
  uint8_t unknown_127961[3];
  guest::f32_be wave_seconds;
  guest::f32_be wave_level;  // wave_ticks over the wave's length.
};
GUEST_SIZE(ScreenObject, 127972);
GUEST_OFFSET(ScreenObject, stopping, 26);
GUEST_OFFSET(ScreenObject, source_value_28, 28);
GUEST_OFFSET(ScreenObject, strength, 52);
GUEST_OFFSET(ScreenObject, camera_pass, 56);
GUEST_OFFSET(ScreenObject, source, 64);
GUEST_OFFSET(ScreenObject, fan, 68);
GUEST_OFFSET(ScreenObject, fan_count, 60068);
GUEST_OFFSET(ScreenObject, fan_offsets, 60072);
GUEST_OFFSET(ScreenObject, noise_toggle, 76072);
GUEST_OFFSET(ScreenObject, rings_settled, 76080);
GUEST_OFFSET(ScreenObject, fade_ticks, 76084);
GUEST_OFFSET(ScreenObject, uv_map, 76096);
GUEST_OFFSET(ScreenObject, rings, 76108);
GUEST_OFFSET(ScreenObject, ring_count, 127948);
GUEST_OFFSET(ScreenObject, wave_rising, 127960);
GUEST_OFFSET(ScreenObject, wave_level, 127968);

// ScreenObject::Start, Stop and SetSpeed (sub_8212DB48, sub_8212DBF8,
// sub_8212E928).
void ScreenObjectStart(guest::Guest& g, ScreenObject* object);
void ScreenObjectStop(ScreenObject* object);
void ScreenObjectSetSpeed(guest::Guest& g, ScreenObject* object, double strength);
// ScreenObject::~ScreenObject (sub_82131B98)
void ScreenObjectDestroy(guest::Guest& g, ScreenObject* object);
// ScreenObject::ScreenObject (sub_82131BD0): returns the object.
ScreenObject* ScreenObjectConstruct(guest::Guest& g, ScreenObject* object, uint32_t width,
                                    uint32_t height, uint32_t x, uint32_t y, int32_t camera_pass,
                                    uint32_t sort_key);
// ScreenObject::ToggleHidden (sub_8212DB30).
void ScreenObjectToggleHidden(ScreenObject* object);
// ScreenObject::Record (sub_8212F5D8; wrapped by frame_state_diff.cpp).
void ScreenObjectRecord(guest::Guest& g, ScreenObject* object);

}  // namespace game
