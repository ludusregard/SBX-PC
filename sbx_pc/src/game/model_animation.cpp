// Track sets, skeletons and the primitive drawer.
// The primitive drawer's shaders are compiled by the game's compiler; the
// renderer draws its own ports for them (shaders/boot/). Curve key
// interpolation is native too.

#include "game/model_animation.h"

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/render_services.h"
#include "game/vector_unit.h"
#include "game/shader_compile.h"
#include "game/xact.h"
#include "game/xapi.h"
#include "renderer/buffers.h"
#include "renderer/device_calls.h"
#include "renderer/device_resources.h"
#include "renderer/replay_hooks.h"

#include <cmath>


namespace {
using game::SkeletonBaseConstruct;
using game::SkeletonFreeNodeValues;
using game::SkeletonBaseDestruct;

using game::AnimationChannel;
using game::AnimationKey;
using game::TrackSet;
using game::SkeletonCursorClear;
using game::TrackSetRelease;
using game::TrackSetReleaseArray;
using game::NodeState;
using game::PrimitiveDrawer;
using game::Skeleton;
using game::SkeletonBase;
using game::SkeletonCursor;
using game::SkeletonNodeEntry;
using game::TrackValue16;
using game::TrackValue208;
using game::TrackValue32;
using game::ValueArrayHeader;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::i32_be;
using guest::f32_be;
using guest::u32_be;

// sub_82586FC0's record; a physical pad's +168 and +180.
struct PadRecord {
  guest::f32_be unknown_0;
  u32_be unknown_4[2];
};
GUEST_SIZE(PadRecord, 12);

// Past these counts operator new[] is asked for 0xFFFFFFFF bytes and refuses.
constexpr uint32_t kMaxFloat4Values = 0x0FFFFFFF;
constexpr uint32_t kMaxFloatValues = 0x3FFFFFFF;
constexpr uint32_t kMax32Values = 0x07FFFFFF;
constexpr uint32_t kMax208Values = 0x013B13B1;
constexpr uint32_t kRefusedSize = 0xFFFFFFFF;

// The primitive drawer's two vertex and five pixel shaders, compiled from
// HLSL source at run time.
struct PrimitiveShader {
  u32_be source;
  u32_be length;
  u32_be shader;
};
GUEST_SIZE(PrimitiveShader, 12);
constexpr uint32_t kPrimitiveVertexShaders = 0x8297338C;
constexpr uint32_t kPrimitivePixelShaders = 0x829733A4;
constexpr uint32_t kPrimitiveVertexBytes = 24;  // Position, color, texture coordinate.
constexpr uint32_t kPrimitiveCopyReturn = 0x82586EE4;  // Its memcpy's return address.


// --- The heap ---

uint32_t NewArray(Guest& g, uint32_t bytes) {
  return game::memory::OperatorNewArray(g, bytes);
}  // operator new[]
void DeleteArray(Guest& g, uint32_t block) {
  game::memory::OperatorDeleteArray(g, block);
}  // operator delete[]

// Size with a 16-byte count header; kRefusedSize past `max` or on overflow.
uint32_t CountedArraySize(uint32_t count, uint32_t bytes, uint32_t max) {
  if (count > max) {
    return kRefusedSize;
  }
  const uint32_t values = count * bytes;
  return values <= 0xFFFFFFEFu ? values + uint32_t(sizeof(ValueArrayHeader)) : kRefusedSize;
}

// Returns the values' address, or 0.
uint32_t NewCountedArray(Guest& g, uint32_t count, uint32_t bytes, uint32_t max) {
  const uint32_t block = NewArray(g, CountedArraySize(count, bytes, max));
  if (block == 0) {
    return 0;
  }
  At<ValueArrayHeader>(block)->count = count;
  return block + uint32_t(sizeof(ValueArrayHeader));
}

void DeleteCountedArray(Guest& g, uint32_t values) {
  DeleteArray(g, values - uint32_t(sizeof(ValueArrayHeader)));
}

// --- Track sets ---

// The +384 set's tracks (352 bytes each). Track -1's start is the section's.
game::AnimationTrack208* TrackSet208Track(TrackSet* set, int32_t index) {
  if (!set->HasSection()) {
    return nullptr;
  }
  return Element<game::AnimationTrack208>(set->tracks.address, uint32_t(index));
}

float TrackSet208StartTime(TrackSet* set, int32_t track) {
  if (!set->HasSection()) {
    return 0.0f;
  }
  return track == -1 ? float(set->section->start_time) : float(TrackSet208Track(set, track)->start_time);
}

// TrackSet208::SetupTrack (sub_82587020): the track's rows and words into its value.
void TrackSet208SetupTrack(TrackSet* set, int32_t index) {
  if (!set->HasSection()) {
    return;
  }
  TrackValue208* value = Element<TrackValue208>(set->values, uint32_t(index));
  const game::AnimationTrack208* track = TrackSet208Track(set, index);
  for (int i = 0; i < 7; i++) {
    value->rows[4 + i] = track->rows[i];
  }
  for (int i = 0; i < 4; i++) {
    value->unknown_176[i].raw = track->unknown_176[i].raw;
  }
  value->unknown_192.raw = track->unknown_212.raw;
  value->unknown_200 = uint32_t(track->unknown_216);
}



void TrackSetClear(TrackSet* set) {
  set->section = nullptr;
  set->track_count = nullptr;
  set->tracks = nullptr;
  set->start_time = 0.0f;
}

void TrackSetView(TrackSet* set, uint32_t section) {
  if (section == 0) {
    TrackSetClear(set);
    return;
  }
  set->section = At<game::AnimationSection>(section);
  set->track_count = &set->section->track_count;
  set->tracks = set->section->tracks;
  set->start_time = set->section->start_time;
}

// Track -1 gives the section's defaults.
float TrackSetStartTime(TrackSet* set, int32_t track) {
  if (!set->HasSection()) {
    return 0.0f;
  }
  return track == -1 ? float(set->section->start_time) : float(set->Track(track).start_time);
}

float TrackSetEndTime(TrackSet* set, int32_t track) {
  if (!set->HasSection()) {
    return 0.0f;
  }
  return track == -1 ? float(set->section->end_time) : float(set->Track(track).end_time);
}

// Key::Interpolate (sub_8258BE78): the curve's value at `time` between the
// key and the next: a line (flag 2), a step (flag 8, the key's value), else
// a Hermite curve from the key's out tangent and the next key's in tangent.
float KeyInterpolate(Guest& g, const AnimationKey* key, const AnimationKey* next, double time) {
  g.ctx.fpscr.disableFlushMode();
  constexpr uint32_t kLinear = 2;
  constexpr uint32_t kStep = 8;
  const uint32_t flags = key->flags;
  if ((flags & kLinear) != 0) {
    const float slope = float(float(next->value) - float(key->value)) / float(float(next->time) - float(key->time));
    return float(std::fma(double(slope), double(float(time - double(float(key->time)))), double(float(key->value))));
  }
  if ((flags & kStep) != 0) {
    return key->value;
  }
  const float elapsed = float(time - double(float(key->time)));
  const float span = float(next->time) - float(key->time);
  const float rise = float(key->value) - float(next->value);
  const float u = elapsed / span;
  const float u1 = u - 1.0f;
  const float in_term = float(next->in_tangent) * u;
  const float shape = float(std::fma(double(u1), 2.0, -1.0));
  const float tangents = float(std::fma(double(float(key->out_tangent)), double(u1), double(in_term)));
  const float weight = u1 * elapsed;
  const float rise_term = float(float(rise * shape) * u) * u;
  return float(std::fma(double(tangents), double(weight), double(rise_term))) + float(key->value);
}

// Curve::Sample (sub_82587678): the value at `time` from keys sorted by
// time; past the last key its value; on a key its value; between two keys
// Key::Interpolate (recompiled), which leaves the value in f1.
double CurveSample(Guest& g, uint32_t keys, int32_t count, double time) {
  auto key = [&](int32_t index) { return Element<AnimationKey>(keys, index); };
  if (count <= 1) {
    return float(key(0)->value);
  }
  const AnimationKey* last = key(count - 1);
  if (!(time < double(float(last->time)))) {
    return float(last->value);
  }
  int32_t next = 1;
  if (!(time < double(float(key(next)->time)))) {
    do {
      next++;
    } while (time >= double(float(key(next)->time)));
  }
  if (time == double(float(key(next)->time))) {
    return float(key(next)->value);
  }
  return KeyInterpolate(g, key(next - 1), key(next), time);
}

float SampleCurve(Guest& g, TrackSet* /*set*/, AnimationChannel* channel, float time) {
  return float(CurveSample(g, AddressOf(channel->keys), int32_t(uint32_t(channel->key_count)),
                           double(time)));
}

// The +304 set: starts from (0, 0, 1).
void TrackSetSampleFloat4(Guest& g, TrackSet* set, uint32_t index) {
  if (!set->HasSection()) {
    return;
  }
  game::AnimationTrack& track = set->Track(index);
  AnimationChannel* channel = set->Channels(index);
  auto value = [&] { return Element<TrackValue16>(set->values, index); };
  value()->x = 0.0f;
  value()->y = 0.0f;
  value()->z = 1.0f;
  for (int32_t i = 0; i < int32_t(track.channel_count); i++) {
    const float sampled = SampleCurve(g, set, channel, value()->time);
    value()->Float(channel->component) = sampled;
    channel = channel->Next();
  }
}

void TrackSetSample32(Guest& g, TrackSet* set, uint32_t index) {
  if (!set->HasSection()) {
    return;
  }
  game::AnimationTrack& track = set->Track(index);
  AnimationChannel* channel = set->Channels(index);
  TrackValue32* value = Element<TrackValue32>(set->values, index);
  value->written = 0;
  for (int32_t i = 0; i < int32_t(track.channel_count); i++) {
    const uint32_t shift = channel->component & 63;
    value->written |= shift < 32 ? 1u << shift : 0u;
    const float time = Element<TrackValue32>(set->values, index)->time;
    value->Float(channel->component) = SampleCurve(g, set, channel, time);
    channel = channel->Next();
  }
}

// Returns whether it looped.
bool AdvanceTime(TrackSet* set, uint32_t index, guest::f32_be& time, double step) {
  time = float(step + double(float(time)));
  if (float(time) > TrackSetEndTime(set, index)) {
    time = TrackSetStartTime(set, index);
    return true;
  }
  if (float(time) < TrackSetStartTime(set, index)) {
    time = TrackSetEndTime(set, index);
    return true;
  }
  return false;
}

bool TrackSetAdvance(TrackSet* set, uint32_t index, double step) {
  return AdvanceTime(set, index, Element<TrackValue16>(set->values, index)->time, step);
}

bool TrackSetAdvance32(TrackSet* set, uint32_t index, double step) {
  return AdvanceTime(set, index, Element<TrackValue32>(set->values, index)->time, step);
}

// Model::Animate
void ModelAnimate(Guest& g, game::Model* model) {
  TrackSet* float4 = &model->tracks[0];
  for (int32_t i = 0; i < int32_t(float4->Count()); i++) {
    TrackSetSampleFloat4(g, float4, i);
    if (float4->HasSection()) {
      TrackSetAdvance(float4, i, 1.0);
    }
  }
  TrackSet* set32 = &model->tracks[3];
  for (int32_t i = 0; i < int32_t(set32->Count()); i++) {
    TrackSetSample32(g, set32, i);
    if (set32->HasSection()) {
      TrackSetAdvance32(set32, i, 1.0);
    }
  }
}

// --- Skeletons ---

void SkeletonCursorView(SkeletonCursor* cursor, uint32_t section) {
  if (section == 0) {
    SkeletonCursorClear(cursor);
    return;
  }
  cursor->section = At<game::AnimationSection>(section);
  cursor->entry_count = At<i32_be>(section + offsetof(game::AnimationSection, track_count));
  cursor->entries = At<SkeletonNodeEntry>(section + offsetof(game::AnimationSection, tracks));
  cursor->start_time = cursor->section->start_time;
  cursor->unknown_16 = 0;
}




// Searches from the cursor's key pair, wrapping to the first. Clamps to the
// first and last keys.
float CursorCurveSample(Guest& g, uint32_t keys, i32_be* cursor, int32_t count, float time) {
  auto key = [&](int32_t index) { return Element<AnimationKey>(keys, index); };
  if (count <= 1) {
    return key(0)->value;
  }
  const AnimationKey* last = key(count - 1);
  if (!(time < last->time)) {
    return last->value;
  }
  if (!(time > key(0)->time)) {
    return key(0)->value;
  }
  if (*cursor <= 0 || *cursor >= count) {
    *cursor = 1;
  }
  AnimationKey* previous = key(*cursor - 1);
  AnimationKey* next = key(*cursor);
  while (previous->time > time || !(time < next->time)) {
    previous = key(*cursor);
    next = key(*cursor + 1);
    *cursor = *cursor + 1;
    if (*cursor >= count) {
      previous = key(0);
      *cursor = 1;
      next = key(1);
    }
  }
  return KeyInterpolate(g, previous, next, double(time));
}

// --- Primitive drawer ---

constexpr uint32_t kPrimitiveElements = 0x8265B04C;  // Position float3, color, texcoord float2.
constexpr uint32_t kDeclarationError = 0x8206EFCC;  // "!! CREATE VERTEX DECLARATION ERROR !!"
constexpr uint32_t kEntryPoint = 0x82001BC4;        // "main"
constexpr uint32_t kVertexProfile = 0x82001BCC;     // "vs_3_0"
constexpr uint32_t kPixelProfile = 0x82001BBC;      // "ps_3_0"
constexpr int kPrimitiveVertexShaderCount = 2;
constexpr int kPrimitivePixelShaderCount = 5;

// PrimitiveDrawer::Init's frame. The compiler reads its ninth and tenth
// arguments from +84 and +92.
constexpr uint32_t kPrimitiveInitFrame = 160;
struct PrimitiveInitFrame {
  uint8_t linkage[84];
  u32_be errors_out;
  uint8_t unknown_88[4];
  u32_be constants_out;  // 0: no constant table.
  u32_be buffers[2];     // Shader and errors; order by shader kind.
};
GUEST_OFFSET(PrimitiveInitFrame, errors_out, 84);
GUEST_OFFSET(PrimitiveInitFrame, constants_out, 92);
GUEST_OFFSET(PrimitiveInitFrame, buffers, 96);

// D3DX buffer vtable slots 3 and 2.
uint32_t BufferPointer(Guest& g, uint32_t buffer) { return g.CallVirtual(At<u32_be>(buffer), game::GpuBufferSlots::kPointer); }
void ReleaseBuffer(Guest& g, uint32_t buffer) { g.CallVirtual(At<u32_be>(buffer), game::GpuBufferSlots::kRelease); }

// Compiles with the game's D3DXCompileShader. The vertex and pixel loops
// use the two frame words the other way round.
void CompilePrimitiveShader(Guest& g, PrimitiveInitFrame* frame, PrimitiveShader* entry,
                            uint32_t profile, u32_be* shader_out, u32_be* errors_out,
                            Guest::Function* create) {
  frame->constants_out = 0;
  frame->errors_out = AddressOf(errors_out);
  const int32_t result =
      int32_t(game::D3DXCompileShader(g, uint32_t(entry->source), uint32_t(entry->length), profile,
                                shader_out, errors_out, nullptr));
  if (result < 0 && *errors_out != 0) {
    game::xapi::OutputDebugText(g, BufferPointer(g, *errors_out));  // OutputDebugStringA
    ReleaseBuffer(g, *errors_out);
  }
  if (*shader_out == 0) {
    return;  // A failed compile on a 0 frame word: the original would call through 0.
  }
  const uint32_t code = BufferPointer(g, *shader_out);
  entry->shader = g.Call(create, code);
  ReleaseBuffer(g, *shader_out);
}

// PrimitiveDrawer::Init: vtable slot 0, once at boot.
void PrimitiveDrawerInit(Guest& g, PrimitiveDrawer* drawer) {
  guest::StackFrame stack(g.ctx, kPrimitiveInitFrame);
  PrimitiveInitFrame* frame = At<PrimitiveInitFrame>(stack.Local(0));
  u32_be* declaration = At<u32_be>(drawer->declaration);
  *declaration =
      renderer::device::CreateVertexDeclaration(g, kPrimitiveElements);  // CreateVertexDeclaration
  if (*declaration == 0) {
    game::xapi::OutputDebugText(g, kDeclarationError);  // OutputDebugStringA
  }
  // The out words are the frame's: the compiler only writes them, and a
  // failed compile that leaves one unwritten hands on what the stack held,
  // as in the original.
  for (int i = 0; i < kPrimitiveVertexShaderCount; i++) {
    CompilePrimitiveShader(g, frame, Element<PrimitiveShader>(kPrimitiveVertexShaders, i),
                           kVertexProfile, &frame->buffers[1], &frame->buffers[0],
                           sub_822A7388);  // VertexShader::Create
  }
  for (int i = 0; i < kPrimitivePixelShaderCount; i++) {
    CompilePrimitiveShader(g, frame, Element<PrimitiveShader>(kPrimitivePixelShaders, i),
                           kPixelProfile, &frame->buffers[0], &frame->buffers[1],
                           sub_822A7250);  // PixelShader::Create
  }
}

// An out-of-range choice reads the entry before the table, as the game does.
void PrimitiveDrawerSetShaders(Guest& g, uint32_t device, uint32_t vertex, uint32_t pixel) {
  const uint32_t vertex_index = vertex == 0 ? 0 : vertex == 1 ? 1 : uint32_t(-1);
  const uint32_t pixel_index = pixel <= 4 ? pixel : uint32_t(-1);
  renderer::device::calls::SetVertexShader(g, device,
         Element<PrimitiveShader>(kPrimitiveVertexShaders, vertex_index)->shader);  // SetVertexShader
  renderer::device::calls::SetPixelShader(g, device,
         Element<PrimitiveShader>(kPrimitivePixelShaders, pixel_index)->shader);  // SetPixelShader
}

void PrimitiveDrawerDraw(Guest& g, PrimitiveDrawer* drawer, uint32_t device, uint32_t type,
                         uint32_t vertices, uint32_t count) {
  renderer::device::calls::SetVertexDeclaration(g, device, *At<u32_be>(drawer->declaration));  // SetVertexDeclaration
  const uint32_t to = renderer::BeginVertices(g, device, type, count, kPrimitiveVertexBytes);  // BeginVertices
  if (to == 0) {
    return;
  }
  {
    guest::ReturnAddress from(g, kPrimitiveCopyReturn);
    renderer::Memcpy(g, to, vertices, count * kPrimitiveVertexBytes);  // memcpy
  }
  renderer::EndVertices(g, device);  // EndVertices
}

}  // namespace

