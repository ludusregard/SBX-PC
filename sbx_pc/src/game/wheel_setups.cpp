// The wheels' set-ups (--native_second_set): a tire's sizes on every rim, the
// morph weights a rim size and tire make, and the tires', rims' and brakes'
// points and mesh morphs (WheelPoints::SetUpTire, SetUpRimA, SetUpRimB and
// SetUpBrakes).

#include "base/settings.h"
#include "game/load_poll.h"
#include "game/model.h"
#include "game/scene.h"
#include "game/scene_points.h"
#include "game/vector_unit.h"
#include "hooks/native_calls.h"

#include <cmath>

SBX_SETTING_DECLARE(bool, native_second_set);

namespace {

using game::TirePoints;
using game::TireSize;
using guest::At;
using guest::f32_be;
using guest::Guest;

// A whole number as the game converts it (to 64 bits, then to float).
float ToFloat(int32_t value) { return float(double(int64_t(value))); }

// The table's entry for a rim, its address worked out as the game's (a rim
// outside the table reaches past it).
TireSize& SizeFor(TireSize* sizes, int32_t index) {
  return *At<TireSize>(guest::AddressOf(sizes) + uint32_t(index) * uint32_t(sizeof(TireSize)));
}
const TireSize& SizeFor(const TireSize* sizes, int32_t index) { return SizeFor(const_cast<TireSize*>(sizes), index); }

// The tire on one rim (12 to 23 inches) with its width and aspect ratio, then
// the same tire's sizes on every other rim: the overall diameter kept, the
// sidewall taking up the difference.
void FillTireSizes(Guest& g, TireSize* sizes, int32_t rim, const f32_be* width, double aspect_ratio) {
  g.ctx.fpscr.disableFlushMode();  // Float math as the generated code's.
  constexpr float kPercent = 0.01f;          // 0x820021EC
  constexpr float kMillimetersPerInch = 25.4f;  // 0x82002CEC
  const int32_t index = rim - TirePoints::kSmallestRim;
  TireSize& tire = SizeFor(sizes, index);
  const float tire_width = *width;
  const float sidewall = float(aspect_ratio * double(kPercent)) * tire_width;
  tire.width = tire_width;
  tire.sidewall = sidewall;
  tire.aspect_ratio = float(aspect_ratio);
  const float rim_diameter = ToFloat(rim) * kMillimetersPerInch;
  tire.rim_diameter = rim_diameter;
  const float diameter = float(std::fma(double(sidewall), 2.0, double(rim_diameter)));
  tire.diameter = diameter;

  for (int32_t i = 0; i < TirePoints::kRimSizes; i++) {
    TireSize& other = sizes[i];
    const float other_width = *width;
    other.width = other_width;
    if (i == index) {
      continue;
    }
    other.diameter = diameter;
    const float other_rim = ToFloat(i + TirePoints::kSmallestRim) * kMillimetersPerInch;
    other.rim_diameter = other_rim;
    const float other_sidewall = (diameter - other_rim) * 0.5f;
    other.sidewall = other_sidewall;
    other.aspect_ratio = float(other_sidewall / other_width) * 100.0f;
  }
}

// The tire's morph weights for a rim (12 to 23 inches): the rim's eighths of
// the way from 12 inches, the width's and sidewall's hundredths of a
// millimeter past 155 and 50, and 0; also the rim weight alone and the half
// width past 155 in meters.
void TireMorphWeights(Guest& g, int32_t rim, const TireSize* sizes, f32_be* weights, f32_be* rim_weight,
                      f32_be* half_width_offset) {
  g.ctx.fpscr.disableFlushMode();  // Float math as the generated code's.
  constexpr float kBaseWidth = 155.0f;     // 0x82006610
  constexpr float kBaseSidewall = 50.0f;   // 0x82002534
  constexpr double kHundredth = 0.01;      // 0x82006608 (a double)
  const int32_t index = rim - TirePoints::kSmallestRim;
  const TireSize& tire = SizeFor(sizes, index);
  const float rim_step = ToFloat(index) * 0.125f;
  weights[0] = rim_step;
  weights[1] = float(double(float(tire.width) - kBaseWidth) * kHundredth);
  const float sidewall_step = float(tire.sidewall) - kBaseSidewall;
  weights[3] = 0.0f;
  weights[2] = float(double(sidewall_step) * kHundredth);
  *rim_weight = rim_step;
  *half_width_offset = float((float(tire.width) - kBaseWidth) * 0.5f) * 0.001f;
}

// --- The wheels' set-ups ---

using game::BrakePoints;
using game::Model;
using game::Morph;
using game::PointRecord;
using game::RimPoints;
using game::Vector;
using game::WheelsRecord;
using guest::AddressOf;
using guest::i32_be;
using guest::u32_be;
namespace vu = game::vu;

// A tire choice: rim (inches), width (millimeters) and aspect ratio (percent).
// The wheels record's own front and rear choices have the same layout (rim -1:
// the car's stock tire).
struct TireSpec {
  i32_be rim;
  f32_be width;
  f32_be aspect_ratio;
};
GUEST_SIZE(TireSpec, 12);

// Each car's stock tires (kCarTires).
struct CarTires {
  TireSpec front;
  TireSpec rear;
};
GUEST_SIZE(CarTires, 24);

// Each car's stock wheels (kCarWheels): its rim size first.
struct CarWheels {
  i32_be rim;
  uint8_t unknown_4[40];
};
GUEST_SIZE(CarWheels, 44);

constexpr uint32_t kCarTires = 0x82003ED8;   // CarTires by car number,
constexpr uint32_t kCarWheels = 0x82004490;  // CarWheels by car number,
constexpr uint32_t kTableCars = 45;          // each table's first section: the kind 3 cars' follows.
constexpr uint32_t kKindThree = 3;           // WheelsRecord::unknown_0
constexpr float kCaliperStep = 1.0f / 9.0f;  // 0x82006614
constexpr float kBrakeBrightness = 1.0f;      // 0x82000A20

template <typename Entry>
const Entry& CarEntry(uint32_t table, uint32_t car) {
  return *At<Entry>(table + car * uint32_t(sizeof(Entry)));
}

// The car's number (a word the tire points to).
uint32_t CarNumber(const TirePoints* tire) { return *At<u32_be>(tire->unknown_0[1]); }
const WheelsRecord& RecordOf(uint32_t address) { return *At<WheelsRecord>(address); }
// The record's tire choice for one end.
const TireSpec& RecordTire(const WheelsRecord& record, bool front) {
  return *At<TireSpec>(AddressOf(front ? &record.unknown_44 : &record.unknown_56));
}
// Nonzero: the wheels' meshes are left as they are (no morphs).
bool MorphsOff(const WheelsRecord& record) { return record.unknown_4[1] != 0; }

// The tire on one end: the record's choice, or the car's stock tire.
const TireSpec& TireFor(const TirePoints* tire, bool front) {
  const WheelsRecord& record = RecordOf(tire->unknown_0[2]);
  const TireSpec& choice = RecordTire(record, front);
  if (choice.rim != -1) {
    return choice;
  }
  uint32_t car = CarNumber(tire);
  if (record.unknown_0 == kKindThree) {
    car += kTableCars;
  }
  const CarTires& stock = CarEntry<CarTires>(kCarTires, car);
  return front ? stock.front : stock.rear;
}

// The rim size the tire's morph weights are for: the record's choice, or the
// car's stock rim (plus the record's rim step for the end, kind 3 cars aside).
int32_t MorphRimFor(const TirePoints* tire, bool front) {
  const WheelsRecord& record = RecordOf(tire->unknown_0[2]);
  const TireSpec& choice = RecordTire(record, front);
  if (choice.rim != -1) {
    return choice.rim;
  }
  if (record.unknown_0 == kKindThree) {
    return CarEntry<CarWheels>(kCarWheels, CarNumber(tire) + kTableCars).rim;
  }
  const uint32_t step = front ? record.unknown_68[1] : record.unknown_68[2];
  return int32_t(uint32_t(CarEntry<CarWheels>(kCarWheels, CarNumber(tire)).rim) + step);
}

// The car's two tire positions for one end.
void CopyTirePositions(Vector* to, uint32_t positions, bool front) {
  const Vector* from = At<Vector>(positions) + (front ? 0 : 2);
  to[0] = from[0];
  to[1] = from[1];
}

// Where a set-up keeps a morph's two page words on its stack, and which of
// them it clears after freeing.
struct MorphPages {
  enum Cleared { kNone, kFirst, kBoth };
  uint32_t first;
  uint32_t second;
  Cleared cleared;
};

// One mesh morphed in place: its two vertex streams blended toward the targets
// by their weights into fresh pages (Morph::SetUp and Run), copied back over
// the mesh's streams, and the pages freed. `second_copy_size_slip`: the second
// stream copied with the first's size (a slip in the game's code, kept).
void MorphMesh(Guest& g, uint32_t model_address, const i32_be& mesh, uint32_t morph_address, uint32_t targets,
               uint32_t weights, uint32_t count, const MorphPages& pages, bool second_copy_size_slip = false) {
  Model* model = At<Model>(model_address);
  u32_be* first = At<u32_be>(pages.first);
  u32_be* second = At<u32_be>(pages.second);
  const uint32_t first_size = model->MeshAt(uint32_t(int32_t(mesh)))->stream_size;
  const uint32_t second_size = model->MeshAt(uint32_t(int32_t(mesh)))->stream2_size;
  g.Call(sub_820D0710, pages.first, first_size);    // AllocPages
  g.Call(sub_820D0710, pages.second, second_size);  // AllocPages
  g.Call(sub_8257A518, model_address, morph_address, uint32_t(int32_t(mesh)), targets, weights,
         count);  // Morph::SetUp
  Morph* morph = At<Morph>(morph_address);  // Morph::Run
  morph->input_a = *first;
  morph->input_b = *second;
  game::MorphBlend(g, morph);
  g.Call(sub_8258CB90, uint32_t(model->MeshAt(uint32_t(int32_t(mesh)))->stream_data), uint32_t(*first),
         first_size);  // memcpy
  g.Call(sub_8258CB90, uint32_t(model->MeshAt(uint32_t(int32_t(mesh)))->stream2_data), uint32_t(*second),
         second_copy_size_slip ? first_size : second_size);  // memcpy
  g.Call(sub_820D0750, pages.first);  // FreePages
  if (pages.cleared != MorphPages::kNone) {
    *first = 0;
  }
  g.Call(sub_820D0750, pages.second);  // FreePages
  if (pages.cleared == MorphPages::kBoth) {
    *second = 0;
  }
}

// The set-ups' stack frames: the morph and its lists sit where the game's do.
struct TireFrame {
  static constexpr uint32_t kBytes = 288;
  static constexpr uint32_t kSecondPages = 80;
  static constexpr uint32_t kFirstPages = 84;
  static constexpr uint32_t kMorph = 96;
};
struct RimFrame {
  static constexpr uint32_t kBytes = 336;
  static constexpr uint32_t kFirstPages = 80;
  static constexpr uint32_t kSecondPages = 84;
  static constexpr uint32_t kTarget = 96;
  static constexpr uint32_t kWeight = 128;
  static constexpr uint32_t kMorph = 160;
};
struct BrakeFrame {
  static constexpr uint32_t kBytes = 368;
  static constexpr uint32_t kFirstPages = 80;
  static constexpr uint32_t kSecondPages = 84;
  static constexpr uint32_t kTarget = 96;
  static constexpr uint32_t kWeight = 144;
  static constexpr uint32_t kMorph = 176;
};

// WheelPoints::SetUpTire: the tire's points found in the model, its sizes on
// every rim, the end's tire positions, the morph weights for its rim, then the
// tire's mesh morphed toward the other five by those weights.
void SetUpTire(Guest& g, TirePoints* tire, uint32_t model) {
  guest::StackFrame frame(g.ctx, TireFrame::kBytes);
  for (PointRecord& record : tire->records) {
    game::ModelPointFindShape(g, &record, model);
  }
  i32_be* targets = tire->unknown_304;
  for (int i = 0; i < TirePoints::kMorphTargets; i++) {
    targets[i] = tire->records[i + 1].unknown_228;
  }
  const bool front = tire->unknown_300 != 0;
  const TireSpec& spec = TireFor(tire, front);
  FillTireSizes(g, tire->sizes, spec.rim, &spec.width, double(float(spec.aspect_ratio)));
  CopyTirePositions(tire->points, tire->unknown_0[0], front);

  f32_be* weights = tire->unknown_328;
  TireMorphWeights(g, MorphRimFor(tire, tire->unknown_300 != 0), tire->sizes, weights, &tire->unknown_352[0],
                   &tire->unknown_352[1]);
  if (MorphsOff(RecordOf(tire->unknown_0[2]))) {
    return;
  }
  const MorphPages pages{frame.Local(TireFrame::kFirstPages), frame.Local(TireFrame::kSecondPages),
                         MorphPages::kNone};
  *At<u32_be>(pages.first) = 0;
  *At<u32_be>(pages.second) = 0;
  MorphMesh(g, model, tire->records[0].unknown_228, frame.Local(TireFrame::kMorph), AddressOf(targets),
            AddressOf(weights), TirePoints::kMorphTargets, pages);
}

// One of a rim's or the brakes' pairs: the pair's first mesh morphed toward
// its second by the weight already on the frame.
template <typename Frame, typename Points>
void MorphPair(Guest& g, const guest::StackFrame& frame, const Points* points, uint32_t model, int pair,
               MorphPages::Cleared cleared, bool second_copy_size_slip = false) {
  i32_be* target = At<i32_be>(frame.Local(Frame::kTarget));
  *target = points->records[2 * pair + 1].unknown_228;
  const MorphPages pages{frame.Local(Frame::kFirstPages), frame.Local(Frame::kSecondPages), cleared};
  MorphMesh(g, model, points->records[2 * pair].unknown_228, frame.Local(Frame::kMorph), AddressOf(target),
            frame.Local(Frame::kWeight), 1, pages, second_copy_size_slip);
}

// The page words start cleared.
template <typename Frame>
void ClearPageWords(const guest::StackFrame& frame) {
  *At<u32_be>(frame.Local(Frame::kFirstPages)) = 0;
  *At<u32_be>(frame.Local(Frame::kSecondPages)) = 0;
}

// The rim's weight onto the frame (read again for each pair, as the game does).
void PutRimWeight(Guest& g, const guest::StackFrame& frame, const RimPoints* rim) {
  vu::ScalarFloats(g);
  *At<f32_be>(frame.Local(RimFrame::kWeight)) = float(rim->morph_weight);
}

// WheelPoints::SetUpRimA: the rim's points found in the model and the end's
// tire positions, then two pairs morphed by the rim weight (the first only
// when its mesh was found).
void SetUpRimA(Guest& g, RimPoints* rim, uint32_t model) {
  guest::StackFrame frame(g.ctx, RimFrame::kBytes);
  for (PointRecord& record : rim->records) {
    game::ModelPointFindShape(g, &record, model);
  }
  CopyTirePositions(rim->points, rim->unknown_0, rim->unknown_12 != 0);
  if (MorphsOff(RecordOf(rim->unknown_8))) {
    return;
  }
  ClearPageWords<RimFrame>(frame);
  if (rim->records[0].unknown_4 != 0) {
    PutRimWeight(g, frame, rim);
    MorphPair<RimFrame>(g, frame, rim, model, 0, MorphPages::kBoth);
  }
  PutRimWeight(g, frame, rim);
  MorphPair<RimFrame>(g, frame, rim, model, 1, MorphPages::kFirst, true);
}

// WheelPoints::SetUpRimB: as SetUpRimA, with three pairs, all morphed.
void SetUpRimB(Guest& g, RimPoints* rim, uint32_t model) {
  guest::StackFrame frame(g.ctx, RimFrame::kBytes);
  for (PointRecord& record : rim->records) {
    game::ModelPointFindShape(g, &record, model);
  }
  CopyTirePositions(rim->points, rim->unknown_0, rim->unknown_12 != 0);
  if (MorphsOff(RecordOf(rim->unknown_8))) {
    return;
  }
  ClearPageWords<RimFrame>(frame);
  constexpr int kPairs = 3;
  for (int pair = 0; pair < kPairs; pair++) {
    PutRimWeight(g, frame, rim);
    MorphPair<RimFrame>(g, frame, rim, model, pair, pair == kPairs - 1 ? MorphPages::kFirst : MorphPages::kBoth);
  }
}

// WheelPoints::SetUpBrakes: the brakes' points found in the model, the last
// pair's models at full brightness, the end's tire positions and the
// calipers' texture, then six pairs morphed by the calipers' weight: (size -
// 9) / 9, the size the record's for the end, one more for brake levels 3 to 5
// and two more for level 6.
void SetUpBrakes(Guest& g, BrakePoints* brakes, uint32_t model) {
  guest::StackFrame frame(g.ctx, BrakeFrame::kBytes);
  for (PointRecord& record : brakes->records) {
    game::ModelPointFindShape(g, &record, model);
  }
  vu::ScalarFloats(g);
  for (int i = 10; i < 12; i++) {
    const PointRecord& record = brakes->records[i];
    game::ScaleMaterials(g, At<Model>(record.unknown_4), uint32_t(record.unknown_228), kBrakeBrightness);
  }
  const bool front = brakes->unknown_12 != 0;
  CopyTirePositions(brakes->points, brakes->unknown_0, front);
  const WheelsRecord& record = RecordOf(brakes->unknown_8);
  uint32_t size = front ? record.unknown_108[0] : record.unknown_108[1];
  g.Call(sub_820D1420, model, uint32_t(record.caliper_texture), uint32_t(-1));  // PartModel::SetTexture
  const WheelsRecord& after = RecordOf(brakes->unknown_8);
  if (MorphsOff(after)) {
    return;
  }
  ClearPageWords<BrakeFrame>(frame);
  const int32_t level = int32_t(after.unknown_68[0]);
  if (level >= 3 && level < 6) {
    size += 1;
  }
  if (level == 6) {
    size += 2;
  }
  vu::ScalarFloats(g);
  const float weight = ToFloat(int32_t(size - 9)) * kCaliperStep;
  *At<f32_be>(frame.Local(BrakeFrame::kWeight)) = weight;
  brakes->morph_weight = weight;
  constexpr int kPairs = 6;
  for (int pair = 0; pair < kPairs; pair++) {
    MorphPair<BrakeFrame>(g, frame, brakes, model, pair,
                          pair == kPairs - 1 ? MorphPages::kFirst : MorphPages::kBoth);
  }
}

#define SBX_WHEELS_FALLBACK(name)          \
  REX_FUNC_PROLOGUE();                     \
  if (!SBX_GET(native_second_set)) {       \
    __imp__##name(ctx, base);              \
    return;                                \
  }                                        \
  Guest g(ctx, base);

}  // namespace

