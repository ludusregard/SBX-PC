// Positional audio (--native_positional_audio): the audio library's X3DAudio, the
// handle's set-up and the calculation, step by step as the library does them
// (the distance, the emitter angle, the distance curves, the cone, the
// speaker matrix, the delays, the Doppler factor). Its results feed the cars'
// output levels and the numbers the car code keeps, so every step rounds as
// the library's does: single-precision steps in float, fused steps as fma,
// the panning between speakers in double. docs/audio.md, "SBX's car voices".

#include "game/positional_audio.h"

#include "base/settings.h"
#include "game/c_runtime.h"

#include <bit>
#include <cmath>

SBX_SETTING_BOOL(native_positional_audio, true, "Overrides", "Audio",
                 "Positional audio (the cars' speaker levels, filters and Doppler) as native code, "
                 "ported exactly from the audio library.");

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace game {
namespace {

using guest::At;
using guest::Guest;

constexpr float kEpsilon = 1.1920928955078125e-07f;  // FLT_EPSILON
constexpr float kTwoPi = 6.2831854820251465f;        // Marks a low-frequency channel's azimuth.

float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }

struct Vec {
  float x, y, z;
};

Vec Load(const SoundVector3& v) { return {v.x, v.y, v.z}; }

Vec Subtract(const Vec& a, const Vec& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

// a.b, y first, as the library sums it.
float Dot(const Vec& a, const Vec& b) {
  return MulAdd(a.x, b.x, MulAdd(a.z, b.z, a.y * b.y));
}

Vec Cross(const Vec& a, const Vec& b) {
  return {MulSub(a.y, b.z, b.y * a.z), MulSub(a.z, b.x, a.x * b.z), MulSub(b.y, a.x, a.y * b.x)};
}

// The vector's length: the squares summed in double, the root to float.
float Length(const Vec& v) {
  const double y2 = double(v.y) * double(v.y);
  const double sum = std::fma(double(v.x), double(v.x), std::fma(double(v.z), double(v.z), y2));
  return float(std::sqrt(sum));
}

// The listener's position less the emitter's.
Vec ToListener(const PositionalListener* listener, const PositionalEmitter* emitter) {
  return Subtract(Load(listener->position), Load(emitter->position));
}

// A curve's value at the distance scaled down by `scaler`: interpolated
// between the points around it, the last point's value past them.
float EvaluateCurve(const PositionalCurve* curve, float scaler, float distance) {
  const float x = distance / scaler;
  const uint32_t count = curve->count;
  const auto point = [&](uint32_t index) {
    return At<PositionalCurvePoint>(curve->points + index * uint32_t(sizeof(PositionalCurvePoint)));
  };
  uint32_t index = 1;
  while (index < count && !(float(point(index)->distance) > x)) {
    index++;
  }
  if (index >= count) {
    return point(count - 1)->value;
  }
  const float x0 = point(index - 1)->distance;
  const float y0 = point(index - 1)->value;
  const float x1 = point(index)->distance;
  const float y1 = point(index)->value;
  const float slope = (y1 - y0) / (x1 - x0);
  return MulAdd(slope, x - x0, y0);
}

// A curve of the emitter's, or the library's default of two points when it
// has none.
float CurveOrDefault(uint32_t curve, float first, float last, const PositionalEmitter* emitter,
                     const PositionalResult* result) {
  if (curve != 0) {
    return EvaluateCurve(At<PositionalCurve>(curve), emitter->curve_distance_scaler,
                         result->distance);
  }
  // The default's two points sit in host memory; EvaluateCurve reads guest
  // memory, so it's worked out here the same way.
  const float x = float(result->distance) / float(emitter->curve_distance_scaler);
  if (!(1.0f > x)) {
    return last;
  }
  const float slope = (last - first) / (1.0f - 0.0f);
  return MulAdd(slope, x - 0.0f, first);
}

f32_be* Matrix(PositionalResult* result, uint32_t index) {
  return At<f32_be>(result->matrix + index * 4);
}

// The emitter's front against the direction to the listener, as an angle.
void EmitterAngle(Guest& g, const PositionalListener* listener, const PositionalEmitter* emitter,
                  PositionalResult* result) {
  float cosine = 0.0f;
  if (float(result->distance) > kEpsilon) {
    cosine = Dot(ToListener(listener, emitter), Load(emitter->front)) / float(result->distance);
  }
  result->emitter_angle = float(crt::ArcCos(g, double(cosine)));
}

// The distance curves: the filters, the reverb send, and each channel's
// volume (the low-frequency channel's from its own curve) kept in the
// matrix's first row for the panning.
void Curves(const PositionalEmitter* emitter, uint32_t flags, PositionalResult* result) {
  if ((flags & PositionalFlags::kLpfDirect) != 0) {
    result->lpf_direct = CurveOrDefault(emitter->lpf_direct_curve, 0.0f, 0.25f, emitter, result);
  }
  if ((flags & PositionalFlags::kLpfReverb) != 0) {
    result->lpf_reverb = CurveOrDefault(emitter->lpf_reverb_curve, 0.25f, 0.25f, emitter, result);
  }
  if ((flags & PositionalFlags::kReverb) != 0) {
    result->reverb_level = CurveOrDefault(emitter->reverb_curve, 1.0f, 0.0f, emitter, result);
  }
  if ((flags & PositionalFlags::kMatrix) == 0) {
    return;
  }
  const float volume = CurveOrDefault(emitter->volume_curve, 1.0f, 0.0f, emitter, result);
  if (emitter->channel_count == 1) {
    *Matrix(result, 0) = volume;
    return;
  }
  const auto azimuth = [&](uint32_t channel) -> float {
    return *At<f32_be>(emitter->azimuths + channel * 4);
  };
  uint32_t channel = 0;
  while (channel < emitter->channel_count && !(azimuth(channel) == kTwoPi)) {
    *Matrix(result, channel) = volume;
    channel++;
  }
  if (channel >= emitter->channel_count) {
    return;
  }
  const float lfe = CurveOrDefault(emitter->lfe_curve, 1.0f, 0.0f, emitter, result);
  *Matrix(result, channel) = lfe;
  for (channel++; channel < emitter->channel_count; channel++) {
    *Matrix(result, channel) = azimuth(channel) == kTwoPi ? lfe : volume;
  }
}

// A mono emitter's cone: the levels inside the inner angle, outside the
// outer one, and between them by the cosine of the angle.
void Cone(Guest& g, const PositionalListener* listener, const PositionalEmitter* emitter,
          uint32_t flags, PositionalResult* result) {
  const PositionalCone* cone = At<PositionalCone>(emitter->cone);
  float volume = 0.0f, lpf = 0.0f, reverb = 0.0f;
  enum class Side { kInner, kOuter, kBetween } side;
  float t = 0.0f;
  if (float(cone->outer_angle) == 0.0f) {
    side = Side::kOuter;
  } else if (float(cone->inner_angle) == kTwoPi || !(float(result->distance) > kEpsilon)) {
    side = Side::kInner;
  } else {
    const float cosine =
        Dot(ToListener(listener, emitter), Load(emitter->front)) / float(result->distance);
    const float inner = float(crt::Cos(g, double(float(cone->inner_angle) * 0.5f)));
    if (!(cosine < inner)) {
      side = Side::kInner;
    } else {
      const float outer = float(crt::Cos(g, double(float(cone->outer_angle) * 0.5f)));
      if (!(cosine > outer)) {
        side = Side::kOuter;
      } else {
        side = Side::kBetween;
        t = (cosine - inner) / (outer - inner);
      }
    }
  }
  const auto pick = [&](float inside, float outside) {
    switch (side) {
      case Side::kInner:
        return inside;
      case Side::kOuter:
        return outside;
      default:
        return MulAdd(outside - inside, t, inside);
    }
  };
  if ((flags & PositionalFlags::kMatrix) != 0) {
    volume = pick(cone->inner_volume, cone->outer_volume);
  }
  if ((flags & (PositionalFlags::kLpfDirect | PositionalFlags::kLpfReverb)) != 0) {
    lpf = pick(cone->inner_lpf, cone->outer_lpf);
  }
  if ((flags & PositionalFlags::kReverb) != 0) {
    reverb = pick(cone->inner_reverb, cone->outer_reverb);
  }
  if ((flags & PositionalFlags::kMatrix) != 0) {
    *Matrix(result, 0) = float(*Matrix(result, 0)) * volume;
  }
  if ((flags & PositionalFlags::kLpfDirect) != 0) {
    result->lpf_direct = lpf * float(result->lpf_direct);
  }
  if ((flags & PositionalFlags::kLpfReverb) != 0) {
    result->lpf_reverb = float(result->lpf_reverb) * lpf;
  }
  if ((flags & PositionalFlags::kReverb) != 0) {
    result->reverb_level = float(result->reverb_level) * reverb;
  }
}

// The speakers' angles around the listener, in double as the library keeps
// them; 42 for the low-frequency speaker, never the nearest.
constexpr double kStereoAngles[2] = {-1.5707963705062866, 1.5707963705062866};
constexpr double kSurroundAngles[6] = {-0.7853981852531433, 0.7853981852531433, 0.0,
                                       42.0,  -2.35619455575943, 2.35619455575943};

// Source channel `channel` panned between the two speakers on either side of
// `angle` (radians, 0 ahead, positive to the right). The handle has 2 or 6
// speakers (the caller checks).
void Pan(Guest& g, const PositionalAudio* audio, double angle, PositionalResult* result,
         uint32_t channel) {
  constexpr double kPi = 3.1415927410125732;
  constexpr double kTwoPiDouble = 6.2831854820251465;
  const uint32_t speakers = audio->channel_count;
  const double* angles = speakers == 2 ? kStereoAngles : kSurroundAngles;
  // The nearest speaker on each side: `left` at or below the angle, `right`
  // above it, by the angle's difference wrapped to -pi..pi.
  double left_gap = -4.0, right_gap = 4.0;
  int32_t left = -1, right = -1;
  for (uint32_t i = 0; i < speakers; i++) {
    double gap = angle - angles[i];
    if (gap > kPi) {
      gap -= kTwoPiDouble;
    } else if (gap < -kPi) {
      gap += kTwoPiDouble;
    }
    if (!(gap > 0.0) && gap > left_gap) {
      left = int32_t(i);
      left_gap = gap;
    } else if (!(gap < 0.0) && gap < right_gap) {
      right = int32_t(i);
      right_gap = gap;
    }
  }
  if (left_gap < 0.0) {
    left_gap = -left_gap;
  }
  if (right_gap < 0.0) {
    right_gap = -right_gap;
  }
  if (left == -1 || right == -1) {
    left = 0;
    right = 0;
  }
  const uint32_t sources = result->source_channels;
  const float volume = *Matrix(result, channel);
  for (uint32_t speaker = 0; speaker < result->destination_channels; speaker++) {
    *Matrix(result, sources * speaker + channel) = 0.0f;
  }
  if (left_gap < 1.1920928955078125e-07) {
    *Matrix(result, sources * uint32_t(left) + channel) = volume;
    return;
  }
  if (right_gap < 1.1920928955078125e-07) {
    *Matrix(result, sources * uint32_t(right) + channel) = volume;
    return;
  }
  // Tangent panning over a quarter turn.
  const float tangent =
      float(crt::Tan(g, (left_gap * 1.5707963705062866) / (right_gap + left_gap)));
  const float left_level = volume / (tangent + 1.0f);
  *Matrix(result, sources * uint32_t(left) + channel) = left_level;
  *Matrix(result, sources * uint32_t(right) + channel) = tangent * left_level;
}

// The speaker matrix: each source channel's position around the emitter
// (its azimuth turned about the emitter's top, at the channel radius), seen
// from the listener, panned between the nearest speakers; a channel at the
// listener's own position spread over every speaker; the low-frequency
// channel to the low-frequency speaker.
void SpeakerMatrix(Guest& g, const PositionalAudio* audio, const PositionalListener* listener,
                   const PositionalEmitter* emitter, PositionalResult* result) {
  const Vec front = Load(listener->front);
  const Vec right = Cross(Load(listener->top), front);
  float radius_x = 0.0f, radius_y = 0.0f, radius_z = 0.0f;
  if (emitter->channel_count > 1) {
    const float radius = emitter->channel_radius;
    radius_x = float(emitter->front.x) * radius;
    radius_y = float(emitter->front.y) * radius;
    radius_z = float(emitter->front.z) * radius;
  }
  const auto azimuth = [&](uint32_t channel) -> float {
    return *At<f32_be>(emitter->azimuths + channel * 4);
  };
  for (uint32_t channel = 0; channel < emitter->channel_count; channel++) {
    Vec position;
    if (emitter->channel_count > 1 && !(azimuth(channel) == kTwoPi)) {
      // The radius vector turned by the azimuth about the top axis
      // (Rodrigues' rotation), added to the emitter's position.
      const float c = float(crt::Cos(g, double(azimuth(channel))));
      const float s = float(crt::Sin(g, double(azimuth(channel))));
      const float x = emitter->top.x, y = emitter->top.y, z = emitter->top.z;
      const float k = 1.0f - c;
      const float xz = (x * z) * k, yx = (y * x) * k, yz = (y * z) * k;
      const float xx = MulAdd(x * x, k, c), yy = MulAdd(y * y, k, c), zz = MulAdd(z * z, k, c);
      const float zs = z * s, xs = x * s, ys = y * s;
      const float m01 = yx - zs, m12 = yz - xs, m21 = xs + yz, m10 = zs + yx;
      const float m02 = ys + xz, m20 = xz - ys;
      const float row0 = MulAdd(m02, radius_z, MulAdd(xx, radius_x, m01 * radius_y));
      const float row1 = MulAdd(m10, radius_x, MulAdd(yy, radius_y, m12 * radius_z));
      const float row2 = MulAdd(m20, radius_x, MulAdd(zz, radius_z, m21 * radius_y));
      position = {row0 + float(emitter->position.x), row1 + float(emitter->position.y),
                  row2 + float(emitter->position.z)};
    } else {
      position = Load(emitter->position);
    }
    const uint32_t sources = result->source_channels;
    if (emitter->channel_count > 1 && azimuth(channel) == kTwoPi) {
      const float level = *Matrix(result, channel);
      for (uint32_t speaker = 0; speaker < result->destination_channels; speaker++) {
        *Matrix(result, sources * speaker + channel) = 0.0f;
      }
      if (audio->lfe_channel != -1) {
        *Matrix(result, sources * uint32_t(int32_t(audio->lfe_channel)) + channel) = level;
      }
      continue;
    }
    const Vec offset = Subtract(position, Load(listener->position));
    const float across = MulAdd(offset.x, right.x, MulAdd(offset.z, right.z, offset.y * right.y));
    const float ahead = MulAdd(front.x, offset.x, MulAdd(front.z, offset.z, front.y * offset.y));
    if (across > kEpsilon || ahead > kEpsilon || across < -kEpsilon || ahead < -kEpsilon) {
      const float angle = float(crt::ArcTan2(g, double(across), double(ahead)));
      Pan(g, audio, double(angle), result, channel);
      continue;
    }
    // At the listener: the same level on every speaker but the
    // low-frequency one.
    uint32_t speakers = result->destination_channels;
    if (audio->lfe_channel != -1) {
      speakers--;
    }
    const float level = float(*Matrix(result, channel)) / float(double(speakers));
    for (uint32_t speaker = 0; speaker < result->destination_channels; speaker++) {
      const bool lfe = speaker == uint32_t(int32_t(audio->lfe_channel));
      *Matrix(result, sources * speaker + channel) = lfe ? 0.0f : level;
    }
  }
}

// The delays between the ears (two channels): the sine of the emitter's
// angle on the side it's on.
void Delays(Guest& g, const PositionalListener* listener, const PositionalEmitter* emitter,
            PositionalResult* result) {
  const Vec front = Load(listener->front);
  const Vec right = Cross(Load(listener->top), front);
  const Vec offset = Subtract(Load(emitter->position), Load(listener->position));
  const float across = MulAdd(offset.x, right.x, MulAdd(offset.z, right.z, offset.y * right.y));
  const float ahead = MulAdd(front.x, offset.x, MulAdd(front.z, offset.z, front.y * offset.y));
  f32_be* delays = At<f32_be>(result->delays);
  if (!(across > kEpsilon || ahead > kEpsilon || across < -kEpsilon || ahead < -kEpsilon)) {
    delays[0] = 0.0f;
    delays[1] = 0.0f;
    return;
  }
  const float angle = float(crt::ArcTan2(g, double(across), double(ahead)));
  if (across > 0.0f) {
    delays[0] = float(crt::Sin(g, double(angle)));
    delays[1] = 0.0f;
    return;
  }
  delays[0] = 0.0f;
  delays[1] = float(crt::Sin(g, -double(angle)));
}

// The Doppler factor from the two velocities along the line between them,
// each held below the speed of sound.
void Doppler(const PositionalAudio* audio, const PositionalListener* listener,
             const PositionalEmitter* emitter, PositionalResult* result) {
  float factor = 1.0f;
  float listener_speed = 0.0f, emitter_speed = 0.0f;
  if (float(result->distance) > kEpsilon) {
    const Vec offset = ToListener(listener, emitter);
    listener_speed = Dot(offset, Load(listener->velocity)) / float(result->distance);
    emitter_speed = Dot(offset, Load(emitter->velocity)) / float(result->distance);
    const float scaler = emitter->doppler_scaler;
    float listener_scaled = scaler * listener_speed;
    float emitter_scaled = scaler * emitter_speed;
    const float limit = audio->speed_limit;
    if (listener_scaled > limit) {
      listener_scaled = limit;
    } else if (!(listener_scaled >= -limit)) {
      listener_scaled = -limit;
    }
    if (emitter_scaled > limit) {
      emitter_scaled = limit;
    } else if (!(emitter_scaled >= -limit)) {
      emitter_scaled = -limit;
    }
    const float speed = audio->speed_of_sound;
    factor = (speed - listener_scaled) / (speed - emitter_scaled);
  }
  result->doppler_factor = factor;
  result->listener_velocity = listener_speed;
  result->emitter_velocity = emitter_speed;
}

}  // namespace

void PositionalInit(PositionalAudio* audio, uint32_t speakers, double speed_of_sound) {
  audio->lfe_channel = -1;
  if ((speakers & 0x8) != 0) {
    // The speakers before the low-frequency one.
    audio->lfe_channel = int32_t((speakers & 1) + ((speakers >> 1) & 1) + ((speakers >> 2) & 1));
  }
  // Counted as the library counts, at least once: an empty mask counts 1.
  audio->channel_count = speakers != 0 ? uint32_t(std::popcount(speakers)) : 1u;
  const float speed = float(speed_of_sound);
  audio->speed_of_sound = speed;
  audio->speed_limit = std::bit_cast<float>(std::bit_cast<uint32_t>(speed) - 1);
}

void PositionalCalculate(Guest& g, const PositionalAudio* audio,
                         const PositionalListener* listener, const PositionalEmitter* emitter,
                         uint32_t flags, PositionalResult* result) {
  result->distance = Length(ToListener(listener, emitter));
  if ((flags & PositionalFlags::kEmitterAngle) != 0) {
    EmitterAngle(g, listener, emitter, result);
  }
  constexpr uint32_t kCurveFlags = PositionalFlags::kMatrix | PositionalFlags::kLpfDirect |
                                   PositionalFlags::kLpfReverb | PositionalFlags::kReverb;
  if ((flags & kCurveFlags) != 0) {
    Curves(emitter, flags, result);
    if (emitter->channel_count == 1 && emitter->cone != 0) {
      Cone(g, listener, emitter, flags, result);
    }
    if ((flags & PositionalFlags::kMatrix) != 0) {
      SpeakerMatrix(g, audio, listener, emitter, result);
    }
  }
  if ((flags & PositionalFlags::kDelay) != 0) {
    Delays(g, listener, emitter, result);
  }
  if ((flags & PositionalFlags::kDoppler) != 0) {
    Doppler(audio, listener, emitter, result);
  }
}

}  // namespace game