namespace game {

// TrackSet::ApplyMaterial (sub_82586878): the components the channels wrote
// into `out`; the fourth as 1 minus its value.
void TrackSetApplyMaterial(TrackSet* set, guest::f32_be* out, uint32_t index) {
  if (!set->HasSection()) {
    return;
  }
  const TrackValue32* value = Element<TrackValue32>(set->values, index);
  for (int i = 0; i < 3; i++) {
    if (value->written & (1u << i)) {
      out[i].raw = value->floats[i].raw;
    }
  }
  if (value->written & 8u) {
    out[3] = 1.0f - float(value->floats[3]);
  }
}

void TrackSetConstruct(TrackSet* set) {
  TrackSetClear(set);
  set->values = 0;
}

// With a count header (16-, 32- and 208-byte values); TrackSetRelease for
// the floats.
void TrackSetReleaseArray(Guest& g, TrackSet* set) {
  if (set->values != 0) {
    DeleteCountedArray(g, set->values);
  }
  set->values = 0;
}

void TrackSetRelease(Guest& g, TrackSet* set) {
  if (set->values != 0) {
    DeleteArray(g, set->values);
  }
  set->values = 0;
}

void TrackSetSetupFloat4(Guest& g, TrackSet* set, uint32_t section) {
  TrackSetReleaseArray(g, set);
  TrackSetView(set, section);
  const uint32_t count = set->Count();
  if (count == 0) {
    return;
  }
  const uint32_t values = NewCountedArray(g, count, sizeof(TrackValue16), kMaxFloat4Values);
  if (values != 0) {
    for (uint32_t i = 0; i < count; i++) {
      Element<TrackValue16>(values, i)->time = 1.0f;
    }
  }
  set->values = values;
  for (uint32_t i = 0; i < count && set->values != 0; i++) {
    Element<TrackValue16>(set->values, i)->time = TrackSetStartTime(set, -1);
  }
}

void TrackSetSetupFloat(Guest& g, TrackSet* set, uint32_t section) {
  TrackSetRelease(g, set);
  TrackSetView(set, section);
  const uint32_t count = set->Count();
  if (count == 0) {
    return;
  }
  set->values = NewArray(g, count <= kMaxFloatValues ? count * 4 : kRefusedSize);
  for (uint32_t i = 0; i < count && set->values != 0; i++) {
    *Element<guest::f32_be>(set->values, i) = TrackSetStartTime(set, -1);
  }
}

void TrackSetSetup32(Guest& g, TrackSet* set, uint32_t section) {
  TrackSetReleaseArray(g, set);
  TrackSetView(set, section);
  const uint32_t count = set->Count();
  if (count == 0) {
    return;
  }
  const uint32_t values = NewCountedArray(g, count, sizeof(TrackValue32), kMax32Values);
  if (values != 0) {
    for (uint32_t i = 0; i < count; i++) {
      Element<TrackValue32>(values, i)->floats[3] = 1.0f;
    }
  }
  set->values = values;
  for (uint32_t i = 0; i < count && set->values != 0; i++) {
    Element<TrackValue32>(set->values, i)->time = TrackSetStartTime(set, -1);
  }
}

// The per-track calls stay recompiled; never seen with tracks.
void TrackSetSetup208(Guest& g, TrackSet* set, uint32_t section) {
  TrackSetReleaseArray(g, set);
  TrackSetView(set, section);
  const uint32_t count = set->Count();
  if (count == 0) {
    return;
  }
  const uint32_t values = NewCountedArray(g, count, sizeof(TrackValue208), kMax208Values);
  if (values != 0) {
    for (uint32_t i = 0; i < count; i++) {
      for (Vector& row : Element<TrackValue208>(values, i)->rows) {
        row.w = 1.0f;
      }
    }
  }
  set->values = values;
  for (int32_t i = 0; i < int32_t(count) && set->values != 0; i++) {
    Element<TrackValue208>(set->values, i)->time = TrackSet208StartTime(set, -1);
    TrackSet208SetupTrack(set, i);
  }
}

// Skeleton::Skeleton
Skeleton* SkeletonConstruct(Guest& g, Skeleton* skeleton) {
  SkeletonBaseConstruct(g, skeleton);
  skeleton->node_values = nullptr;
  skeleton->vtable = Skeleton::kVtable;
  return skeleton;
}

void SkeletonCursorClear(SkeletonCursor* cursor) {
  cursor->start_time = 0.0f;
  cursor->section = nullptr;
  cursor->entry_count = nullptr;
  cursor->entries = nullptr;
  cursor->unknown_16 = 0;
}

// Frees what SkeletonBase::SetUp made.
void SkeletonBaseFree(Guest& g, SkeletonBase* skeleton) {
  if (skeleton->cursors.address != 0) {
    DeleteArray(g, skeleton->cursors.address);
  }
  if (skeleton->node_states.address != 0) {
    DeleteCountedArray(g, skeleton->node_states.address);
  }
  if (skeleton->bone_matrices.address != 0) {
    DeleteCountedArray(g, skeleton->bone_matrices.address);
  }
  if (skeleton->own_matrices != 0) {
    DeleteCountedArray(g, skeleton->own_matrices);
  }
  skeleton->cursors = nullptr;
  skeleton->node_states = nullptr;
  skeleton->bone_matrices = nullptr;
  skeleton->own_matrices = 0;
}

void SkeletonDestruct(Guest& g, Skeleton* skeleton) {
  skeleton->vtable = Skeleton::kVtable;
  SkeletonFreeNodeValues(g, skeleton);
  SkeletonBaseDestruct(g, skeleton);
}

uint32_t SkeletonNodeCount(Skeleton* skeleton) {
  if (skeleton->node_values.address == 0) {
    return 0;
  }
  return uint32_t(int32_t(skeleton->node_file.file->node_count));
}

// Instance 0's cursor; node value x and z the entry's time, y its +16.
void SkeletonLoadNodeValues(Skeleton* skeleton, uint32_t section) {
  if (skeleton->node_values.address == 0) {
    return;
  }
  SkeletonCursorView(skeleton->cursors.get(), section);
  if (!skeleton->cursors->HasSection()) {
    return;
  }
  SkeletonNodeEntry* entry = skeleton->cursors->entries.get();
  for (int32_t i = 0; i < *skeleton->cursors->entry_count; i++, entry++) {
    Vector& value = *skeleton->Value(entry->node);
    const float time = entry->time;
    value.x = time;
    value.y = entry->unknown_16;
    value.z = time;
  }
}

// Samples each node at its value's z.
void SkeletonApplyAnimation(Guest& g, Skeleton* skeleton) {
  SkeletonCursor* cursor = skeleton->cursors.get();
  if (!cursor->HasSection()) {
    return;
  }
  SkeletonNodeEntry* entry = cursor->entries.get();
  for (int32_t i = 0; i < *skeleton->cursors->entry_count; i++, entry++) {
    cursor = skeleton->cursors.get();
    const uint32_t channels_offset = Element<SkeletonNodeEntry>(cursor->entries.address, i)->channels_offset;
    const float time = skeleton->Value(entry->node)->z;
    NodeState& state = *skeleton->State(entry->node);
    AnimationChannel* channel = At<AnimationChannel>(cursor->section.address + channels_offset);
    for (int32_t c = 0; c < entry->channel_count; c++) {
      const uint32_t component = channel->component;
      state.Float(component) = CursorCurveSample(g, AddressOf(channel->keys), state.Cursor(component),
                                                 int32_t(channel->key_count), time);
      channel = channel->Next();
    }
  }
}

// Skeleton::UpdateMatrices
void SkeletonUpdateMatrices(Guest& g, Skeleton* skeleton) {
  if (skeleton->node_values.address != 0) {
    game::SkeletonUpdateNodeMatrices(g, skeleton);
  }
}

void SkeletonBaseDestruct(Guest& g, SkeletonBase* skeleton) {
  skeleton->vtable = SkeletonBase::kVtable;
  SkeletonBaseFree(g, skeleton);
}

void SkeletonFreeNodeValues(Guest& g, Skeleton* skeleton) {
  if (skeleton->node_values.address != 0) {
    DeleteArray(g, skeleton->node_values.address);
  }
  skeleton->node_values = nullptr;
}

void SkeletonBaseConstruct(Guest& g, SkeletonBase* skeleton) {
  skeleton->vtable = SkeletonBase::kVtable;
  skeleton->matrix.right.w = 1.0f;
  skeleton->matrix.up.w = 1.0f;
  skeleton->matrix.forward.w = 1.0f;
  skeleton->matrix.position.w = 1.0f;
  ConstructXactWaveEntry(&skeleton->node_file);  // Clears the view's first word.
  skeleton->matrix = game::Matrix{{1.0f, 0.0f, 0.0f, 0.0f},
                                  {0.0f, 1.0f, 0.0f, 0.0f},
                                  {0.0f, 0.0f, 1.0f, 0.0f},
                                  {0.0f, 0.0f, 0.0f, 1.0f}};
  skeleton->cursors = nullptr;
  skeleton->own_matrices = 0;
  skeleton->node_states = nullptr;
  skeleton->bone_states = nullptr;
  skeleton->bone_matrices = nullptr;
  skeleton->matrices = 0;
  skeleton->stepped = 0;
  skeleton->root_index = 0;
  skeleton->instance_count = 0;
}


// --- Vector tests ---

// sub_8257F7E8: the axis (0 x, 1 y, 2 z) of the vector's largest magnitude;
// ties go to the later axis.
uint32_t LargestAxis(const Vector* v) {
  const float x = std::fabs(float(v->x));
  const float y = std::fabs(float(v->y));
  if (x > y) {
    return x > std::fabs(float(v->z)) ? 0 : 2;
  }
  return y > std::fabs(float(v->z)) ? 1 : 2;
}

// sub_8257F830: whether the two directions are parallel (either way): the
// dot of the normalized vectors (the vector unit's) within `tolerance` of 1
// in magnitude.
bool Parallel(guest::Guest& g, const Vector* a, const Vector* b, double tolerance) {
  vu::VectorFloats(g);
  const vu::Vec unit_b = vu::Normalize(vu::Load(*b));
  const vu::Vec unit_a = vu::Normalize(vu::Load(*a));
  const float dot = vu::X(vu::Dot3(unit_a, unit_b));
  vu::ScalarFloats(g);
  const float magnitude = std::fabs(dot);
  if (magnitude > 1.0f) {
    return !(double(magnitude - 1.0f) > tolerance);
  }
  return !(double(1.0f - magnitude) > tolerance);
}


// --- Quaternions ---

namespace {

constexpr float kShortAxis = 1e-5f;  // 0x82002A20: shorter axes count as none.

using game::vu::Cross;

float MultiplyAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }

// x^2 + y^2 + z^2 with the scalar unit's fused steps, y's first.
float LengthSquaredYXZ(const Vector& v) {
  return MultiplyAdd(v.z, v.z, MultiplyAdd(v.x, v.x, v.y * v.y));
}

// The vector unit loads and stores 16-byte aligned.
Vector* AlignedVector(const Vector* v) { return At<Vector>(AddressOf(v) & ~0xFu); }

}  // namespace