// The tire's sizes on every rim: r3 the table, r4 the rim (inches), r5 the
// width, f1 the aspect ratio.
extern "C" REX_FUNC(sub_820E6B18) {
  SBX_WHEELS_FALLBACK(sub_820E6B18)
  FillTireSizes(g, At<TireSize>(ctx.r3.u32), ctx.r4.s32, At<f32_be>(ctx.r5.u32), ctx.f1.f64);
}

// The tire's morph weights: r3 the rim (inches), r4 the size table, r5 the
// four weights, r6 the rim weight, r7 the half width offset.
extern "C" REX_FUNC(sub_820E6C00) {
  SBX_WHEELS_FALLBACK(sub_820E6C00)
  TireMorphWeights(g, ctx.r3.s32, At<TireSize>(ctx.r4.u32), At<f32_be>(ctx.r5.u32), At<f32_be>(ctx.r6.u32),
                   At<f32_be>(ctx.r7.u32));
}

// WheelPoints::SetUpTire, SetUpRimA, SetUpRimB and SetUpBrakes: r3 the points,
// r4 the part model.
extern "C" REX_FUNC(sub_820E7180) {
  SBX_WHEELS_FALLBACK(sub_820E7180)
  SetUpTire(g, At<TirePoints>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_820E75B0) {
  SBX_WHEELS_FALLBACK(sub_820E75B0)
  SetUpRimA(g, At<RimPoints>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_820E7888) {
  SBX_WHEELS_FALLBACK(sub_820E7888)
  SetUpRimB(g, At<RimPoints>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_820E7C10) {
  SBX_WHEELS_FALLBACK(sub_820E7C10)
  SetUpBrakes(g, At<BrakePoints>(ctx.r3.u32), ctx.r4.u32);
}

// --- WheelPoints::SetUp (wrapped: src/hooks/parking_area_wheels.cpp) ---

namespace {

// WheelPoints::SetUp (sub_820E8250): each end's tire, rim (set a's or set b's
// by the car scene's model set) and brakes get the car's tire positions and
// number (a traffic car's when there's no car model) and the wheels record,
// and are set up from their part models (the second end's 464 bytes on).
void SetUpWheelPoints(Guest& g, game::WheelPoints* points) {
  constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene.
  constexpr uint32_t kSecondEnd = 464;  // The second end's part model.
  game::WheelPointLinks& links = points->links;
  // The car's (or the traffic car's) tire positions and number.
  auto positions = [&] {
    const auto* car = At<game::SceneCarModel>(links.car_model);
    return car != nullptr ? AddressOf(car->model->tire_positions) : uint32_t(links.tire_positions);
  };
  auto number = [&] {
    const auto* car = At<game::SceneCarModel>(links.car_model);
    return car != nullptr ? AddressOf(&car->model->record) : uint32_t(links.traffic_record);
  };

  for (TirePoints& tire : points->tires) {
    tire.unknown_0[1] = number();
    tire.unknown_0[0] = positions();
  }
  points->tires[0].unknown_0[2] = links.record;
  SetUpTire(g, &points->tires[0], links.tires);
  points->tires[1].unknown_0[2] = links.record;
  SetUpTire(g, &points->tires[1], links.tires + kSecondEnd);

  const bool set_a = At<game::CarScene>(*At<u32_be>(kCarScene))->model_set == 0;
  RimPoints* rims = set_a ? points->rims_a : points->rims_b;
  for (int end = 0; end < 2; end++) {
    rims[end].morph_weight = points->tires[end].unknown_352[0];
    rims[end].half_width_offset = points->tires[end].unknown_352[1];
  }
  rims[0].unknown_0 = positions();
  rims[1].unknown_0 = positions();
  for (int end = 0; end < 2; end++) {
    rims[end].unknown_8 = links.record;
    const uint32_t model = links.rims + (end == 0 ? 0 : kSecondEnd);
    if (set_a) {
      SetUpRimA(g, &rims[end], model);
    } else {
      SetUpRimB(g, &rims[end], model);
    }
  }

  for (BrakePoints& brakes : points->brakes) {
    brakes.unknown_4 = number();
    brakes.unknown_0 = positions();
  }
  points->brakes[0].unknown_8 = links.record;
  SetUpBrakes(g, &points->brakes[0], links.calipers);
  points->brakes[1].unknown_8 = links.record;
  SetUpBrakes(g, &points->brakes[1], links.calipers + kSecondEnd);
}

}  // namespace

// WheelPoints::SetUp: r3 the points (their links first). Called from the
// parking area's wrapper, which may run it as set a.
void hooks::NativeSecondSet_WheelPointsSetUp(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_second_set)) {
    __imp__sub_820E8250(ctx, base);
    return;
  }
  Guest g(ctx, base);
  guest::StackFrame frame(g.ctx, 112);
  SetUpWheelPoints(g, At<game::WheelPoints>(ctx.r3.u32));
}