using game::PositionalAudio;
using game::PositionalEmitter;
using game::PositionalListener;
using game::PositionalResult;
using guest::At;

// X3DAudioInitialize: r3 the speaker mask, f1 the speed of sound, r5 the
// handle. The library also leaves f1's single in its caller's frame (r1+28,
// a word nothing reads); that store isn't kept.
extern "C" REX_FUNC(sub_82464B20) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_positional_audio)) {
    __imp__sub_82464B20(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  game::PositionalInit(At<PositionalAudio>(ctx.r5.u32), ctx.r3.u32, ctx.f1.f64);
}

// X3DAudioCalculate: r3 the handle, r4 the listener, r5 the emitter, r6 the
// flags, r7 the result. A matrix for a speaker count other than 2 or 6 runs
// the library's (it reads its speaker angles from address 0).
extern "C" REX_FUNC(sub_82465CB8) {
  REX_FUNC_PROLOGUE();
  const PositionalAudio* audio = At<PositionalAudio>(ctx.r3.u32);
  const uint32_t flags = ctx.r6.u32;
  const bool odd_speakers = (flags & game::PositionalFlags::kMatrix) != 0 &&
                            (audio == nullptr ||
                             (audio->channel_count != 2 && audio->channel_count != 6));
  if (!SBX_GET(native_positional_audio) || odd_speakers) {
    // The game's two handles (the cars' and the sound layer's) are both made
    // for 6 speakers (mask 0x3F) before any calculation.
    // reach: unused with native_positional_audio
    __imp__sub_82465CB8(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  game::PositionalCalculate(g, audio, At<PositionalListener>(ctx.r4.u32),
                            At<PositionalEmitter>(ctx.r5.u32), flags,
                            At<PositionalResult>(ctx.r7.u32));
}