// sub_8257FDB0: the rotation by `angle` radians about the axis (normalized
// first) as a quaternion (x, y, z, w); no rotation for an axis of no length.
Vector* QuaternionAroundAxis(Guest& g, Vector* out, const Vector* axis, double angle) {
  vu::ScalarFloats(g);
  if (!(LengthSquaredYXZ(*axis) > kShortAxis)) {
    out->x = 0.0f;
    out->y = 0.0f;
    out->z = 0.0f;
    out->w = 1.0f;
    return out;
  }
  const float half = float(angle * double(0.5f));
  float sine, cosine;
  SinCos(double(half), &sine, &cosine);
  vu::VectorFloats(g);
  Vector unit;
  vu::Store(unit, vu::Normalize(vu::Load(*AlignedVector(axis))));
  const vu::Vec axis_and_one = vu::Make(unit.x, unit.y, unit.z, 1.0f);
  vu::Store(*AlignedVector(out), vu::Multiply(axis_and_one, vu::Make(sine, sine, sine, cosine)));
  return out;
}

// sub_8257FEB0: the shortest rotation turning direction `from` onto `to`
// as a quaternion: about from x to by the angle between them. Opposite
// directions turn about an axis square to `from`; no rotation when either
// has no length.
Vector* QuaternionBetween(Guest& g, Vector* out, const Vector* from, const Vector* to) {
  constexpr uint32_t kFrameBytes = 176;
  constexpr uint32_t kAxisOffset = 80;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  vu::ScalarFloats(g);
  out->x = 0.0f;
  out->y = 0.0f;
  out->z = 0.0f;
  out->w = 1.0f;
  const float from_length = float(std::sqrt(double(LengthSquaredYXZ(*from))));
  const float to_length = float(std::sqrt(double(LengthSquaredYXZ(*to))));
  const float lengths = from_length * to_length;
  if (!(std::fabs(lengths) > kShortAxis)) {
    return out;
  }
  vu::VectorFloats(g);
  const float dot = vu::X(vu::Dot3(vu::Load(*AlignedVector(from)), vu::Load(*AlignedVector(to))));
  vu::ScalarFloats(g);
  const float cosine = dot / lengths;
  float clamped = cosine;
  if (cosine < -1.0f) {
    clamped = -1.0f;
  } else if (cosine > 1.0f) {
    clamped = 1.0f;
  }
  const float angle = float(crt::ArcCos(g, double(clamped)));
  Vector* axis = At<Vector>(frame.Local(kAxisOffset));
  vu::VectorFloats(g);
  vu::Store(*axis, Cross(vu::Load(*AlignedVector(from)), vu::Load(*AlignedVector(to))));
  vu::ScalarFloats(g);
  if (cosine < 0.0f) {
    const float axis_length = float(std::sqrt(double(MultiplyAdd(axis->x, axis->x,
                                                                 MultiplyAdd(axis->y, axis->y, axis->z * axis->z)))));
    if (axis_length < kShortAxis) {
      // Opposite: any axis square to `from`, its largest element swapped with the next.
      const uint32_t largest = LargestAxis(from);
      const uint32_t next = (largest + 1) % 3;
      const uint32_t last = (largest + 2) % 3;
      const f32_be* from_elements = &from->x;
      f32_be* axis_elements = &axis->x;
      const float next_value = from_elements[next];
      const float largest_value = from_elements[largest];
      axis_elements[largest] = -next_value;
      axis_elements[next] = largest_value;
      axis_elements[last] = 0.0f;
    }
  }
  return QuaternionAroundAxis(g, out, axis, double(angle));
}

}  // namespace game

#define SBX_ANIMATION_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// --- Track sets ---

// TrackSet::TrackSet
extern "C" GUEST_FUNC(sub_825866D8) {
  SBX_ANIMATION_FALLBACK(sub_825866D8)
  game::TrackSetConstruct(At<TrackSet>(ctx.r3.u32));
}

// TrackSet::Clear
extern "C" GUEST_FUNC(sub_82587638) {
  SBX_ANIMATION_FALLBACK(sub_82587638)
  TrackSetClear(At<TrackSet>(ctx.r3.u32));
}

// TrackSet::View
extern "C" GUEST_FUNC(sub_825876E0) {
  SBX_ANIMATION_FALLBACK(sub_825876E0)
  TrackSetView(At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

// TrackSet::Count
extern "C" GUEST_FUNC(sub_82587658) {
  SBX_ANIMATION_FALLBACK(sub_82587658)
  ctx.r3.u64 = At<TrackSet>(ctx.r3.u32)->Count();
}

// TrackSet::StartTime
extern "C" GUEST_FUNC(sub_8258BE30) {
  SBX_ANIMATION_FALLBACK(sub_8258BE30)
  ctx.f1.f64 = double(TrackSetStartTime(At<TrackSet>(ctx.r3.u32), ctx.r4.s32));
}

// TrackSet::ReleaseArray and Release
extern "C" GUEST_FUNC(sub_82587120) {
  SBX_ANIMATION_FALLBACK(sub_82587120)
  game::TrackSetReleaseArray(g, At<TrackSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_825872B8) {
  SBX_ANIMATION_FALLBACK(sub_825872B8)
  game::TrackSetRelease(g, At<TrackSet>(ctx.r3.u32));
}

// TrackSet::SetupFloat4, SetupFloat, Setup32 and Setup208
extern "C" GUEST_FUNC(sub_82587538) {
  SBX_ANIMATION_FALLBACK(sub_82587538)
  game::TrackSetSetupFloat4(g, At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82587318) {
  SBX_ANIMATION_FALLBACK(sub_82587318)
  game::TrackSetSetupFloat(g, At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82586900) {
  SBX_ANIMATION_FALLBACK(sub_82586900)
  game::TrackSetSetup32(g, At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82587180) {
  SBX_ANIMATION_FALLBACK(sub_82587180)
  game::TrackSetSetup208(g, At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

// TrackSet::SampleFloat4 and Sample32
extern "C" GUEST_FUNC(sub_825873B8) {
  SBX_ANIMATION_FALLBACK(sub_825873B8)
  TrackSetSampleFloat4(g, At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82586710) {
  SBX_ANIMATION_FALLBACK(sub_82586710)
  TrackSetSample32(g, At<TrackSet>(ctx.r3.u32), ctx.r4.u32);
}

// TrackSet::Advance and Advance32
extern "C" GUEST_FUNC(sub_82587498) {
  SBX_ANIMATION_FALLBACK(sub_82587498)
  TrackSet* set = At<TrackSet>(ctx.r3.u32);
  ctx.r3.u64 = set->HasSection() && TrackSetAdvance(set, ctx.r4.u32, ctx.f1.f64) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_825867D8) {
  SBX_ANIMATION_FALLBACK(sub_825867D8)
  TrackSet* set = At<TrackSet>(ctx.r3.u32);
  ctx.r3.u64 = set->HasSection() && TrackSetAdvance32(set, ctx.r4.u32, ctx.f1.f64) ? 1 : 0;
}

// Model::Animate (sub_8257A460): not an override, since subtick's wrapper in
// subtick/per_frame_logic.cpp owns the address and calls this.
// r3 the vector.
extern "C" GUEST_FUNC(sub_8257F7E8) {
  SBX_ANIMATION_FALLBACK(sub_8257F7E8)
  (void)g;
  ctx.r3.u64 = game::LargestAxis(At<game::Vector>(ctx.r3.u32));
}

// r3 and r4 the vectors, f1 the tolerance.
extern "C" GUEST_FUNC(sub_8257F830) {
  SBX_ANIMATION_FALLBACK(sub_8257F830)
  ctx.r3.u64 = game::Parallel(g, At<game::Vector>(ctx.r3.u32), At<game::Vector>(ctx.r4.u32), ctx.f1.f64)
                   ? 1
                   : 0;
}

// Key::Interpolate: r3 the key, r4 the next, f1 the time; the value in f1.
extern "C" GUEST_FUNC(sub_8258BE78) {
  SBX_ANIMATION_FALLBACK(sub_8258BE78)
  ctx.f1.f64 = double(KeyInterpolate(g, At<AnimationKey>(ctx.r3.u32), At<AnimationKey>(ctx.r4.u32), ctx.f1.f64));
}

// Model::Animate (sub_8257A460), from subtick's wrapper.
void game::AnimateModel(Guest& g, Model* model) { ModelAnimate(g, model); }

// --- Skeletons ---

// SkeletonBase::SkeletonBase
extern "C" GUEST_FUNC(sub_8257F918) {
  SBX_ANIMATION_FALLBACK(sub_8257F918)
  SkeletonBase* skeleton = At<SkeletonBase>(ctx.r3.u32);
  SkeletonBaseConstruct(g, skeleton);
  ctx.r3.u64 = AddressOf(skeleton);
}

// Skeleton::Skeleton
extern "C" GUEST_FUNC(sub_8257EEF0) {
  SBX_ANIMATION_FALLBACK(sub_8257EEF0)
  ctx.r3.u64 = AddressOf(game::SkeletonConstruct(g, At<Skeleton>(ctx.r3.u32)));
}

// Skeleton::~Skeleton and SkeletonBase::~SkeletonBase
extern "C" GUEST_FUNC(sub_8257F180) {
  SBX_ANIMATION_FALLBACK(sub_8257F180)
  game::SkeletonDestruct(g, At<Skeleton>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82580088) {
  SBX_ANIMATION_FALLBACK(sub_82580088)
  SkeletonBaseDestruct(g, At<SkeletonBase>(ctx.r3.u32));
}

// Skeleton's and SkeletonBase's deleting destructors (vtable slot 0): r4 the
// flags (1 frees it).
extern "C" GUEST_FUNC(sub_8257F398) {
  SBX_ANIMATION_FALLBACK(sub_8257F398)
  Skeleton* skeleton = At<Skeleton>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  game::SkeletonDestruct(g, skeleton);
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, skeleton);  // operator delete
  }
  ctx.r3.u64 = AddressOf(skeleton);
}

extern "C" GUEST_FUNC(sub_82580D00) {
  SBX_ANIMATION_FALLBACK(sub_82580D00)
  SkeletonBase* skeleton = At<SkeletonBase>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  SkeletonBaseDestruct(g, skeleton);
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, skeleton);  // operator delete
  }
  ctx.r3.u64 = AddressOf(skeleton);
}

// SkeletonBase::Free
extern "C" GUEST_FUNC(sub_8257FA00) {
  SBX_ANIMATION_FALLBACK(sub_8257FA00)
  game::SkeletonBaseFree(g, At<Skeleton>(ctx.r3.u32));
}

// Skeleton::FreeNodeValues
extern "C" GUEST_FUNC(sub_8257EF38) {
  SBX_ANIMATION_FALLBACK(sub_8257EF38)
  SkeletonFreeNodeValues(g, At<Skeleton>(ctx.r3.u32));
}

// Skeleton::LoadNodeValues
extern "C" GUEST_FUNC(sub_8257EF98) {
  SBX_ANIMATION_FALLBACK(sub_8257EF98)
  game::SkeletonLoadNodeValues(At<Skeleton>(ctx.r3.u32), ctx.r4.u32);
}

// SkeletonCursor::Clear
extern "C" GUEST_FUNC(sub_825877D8) {
  SBX_ANIMATION_FALLBACK(sub_825877D8)
  game::SkeletonCursorClear(At<SkeletonCursor>(ctx.r3.u32));
}

// SkeletonCursor::View
extern "C" GUEST_FUNC(sub_82587800) {
  SBX_ANIMATION_FALLBACK(sub_82587800)
  SkeletonCursorView(At<SkeletonCursor>(ctx.r3.u32), ctx.r4.u32);
}

// Skeleton::NodeCount
extern "C" GUEST_FUNC(sub_8257F038) {
  SBX_ANIMATION_FALLBACK(sub_8257F038)
  ctx.r3.u64 = game::SkeletonNodeCount(At<Skeleton>(ctx.r3.u32));
}

// Skeleton::UpdateMatrices
extern "C" GUEST_FUNC(sub_8257F058) {
  SBX_ANIMATION_FALLBACK(sub_8257F058)
  game::SkeletonUpdateMatrices(g, At<Skeleton>(ctx.r3.u32));
}

// Skeleton::ApplyAnimation
extern "C" GUEST_FUNC(sub_8257F070) {
  SBX_ANIMATION_FALLBACK(sub_8257F070)
  game::SkeletonApplyAnimation(g, At<Skeleton>(ctx.r3.u32));
}

// CursorCurve::Sample: r4 the keys, r5 the cursor word, r6 the key count.
extern "C" GUEST_FUNC(sub_82587858) {
  SBX_ANIMATION_FALLBACK(sub_82587858)
  const float time = float(ctx.f1.f64);
  const float value = CursorCurveSample(g, ctx.r4.u32, At<i32_be>(ctx.r5.u32), ctx.r6.s32, time);
  ctx.f1.f64 = double(value);
}

// --- Primitive drawer ---

// PrimitiveDrawer::PrimitiveDrawer
PrimitiveDrawer* game::ConstructPrimitiveDrawer(Guest& g, PrimitiveDrawer* drawer) {
  drawer->vtable = PrimitiveDrawer::kVtable;
  drawer->declaration = memory::OperatorNew(g, 4u);
  return drawer;
}

extern "C" GUEST_FUNC(sub_82586A60) {
  SBX_ANIMATION_FALLBACK(sub_82586A60)
  ctx.r3.u64 = AddressOf(game::ConstructPrimitiveDrawer(g, At<PrimitiveDrawer>(ctx.r3.u32)));
}

// PrimitiveDrawer::Init
extern "C" GUEST_FUNC(sub_82586B20) {
  SBX_ANIMATION_FALLBACK(sub_82586B20)
  PrimitiveDrawerInit(g, At<PrimitiveDrawer>(ctx.r3.u32));
}

// PrimitiveDrawer::SetShaders (vtable slot 2)
extern "C" GUEST_FUNC(sub_82586D98) {
  SBX_ANIMATION_FALLBACK(sub_82586D98)
  PrimitiveDrawerSetShaders(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// PrimitiveDrawer::Draw (vtable slot 3)
extern "C" GUEST_FUNC(sub_82586E88) {
  SBX_ANIMATION_FALLBACK(sub_82586E88)
  PrimitiveDrawer* drawer = At<PrimitiveDrawer>(ctx.r3.u32);
  const uint32_t device = ctx.r4.u32;
  const uint32_t type = ctx.r5.u32;
  const uint32_t vertices = ctx.r6.u32;
  const uint32_t count = ctx.r7.u32;
  PrimitiveDrawerDraw(g, drawer, device, type, vertices, count);
}

// RecordClear
extern "C" GUEST_FUNC(sub_82586FC0) {
  SBX_ANIMATION_FALLBACK(sub_82586FC0)
  PadRecord* record = At<PadRecord>(ctx.r3.u32);
  record->unknown_0 = 0.0f;
  record->unknown_4[0] = 0;
  record->unknown_4[1] = 0;
}

// --- The primitive drawer's other virtuals (vtable 0x8206EFB4) ---

namespace {

// Slot 1: the declaration and the shaders released (left in place).
void PrimitiveDrawerRelease(Guest& g, PrimitiveDrawer* drawer) {
  if (const uint32_t declaration = *At<u32_be>(drawer->declaration)) {
    renderer::device::Release(
        g, At<renderer::device::ResourceHeader>(declaration));  // Resource::Release
  }
  for (int i = 0; i < kPrimitiveVertexShaderCount; i++) {
    if (const uint32_t shader = Element<PrimitiveShader>(kPrimitiveVertexShaders, i)->shader) {
      renderer::device::Release(g, At<renderer::device::ResourceHeader>(shader));
    }
  }
  for (int i = 0; i < kPrimitivePixelShaderCount; i++) {
    if (const uint32_t shader = Element<PrimitiveShader>(kPrimitivePixelShaders, i)->shader) {
      renderer::device::Release(g, At<renderer::device::ResourceHeader>(shader));
    }
  }
}

// Slot 4: indexed vertices (24 bytes each) and 16-bit indices (format 1)
// or 32-bit ones, copied into the device's buffers. Begin's out words are
// on the original's frame.
void PrimitiveDrawerDrawIndexed(Guest& g, PrimitiveDrawer* drawer, uint32_t device, uint32_t type,
                                uint32_t vertices, uint32_t vertex_count, uint32_t indices,
                                uint32_t index_count, uint32_t index_format) {
  constexpr uint32_t kIndex16Format = 1;
  constexpr uint32_t kIndex32Format = 6;
  renderer::device::calls::SetVertexDeclaration(g, device, *At<u32_be>(drawer->declaration));  // SetVertexDeclaration
  guest::StackFrame frame(g.ctx, 176);
  const uint32_t vertex_to = frame.Local(96);
  const uint32_t index_to = frame.Local(100);
  *At<u32_be>(vertex_to) = 0;
  *At<u32_be>(index_to) = 0;
  const bool short_indices = int32_t(index_format) == 1;
  const uint32_t failed = renderer::BeginIndexedVertices(
      g, device, type, 0u, vertex_count, index_count,
      short_indices ? kIndex16Format : kIndex32Format, kPrimitiveVertexBytes, index_to, vertex_to,
      0x82586EF8);  // BeginIndexedVertices, from PrimitiveDrawer::DrawIndexed
  if (failed != 0) {
    return;
  }
  renderer::Memcpy(g, uint32_t(*At<u32_be>(vertex_to)), vertices,
         vertex_count * kPrimitiveVertexBytes);  // memcpy (wrapped)
  renderer::Memcpy(g, uint32_t(*At<u32_be>(index_to)), indices,
         (short_indices ? 2 : 4) * index_count);
  renderer::EndVertices(g, device);  // EndVertices
}

}  // namespace

// DebugPrintf (sub_82586A00): formatted into a 4,112-byte buffer on its
// frame (vsprintf) and printed. The variable arguments are spilled into the
// caller's frame, as the original does.
uint32_t game::DebugPrintWords(Guest& g, uint32_t format, const uint64_t* words, uint32_t count) {
  PPCContext& ctx = g.ctx;
  for (uint32_t i = 0; i < count; i++) {
    *At<guest::be<uint64_t>>(ctx.r1.u32 + 24 + 8 * i) = words[i];
  }
  const uint32_t arguments = ctx.r1.u32 + 24;
  guest::StackFrame frame(ctx, 4208);
  const uint32_t text = frame.Local(96);
  *At<u32_be>(frame.Local(80)) = arguments;
  game::crt::FormatToBuffer(g, text, format, arguments);  // vsprintf
  game::xapi::OutputDebugText(g, text);                     // OutputDebugStringA
  return ctx.r3.u32;
}

// PrimitiveDrawer::~PrimitiveDrawer: its 4-byte block freed.
void game::DestructPrimitiveDrawer(Guest& g, PrimitiveDrawer* drawer) {
  drawer->vtable = PrimitiveDrawer::kVtable;
  memory::OperatorDelete(g, uint32_t(drawer->declaration));
}

extern "C" GUEST_FUNC(sub_82586AA8) {
  SBX_ANIMATION_FALLBACK(sub_82586AA8)
  game::DestructPrimitiveDrawer(g, At<PrimitiveDrawer>(ctx.r3.u32));
}

// Slot 5, the deleting destructor: r4 the flags.
extern "C" GUEST_FUNC(sub_82586AC0) {
  SBX_ANIMATION_FALLBACK(sub_82586AC0)
  PrimitiveDrawer* drawer = At<PrimitiveDrawer>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  drawer->vtable = PrimitiveDrawer::kVtable;
  game::memory::OperatorDelete(g, uint32_t(drawer->declaration));  // operator delete
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, drawer);
  }
  ctx.r3.u64 = AddressOf(drawer);
}

// PrimitiveDrawer::Release (slot 1)
extern "C" GUEST_FUNC(sub_82586CF8) {
  SBX_ANIMATION_FALLBACK(sub_82586CF8)
  PrimitiveDrawerRelease(g, At<PrimitiveDrawer>(ctx.r3.u32));
}

// PrimitiveDrawer::DrawIndexed (slot 4): r4 the device, r5 the type, r6 the
// vertices, r7 their count, r8 the indices, r9 their count, r10 the format.
extern "C" GUEST_FUNC(sub_82586EF8) {
  SBX_ANIMATION_FALLBACK(sub_82586EF8)
  PrimitiveDrawerDrawIndexed(g, At<PrimitiveDrawer>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                             ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32);
}

extern "C" GUEST_FUNC(sub_82586A00) {
  SBX_ANIMATION_FALLBACK(sub_82586A00)
  const uint64_t words[] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64,
                            ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  game::DebugPrintWords(g, ctx.r3.u32, words, 7);
}

// Curve::Sample: r4 the keys, r5 their count, f1 the time; f1 back.
extern "C" GUEST_FUNC(sub_82587678) {
  SBX_ANIMATION_FALLBACK(sub_82587678)
  ctx.f1.f64 = CurveSample(g, ctx.r4.u32, ctx.r5.s32, ctx.f1.f64);
}

// TrackSet::ApplyMaterial: r4 the four floats, r5 the track.
extern "C" GUEST_FUNC(sub_82586878) {
  SBX_ANIMATION_FALLBACK(sub_82586878)
  game::TrackSetApplyMaterial(At<TrackSet>(ctx.r3.u32), At<f32_be>(ctx.r4.u32), ctx.r5.u32);
}

// TrackSet208::StartTime: r4 the track or -1; f1 back.
extern "C" GUEST_FUNC(sub_8258BDC8) {
  SBX_ANIMATION_FALLBACK(sub_8258BDC8)
  ctx.f1.f64 = double(TrackSet208StartTime(At<TrackSet>(ctx.r3.u32), ctx.r4.s32));
}

// TrackSet208::Track: r4 the track; 0 without a section.
extern "C" GUEST_FUNC(sub_8258BE08) {
  SBX_ANIMATION_FALLBACK(sub_8258BE08)
  ctx.r3.u64 = AddressOf(TrackSet208Track(At<TrackSet>(ctx.r3.u32), ctx.r4.s32));
}

// TrackSet208::SetupTrack: r4 the track.
extern "C" GUEST_FUNC(sub_82587020) {
  SBX_ANIMATION_FALLBACK(sub_82587020)
  TrackSet208SetupTrack(At<TrackSet>(ctx.r3.u32), ctx.r4.s32);
}

// Quaternion::FromAxisAngle: r3 out, r4 the axis, f1 the angle; r3 out.
extern "C" GUEST_FUNC(sub_8257FDB0) {
  SBX_ANIMATION_FALLBACK(sub_8257FDB0)
  ctx.r3.u64 = AddressOf(game::QuaternionAroundAxis(g, At<game::Vector>(ctx.r3.u32), At<game::Vector>(ctx.r4.u32),
                                                       ctx.f1.f64));
}

// Quaternion::Between: r3 out, r4 from, r5 to; r3 out.
extern "C" GUEST_FUNC(sub_8257FEB0) {
  SBX_ANIMATION_FALLBACK(sub_8257FEB0)
  ctx.r3.u64 = AddressOf(game::QuaternionBetween(g, At<game::Vector>(ctx.r3.u32), At<game::Vector>(ctx.r4.u32),
                                                  At<game::Vector>(ctx.r5.u32)));
}
