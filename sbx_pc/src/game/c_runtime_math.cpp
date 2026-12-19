// The C runtime's math library (--native_c_runtime): sin, cos, tan, atan,
// atan2, asin, acos, floor, ceil, log, log10, pow and sqrt, their
// floating-point environment (the control word each saves and restores) and
// their error reporting (_except1, matherr, errno).
//
// Every kernel runs the library's own steps in its order: the same argument
// reduction, the same polynomial coefficients, each fused multiply-add rounded
// once (std::fma), the same compares (a NaN goes where the console's branch
// sends it), so the results are the console's bit for bit. Never std::sin and
// the like: their last bits differ, and the physics and cameras feed on these.

#include "base/float_convert.h"
#include "game/c_runtime.h"

#include "base/settings.h"

#include <bit>
#include <climits>
#include <cmath>

#include <simde/x86/sse4.1.h>

SBX_SETTING_DECLARE(bool, native_c_runtime);

namespace game::crt {

using guest::At;
using guest::u32_be;

namespace {

using f64_be = guest::be<double>;
using f32_be = guest::f32_be;

// Bits of a double.
uint64_t Bits(double x) { return std::bit_cast<uint64_t>(x); }
double FromBits(uint64_t bits) { return std::bit_cast<double>(bits); }
// The top 16 bits: the sign, the exponent and the fraction's top 4 bits.
uint32_t Top16(double x) { return uint32_t(Bits(x) >> 48); }
uint32_t HighWord(double x) { return uint32_t(Bits(x) >> 32); }
uint32_t LowWord(double x) { return uint32_t(Bits(x)); }
double WithTop16(double x, uint32_t top) {
  return FromBits((Bits(x) & 0x0000FFFFFFFFFFFFull) | (uint64_t(top & 0xFFFF) << 48));
}
// An infinity or a NaN.
bool IsSpecial(double x) { return (Top16(x) & 0x7FF0) == 0x7FF0; }
// A denormal: a zero exponent and a fraction that isn't zero.
bool IsDenormal(double x) {
  return (Top16(x) & 0x7FF0) == 0 && ((HighWord(x) & 0xFFFFF) != 0 || LowWord(x) != 0);
}

// To a whole number in the current rounding mode; out of range it saturates, a NaN gives the
// lowest value.
int64_t RoundToInt64(double x) {
  if (std::isnan(x)) {
    return INT64_MIN;
  }
  if (x > double(LLONG_MAX)) {
    return LLONG_MAX;
  }
  return simde_mm_cvtsd_si64(simde_mm_set_sd(x));
}
using base::TruncateToInt64;

// The fused steps: a * b + c, a * b - c and c - a * b, each rounded once.
double MulAdd(double a, double b, double c) { return std::fma(a, b, c); }
double MulSub(double a, double b, double c) { return std::fma(a, b, -c); }
double NegMulSub(double a, double b, double c) { return -std::fma(a, b, -c); }

// The library's floating-point math runs with flush-to-zero off.
void ScalarDoubles(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// Values from the image's read-only data.
constexpr double kOne = 1.0;     // 0x82002210
constexpr double kZero = 0.0;    // 0x82002218
constexpr double kHalf = 0.5;    // 0x82002270

// The library's writable tables, read each time.

// sin and cos (0x8265B3F8).
struct SineTable {
  f64_be half_pi;
  f64_be inverse_pi;
  f64_be largest;  // above it: NaN
  f32_be zero;
  f32_be one;
  f32_be minus_one;
  f32_be half;
  f64_be pi_high;  // pi in two parts for the reduction
  f64_be pi_low;
  f64_be series[8];  // x^3, x^5 ... x^17 terms
};
GUEST_OFFSET(SineTable, zero, 24);
GUEST_OFFSET(SineTable, pi_high, 40);
GUEST_OFFSET(SineTable, series, 56);
GUEST_SIZE(SineTable, 120);
constexpr uint32_t kSineTable = 0x8265B3F8;

// atan and atan2 (0x8265B340).
struct ArcTanTable {
  f64_be unknown_0;
  f64_be half_pi;
  f64_be pi;
  f64_be two_minus_sqrt3;  // above it the argument is moved by pi/6
  f64_be unknown_32;
  f64_be sqrt3;
  f64_be largest;  // above it: pi/2
  f64_be numerator[4];
  f64_be denominator[4];
  f64_be unknown_120;
  f64_be offsets[4];  // 0, pi/6, pi/2, pi/3
  f64_be unknown_160;
  f32_be zero;
  f32_be unknown_172;
  f32_be one;
};
GUEST_OFFSET(ArcTanTable, numerator, 56);
GUEST_OFFSET(ArcTanTable, denominator, 88);
GUEST_OFFSET(ArcTanTable, offsets, 128);
GUEST_OFFSET(ArcTanTable, zero, 168);
GUEST_OFFSET(ArcTanTable, one, 176);
constexpr uint32_t kArcTanTable = 0x8265B340;

// tan's reduction: pi/2 in two parts (0x8265B470).
struct HalfPiParts {
  f64_be high;
  f64_be low;
};
constexpr uint32_t kTanHalfPi = 0x8265B470;
// pow: above it the exponent overflows whatever the base (0x8265B480).
constexpr uint32_t kPowLargestExponent = 0x8265B480;

// The special results (0x8265B908).
struct SpecialValues {
  f64_be infinity;
  f64_be nan;
  f64_be largest;
  f64_be smallest_normal;
  f64_be minus_zero;
};
GUEST_SIZE(SpecialValues, 40);
constexpr uint32_t kSpecialValues = 0x8265B908;
const SpecialValues& Special() { return *At<SpecialValues>(kSpecialValues); }

// matherr: nonzero turns the calls off (0x8265BD10); the function names by
// number (0x8265B820, 29 entries).
constexpr uint32_t kMathErrorsOff = 0x8265BD10;
struct MathErrorName {
  u32_be function;
  u32_be name;
};
constexpr uint32_t kMathErrorNames = 0x8265B820;
constexpr int kMathErrorNameCount = 29;
// The record matherr gets.
struct MathException {
  u32_be type;  // 1 domain, 2 singularity, 3 overflow, 4 underflow, 5 partial loss
  u32_be name;
  f64_be arg1;
  f64_be arg2;
  f64_be result;
};
GUEST_SIZE(MathException, 32);

// The functions' numbers in the matherr table.
constexpr int kAcos = 13, kAsin = 14, kLog = 26, kLog10 = 27, kPow = 29, kTan = 32;

// The C runtime's errno codes.
constexpr int32_t kErrnoDomain = 33, kErrnoRange = 34;

void SetErrno(Guest& g, int32_t code) { *At<u32_be>(g.Call(sub_8258DA80)) = uint32_t(code); }  // _errno

}  // namespace

// The floating-point environment

uint32_t SetFloatControl(Guest& g, uint32_t control, uint32_t mask) {
  const uint32_t old = g.ctx.fpscr.loadFromHost();
  ScalarDoubles(g);
  g.ctx.fpscr.storeFromGuest(((control ^ 0xF8) & mask) | (old & ~mask));
  return old ^ 0xF8;
}

void RaiseFloatStatus(Guest& g, uint32_t bits) {
  const uint32_t old = g.ctx.fpscr.loadFromHost();
  ScalarDoubles(g);
  g.ctx.fpscr.storeFromGuest(bits | old);
}

uint32_t FloatStatus(Guest& g) {
  const uint32_t word = g.ctx.fpscr.loadFromHost();
  ScalarDoubles(g);
  return word;
}

uint32_t PortableControlWord(uint32_t control) {
  static constexpr uint32_t kRounding[4] = {0, 0x300, 0x200, 0x100};
  uint32_t word = kRounding[control & 3];
  if (control & 0x08) word |= 0x01;
  if (control & 0x20) word |= 0x02;
  if (control & 0x40) word |= 0x04;
  if (control & 0x10) word |= 0x08;
  if (control & 0x80) word |= 0x10;
  return word | 0x80000;
}

uint32_t FloatControlWord(Guest& g) {
  return PortableControlWord(SetFloatControl(g, 0, 0xFFF80700));
}

// Number classes and parts

int SpecialType(double x) {
  const uint32_t high = HighWord(x), low = LowWord(x);
  if (high == 0x7FF00000 && low == 0) {
    return 1;
  }
  if (high == 0xFFF00000 && low == 0) {
    return 2;
  }
  const uint32_t top = Top16(x) & 0x7FF8;
  if (top == 0x7FF8) {
    return 3;
  }
  if (top == 0x7FF0 && ((high & 0x7FFFF) != 0 || low != 0)) {
    return 4;
  }
  return 0;
}

uint32_t FloatClass(double x) {
  const bool negative = (Top16(x) & 0x8000) != 0;
  if (IsSpecial(x)) {
    switch (SpecialType(x)) {
      case 1: return 0x200;  // +inf
      case 2: return 0x004;  // -inf
      case 3: return 0x002;  // quiet NaN
      default: return 0x001;  // signaling NaN
    }
  }
  if (IsDenormal(x)) {
    return negative ? 0x010 : 0x080;
  }
  if (x == 0.0) {
    return negative ? 0x020 : 0x040;
  }
  return negative ? 0x008 : 0x100;
}

double AddExponent(double x, int32_t delta) {
  const uint32_t top = Top16(x);
  const uint32_t exponent = ((top >> 4) & 0x7FF) + uint32_t(delta);
  return WithTop16(x, (exponent << 4) | (top & 0x800F));
}

double SetExponent(double x, int32_t exponent) {
  return WithTop16(x, (uint32_t(exponent + 1022) << 4) | (Top16(x) & 0x800F));
}

int32_t GetExponent(double x) { return int16_t(((Top16(x) >> 4) & 0x7FF) - 1022); }

double Decompose(double x, int32_t* exponent) {
  if (x == 0.0) {
    *exponent = 0;
    return x;
  }
  double fraction = x;
  if ((Top16(x) & 0x7FF0) != 0) {
    *exponent = int32_t((Top16(x) & 0x7FF0) >> 4) - 1022;
  } else {
    // A denormal: shifted up until its leading bit is the exponent's lowest.
    const bool negative = x < 0.0;
    uint64_t bits = Bits(x);
    int32_t count = -1021;
    do {
      bits <<= 1;
      count--;
    } while ((bits & (1ull << 52)) == 0);
    uint32_t top = uint32_t(bits >> 48) & 0xFFEF;
    if (negative) {
      top |= 0x8000;
    }
    fraction = FromBits((bits & 0x0000FFFFFFFFFFFFull) | (uint64_t(top) << 48));
    *exponent = count;
  }
  return WithTop16(fraction, (Top16(fraction) & 0x800F) | 0x3FE0);
}

int IntegerType(double x) {
  if (IsDenormal(x)) {
    return 0;
  }
  if (double(RoundToInt64(x)) != x) {
    return 0;
  }
  const double half = x * kHalf;
  return double(RoundToInt64(half)) != half ? 1 : 2;
}

double CopySign(double x, double y) {
  return FromBits((Bits(x) & 0x7FFFFFFFFFFFFFFFull) | (Bits(y) & 0x8000000000000000ull));
}

double RoundToWhole(double x) {
  constexpr double kZeroValue = 0.0;      // 0x820704E0
  constexpr double kTwoTo52 = 0x1p52;     // 0x820704E8
  if (x == kZeroValue || !(std::fabs(x) < kTwoTo52)) {
    return x;
  }
  if (x < kZeroValue) {
    const double moved = x - kTwoTo52;
    return moved + kTwoTo52;
  }
  const double moved = x + kTwoTo52;
  return moved - kTwoTo52;
}

double UnsignedToDouble(uint64_t value) {
  if (value == 0) {
    return 0.0;
  }
  const int zeros = std::countl_zero(value);
  const uint64_t shifted = value << zeros;
  const uint64_t fraction = (shifted >> 11) & 0x000FFFFFFFFFFFFFull;
  return FromBits(fraction | (uint64_t(1086 - zeros) << 52));
}

double SquareRoot(Guest& g, double x) {
  ScalarDoubles(g);
  return std::sqrt(x);
}

// Error reporting

namespace {

// _handle_exc (sub_82595C18): the result a masked exception gives (an overflow's infinity or
// largest value by the rounding mode, an underflow's denormal), its status bits raised.
// Returns 1 when every flag was masked in `control` and so handled.
int HandleMaskedExceptions(Guest& g, uint32_t flags, double* result, uint32_t control) {
  uint32_t left = flags & 0x1F;
  if ((flags & kInvalid) && (control & 0x80)) {
    RaiseFloatStatus(g, 0x20000000);
    left &= ~kInvalid;
  } else if ((flags & kDivideByZero) && (control & 0x10)) {
    RaiseFloatStatus(g, 0x04000000);
    left &= ~kDivideByZero;
  } else if ((flags & kOverflow) && (control & 0x40)) {
    RaiseFloatStatus(g, 0x10000000);
    // Rounding to nearest gives an infinity, toward zero the largest value, up and down
    // one or the other by the sign.
    const double infinity = Special().infinity, largest = Special().largest;
    const bool positive = *result > kZero;
    double value = *result;
    switch (control & 3) {
      case 0: value = positive ? infinity : -infinity; break;
      case 1: value = positive ? largest : -largest; break;
      case 2: value = positive ? infinity : -largest; break;
      case 3: value = positive ? largest : -infinity; break;
    }
    *result = value;
    left &= ~kOverflow;
  } else if ((flags & kUnderflow) && (control & 0x20)) {
    bool inexact = (flags & kInexact) != 0;
    const double value = *result;
    if (value == kZero) {
      inexact = true;
    } else {
      int32_t exponent = 0;
      const double fraction = Decompose(value, &exponent);
      exponent -= 1536;
      if (exponent < -1074) {
        // Too small for a denormal: a zero of the result's sign.
        *result = fraction * kZero;
        inexact = true;
      } else {
        const bool negative = fraction < kZero;
        uint64_t bits = Bits(fraction);
        bits = (bits & 0x0000FFFFFFFFFFFFull) | (uint64_t((Top16(fraction) & 0xF) | 0x10) << 48);
        if (exponent < -1021) {
          // Shifted down into a denormal; a bit lost makes it inexact.
          uint32_t high = uint32_t(bits >> 32), low = uint32_t(bits);
          for (int32_t count = -1021 - exponent; count != 0; count--) {
            if ((low & 1) && !inexact) {
              inexact = true;
            }
            low = (low >> 1) | ((high & 1) << 31);
            high >>= 1;
          }
          bits = (uint64_t(high) << 32) | low;
        }
        const double denormal = FromBits(bits);
        *result = negative ? -denormal : denormal;
      }
    }
    if (inexact) {
      RaiseFloatStatus(g, 0x08000000);
    }
    left &= ~kUnderflow;
  }
  if ((flags & kInexact) && (control & 0x08)) {
    RaiseFloatStatus(g, 0x02000000);
    left &= ~kInexact;
  }
  return left == 0 ? 1 : 0;
}

// _errcode (sub_82595EB8): the matherr type of the flags.
uint32_t MathErrorType(uint32_t flags) {
  if (flags & 0x20) return 5;
  if (flags & kInvalid) return 1;
  if (flags & kDivideByZero) return 2;
  if (flags & kOverflow) return 3;
  return (flags << 1) & 4;  // 4 for an underflow, else 0
}

// errno from a matherr type (sub_82595E70): EDOM for a domain error, ERANGE for a
// singularity, an overflow or an underflow.
void SetErrnoForMathError(Guest& g, uint32_t type) {
  if (type == 1) {
    SetErrno(g, kErrnoDomain);
  } else if (type >= 2 && type <= 3) {
    SetErrno(g, kErrnoRange);
  }
}

// _umatherr (sub_82595F00): matherr gets the function's record (when the function is in its
// table); without the hook's answer errno is set. The control word is restored first.
double CallMathErrorHook(Guest& g, uint32_t type, int function, double arg1, double arg2,
                         double result, uint32_t saved_control) {
  uint32_t name = 0;
  const MathErrorName* names = At<MathErrorName>(kMathErrorNames);
  for (int i = 0; i < kMathErrorNameCount; i++) {
    if (names[i].function == uint32_t(function)) {
      name = names[i].name;
      break;
    }
  }
  if (name == 0) {
    SetFloatControl(g, saved_control, kMathControlMask);
    SetErrnoForMathError(g, type);
    return result;
  }
  guest::StackFrame frame(g.ctx, 144);
  MathException* record = At<MathException>(frame.Local(80));
  record->type = type;
  record->name = name;
  record->arg1 = arg1;
  record->arg2 = arg2;
  record->result = result;
  SetFloatControl(g, saved_control, kMathControlMask);
  if (g.Call(sub_82433058, record) == 0) {  // matherr
    SetErrnoForMathError(g, type);
  }
  return record->result;
}

}  // namespace

double ReportMathError(Guest& g, uint32_t flags, int function, double x, double result,
                       uint32_t saved_control) {
  double value = result;
  if (HandleMaskedExceptions(g, flags, &value, saved_control) == 0) {
    // An unmasked exception: the library raises it (sub_82595810). The control word the
    // library keeps always has every exception masked, so this isn't reached.
    guest::StackFrame frame(g.ctx, 304);
    *At<f64_be>(frame.Local(272)) = x;
    *At<f64_be>(frame.Local(280)) = value;
    *At<u32_be>(frame.Local(292)) = saved_control;
    *At<u32_be>(frame.Local(144)) &= 0x7FFFFFFFu;
    // reach: unused with native_c_runtime
    g.Call(sub_82595810, frame.Local(80), frame.Local(292), flags, function, frame.Local(272),
           frame.Local(280), 0u);
    value = *At<f64_be>(frame.Local(280));
    saved_control = *At<u32_be>(frame.Local(292));
  }
  const uint32_t type = MathErrorType(flags);
  if (*At<u32_be>(kMathErrorsOff) == 0 && type != 0) {
    return CallMathErrorHook(g, type, function, x, kZero, value, saved_control);
  }
  SetErrnoForMathError(g, type);
  SetFloatControl(g, saved_control, kMathControlMask);
  return value;
}

double ReportMathError2(Guest& g, uint32_t flags, int function, double x, double y,
                        double result, uint32_t saved_control) {
  double value = result;
  if (HandleMaskedExceptions(g, flags, &value, saved_control) == 0) {
    // As ReportMathError: not reached with the library's control word.
    guest::StackFrame frame(g.ctx, 304);
    *At<f64_be>(frame.Local(272)) = x;
    *At<f64_be>(frame.Local(288)) = value;
    *At<u32_be>(frame.Local(300)) = saved_control;
    *At<f64_be>(frame.Local(128)) = y;
    *At<u32_be>(frame.Local(144)) = (*At<u32_be>(frame.Local(144)) & 0x07FFFFFFu) | 0x88000000u;
    // reach: unused with native_c_runtime
    g.Call(sub_82595810, frame.Local(80), frame.Local(300), flags, function, frame.Local(272),
           frame.Local(288), 0u);
    value = *At<f64_be>(frame.Local(288));
    saved_control = *At<u32_be>(frame.Local(300));
  }
  const uint32_t type = MathErrorType(flags);
  if (*At<u32_be>(kMathErrorsOff) == 0 && type != 0) {
    return CallMathErrorHook(g, type, function, x, y, value, saved_control);
  }
  SetErrnoForMathError(g, type);
  SetFloatControl(g, saved_control, kMathControlMask);
  return value;
}

double ReportQuietNaN(Guest& g, int function, double x, uint32_t saved_control) {
  if (*At<u32_be>(kMathErrorsOff) == 0) {
    return CallMathErrorHook(g, 1, function, x, kZero, x, saved_control);
  }
  SetErrno(g, kErrnoDomain);
  SetFloatControl(g, saved_control, kMathControlMask);
  return x;
}

double ReportQuietNaN2(Guest& g, int function, double x, double y, uint32_t saved_control) {
  const double result = x + y;
  if (*At<u32_be>(kMathErrorsOff) == 0) {
    return CallMathErrorHook(g, 1, function, x, y, result, saved_control);
  }
  SetErrno(g, kErrnoDomain);
  SetFloatControl(g, saved_control, kMathControlMask);
  return result;
}

// The kernels

double Sin(Guest& g, double x) {
  ScalarDoubles(g);
  const SineTable& t = *At<SineTable>(kSineTable);
  const double magnitude = std::fabs(x);
  const double sign = x >= 0.0 ? double(float(t.one)) : double(float(t.minus_one));
  // The nearest multiple of pi, taken off in two parts.
  const double turns = double(RoundToInt64(t.inverse_pi * magnitude));
  const double partial = NegMulSub(t.pi_high, turns, magnitude);
  const int64_t odd = TruncateToInt64(turns) & 1;
  const double r = NegMulSub(t.pi_low, turns, partial);
  const double r2 = r * r;
  double sum = MulAdd(t.series[7], r2, t.series[6]);
  for (int i = 5; i >= 0; i--) {
    sum = MulAdd(sum, r2, t.series[i]);
  }
  sum = MulAdd(sum, r2, kOne);
  double value = sum * r;
  if (odd != 0) {
    value = -value;
  }
  const double signed_value = value * sign;
  const double past_largest = magnitude - t.largest;
  const double result = past_largest >= 0.0 ? double(Special().nan) : signed_value;
  // sin(+-0) is the zero itself.
  return Bits(magnitude) == 0 ? x : result;
}

double Cos(Guest& g, double x) {
  ScalarDoubles(g);
  const SineTable& t = *At<SineTable>(kSineTable);
  const double magnitude = std::fabs(x);
  // cos x = sin(|x| + pi/2): the nearest half-odd multiple of pi taken off.
  const double shifted = t.half_pi + magnitude;
  const double turns = double(RoundToInt64(t.inverse_pi * shifted));
  const int64_t odd = TruncateToInt64(turns) & 1;
  const double centered = turns - double(float(t.half));
  const double partial = NegMulSub(t.pi_high, centered, magnitude);
  const double r = NegMulSub(t.pi_low, centered, partial);
  const double r2 = r * r;
  double sum = MulAdd(t.series[7], r2, t.series[6]);
  for (int i = 5; i >= 0; i--) {
    sum = MulAdd(sum, r2, t.series[i]);
  }
  sum = MulAdd(sum, r2, kOne);
  double value = sum * r;
  if (odd != 0) {
    value = -value;
  }
  const double past_largest = shifted - t.largest;
  if (magnitude == double(float(t.zero))) {
    return double(float(t.one));
  }
  return past_largest >= 0.0 ? double(Special().nan) : value;
}

namespace {

// atan's rational approximation on [0, 2 - sqrt 3] after its reduction: `octant` counts
// the reductions (2 for 1/x, 1 for the move by pi/6), the offset added back after.
double ArcTanReduced(const ArcTanTable& t, double reduced, int octant) {
  double a = reduced;
  if (a > t.two_minus_sqrt3) {
    const double s = t.sqrt3;
    octant++;
    const double sum = s + a;
    const double difference = MulSub(s, a, double(float(t.one)));
    a = difference / sum;
  }
  const double a2 = a * a;
  const double q0 = t.denominator[3] + a2;
  double p = MulAdd(t.numerator[3], a2, t.numerator[2]);
  double q = MulAdd(q0, a2, t.denominator[2]);
  p = MulAdd(p, a2, t.numerator[1]);
  q = MulAdd(q, a2, t.denominator[1]);
  p = MulAdd(p, a2, t.numerator[0]);
  q = MulAdd(q, a2, t.denominator[0]);
  double value = p * a2;
  value = value * a;
  value = value / q;
  value = value + a;
  if (octant > 1) {
    value = -value;
  }
  return t.offsets[octant] + value;
}

}  // namespace

double ArcTan(Guest& g, double x) {
  ScalarDoubles(g);
  const ArcTanTable& t = *At<ArcTanTable>(kArcTanTable);
  const double magnitude = std::fabs(x);
  const double one = double(float(t.one));
  double value;
  if (magnitude > one) {
    if (magnitude > t.largest) {
      value = t.half_pi;
    } else {
      value = ArcTanReduced(t, one / magnitude, 2);
    }
  } else {
    value = ArcTanReduced(t, magnitude, 0);
  }
  const double result = x >= 0.0 ? value : -value;
  // atan(+-0) is the zero itself.
  return Bits(magnitude) == 0 ? x : result;
}

double ArcTan2(Guest& g, double y, double x) {
  ScalarDoubles(g);
  const ArcTanTable& t = *At<ArcTanTable>(kArcTanTable);
  const double zero = double(float(t.zero));
  double angle;
  if (x == zero) {
    if (y == zero) {
      // Both zero: 0 or +-pi by the signs.
      if ((HighWord(x) & 0x80000000) == 0) {
        return y;
      }
      return (HighWord(y) & 0x80000000) != 0 ? -double(t.pi) : double(t.pi);
    }
    angle = t.half_pi;
  } else {
    // The smaller over the larger, so the reduced argument is at most 1.
    const double ax = std::fabs(x), ay = std::fabs(y);
    double larger = ax, smaller = ay;
    int octant = 0;
    if (ay > larger) {
      larger = ay;
      octant = 2;
      smaller = ax;
    }
    double a = smaller / larger;
    if (a > t.two_minus_sqrt3) {
      const double s = t.sqrt3;
      octant++;
      const double sum = s + a;
      const double difference = MulSub(s, a, double(float(t.one)));
      a = difference / sum;
    }
    const double a2 = a * a;
    const double q0 = t.denominator[3] + a2;
    double p = MulAdd(t.numerator[3], a2, t.numerator[2]);
    double q = MulAdd(q0, a2, t.denominator[2]);
    p = MulAdd(p, a2, t.numerator[1]);
    q = MulAdd(q, a2, t.denominator[1]);
    p = MulAdd(p, a2, t.numerator[0]);
    q = MulAdd(q, a2, t.denominator[0]);
    double value = p * a2;
    value = value * a;
    value = value / q;
    value = value + a;
    if (octant > 1) {
      value = -value;
    }
    angle = t.offsets[octant] + value;
  }
  // Into the left half-plane for a negative x, then the sign of y.
  const double mirrored = t.pi - angle;
  const double result = x >= 0.0 ? angle : mirrored;
  return (HighWord(y) & 0x80000000) != 0 ? -result : result;
}

double Tan(Guest& g, double x) {
  ScalarDoubles(g);
  // Values from the image's read-only data (0x8206F238).
  constexpr double kTwoOverPi = 0x1.45f306dc9c883p-1;
  constexpr double kTiny = 0x1.6a09e667f3bcdp-27;
  constexpr double kLargest = 0x1.1c5831add62e4p+28;
  // tan r = r P(r^2) / Q(r^2); the terms the library subtracts are kept positive.
  constexpr double kP2 = 0x1.c0e82a63baadfp-9, kNegP1 = 0x1.112b5e54d0900p-3,
                   kNegP3 = 0x1.2bab72ea2c724p-16;
  constexpr double kQ2 = 0x1.a479ea17e2159p-6, kQ3 = 0x1.0b774f07678e9p-21,
                   kNegQ1 = 0x1.ddeb047fbd9d5p-2, kNegQ2 = 0x1.46f6499094841p-12;
  const uint32_t saved = SetFloatControl(g, kMathControl, kMathControlMask);
  const auto done = [&](double value) {
    SetFloatControl(g, saved, kMathControlMask);
    return value;
  };
  uint32_t flags;
  double result;
  if (IsSpecial(x)) {
    const int type = SpecialType(x);
    if (type > 0 && type <= 2) {
      result = Special().nan;  // tan(+-inf)
    } else if (type == 3) {
      return ReportQuietNaN(g, kTan, x, saved);
    } else {
      result = x + kOne;
    }
    flags = kInvalid;
  } else if (x == kZero) {
    return done(x);
  } else {
    const double magnitude = x < kZero ? -x : x;
    if (magnitude > kLargest) {
      // Too large to reduce: total loss of significance.
      result = Special().nan;
      flags = 0x28;
    } else {
      const HalfPiParts& half_pi = *At<HalfPiParts>(kTanHalfPi);
      const double turns = RoundToWhole(x * kTwoOverPi);
      const double partial = NegMulSub(half_pi.high, turns, x);
      const double r = NegMulSub(half_pi.low, turns, partial);
      const int32_t quadrant = int32_t(TruncateToInt64(std::fabs(turns)));
      const double small = r < kZero ? -r : r;
      double numerator = r, denominator = kOne;
      if (!(small >= kTiny) && IsDenormal(r)) {
        result = AddExponent(r, 1536);
        flags = kUnderflow | kInexact;
        return ReportMathError(g, flags, kTan, x, result, saved);
      }
      if (small >= kTiny) {
        const double r2 = r * r;
        double p = NegMulSub(r2, kNegP3, kP2);
        double q = MulSub(r2, kQ3, kNegQ2);
        p = MulSub(p, r2, kNegP1);
        q = MulAdd(q, r2, kQ2);
        p = MulAdd(p, r2, kOne);
        q = MulSub(q, r2, kNegQ1);
        numerator = p * r;
        denominator = MulAdd(q, r2, kOne);
      }
      result = (quadrant & 1) ? denominator / -numerator : numerator / denominator;
      if (saved & 0x08) {
        return done(result);
      }
      flags = kInexact;
    }
  }
  return ReportMathError(g, flags, kTan, x, result, saved);
}

namespace {

// asin and acos (sub_8258D730, `cosine` 0 for asin).
double ArcSinCos(Guest& g, double x, bool cosine) {
  // Values from the image's read-only data (0x8206F188).
  constexpr double kOffsets[4] = {0.0, 0x1.921fb54442d18p-1, 0x1.921fb54442d18p+0,
                                  0x1.921fb54442d18p-1};
  constexpr double kTiny = 0x1.6a09e667f3bcdp-27;
  constexpr double kP0 = 0x1.c9aa7360ad48ap+5, kP1 = 0x1.44e1764ec3927p+3;
  constexpr double kQ0 = 0x1.a124f101eb843p+8, kQ1 = 0x1.2de7c96591c70p+7;
  constexpr double kNegP2 = 0x1.b5e55a83a0a62p+4, kNegP3 = 0x1.3d82ca9a6da9fp+5,
                   kNegP4 = 0x1.64bbdb5e61e65p-1;
  constexpr double kNegQ2 = 0x1.486c03e2b87ccp+7, kNegQ3 = 0x1.7ddcefc56a848p+8,
                   kNegQ4 = 0x1.7d2e86ef9861fp+4;
  const int function = cosine ? kAcos : kAsin;
  const uint32_t saved = SetFloatControl(g, kMathControl, kMathControlMask);
  const auto done = [&](double value) {
    SetFloatControl(g, saved, kMathControlMask);
    return value;
  };
  uint32_t flags = kInvalid;
  double result;
  if (IsSpecial(x)) {
    const int type = SpecialType(x);
    if (type > 0 && type <= 2) {
      result = Special().nan;
    } else if (type == 3) {
      return ReportQuietNaN(g, function, x, saved);
    } else {
      result = x + kOne;
    }
    return ReportMathError(g, flags, function, x, result, saved);
  }
  if (x == kZero && !cosine) {
    return done(x);
  }
  const double magnitude = x < kZero ? -x : x;
  int which = cosine ? 1 : 0;  // the offset added back
  double value;
  if (magnitude < kTiny) {
    value = magnitude;
    if (IsDenormal(magnitude)) {
      result = AddExponent(x, 1536);
      return ReportMathError(g, kUnderflow | kInexact, function, x, result, saved);
    }
  } else {
    double z, s;
    if (magnitude > kHalf) {
      which = cosine ? 0 : 1;
      if (magnitude > kOne) {
        return ReportMathError(g, kInvalid, function, x, Special().nan, saved);
      }
      if (magnitude == kOne) {
        if (cosine && x >= kZero) {
          return done(kZero);
        }
        s = kZero;
        z = kZero;
      } else {
        // asin x = pi/2 - 2 asin(sqrt((1 - x) / 2)).
        z = AddExponent(kOne - magnitude, -1);
        s = AddExponent(-SquareRoot(g, z), 1);
      }
    } else {
      z = magnitude * magnitude;
      s = magnitude;
    }
    const double q4 = z - kNegQ4;
    double p = NegMulSub(z, kNegP4, kP1);
    double q = MulAdd(q4, z, kQ1);
    p = MulSub(p, z, kNegP3);
    q = MulSub(q, z, kNegQ3);
    p = MulAdd(p, z, kP0);
    q = MulAdd(q, z, kQ0);
    p = MulSub(p, z, kNegP2);
    q = MulSub(q, z, kNegQ2);
    p = p * z;
    p = p * s;
    value = p / q;
    value = value + s;
  }
  if (!cosine) {
    if (which != 0) {
      const double offset = kOffsets[which];
      const double sum = offset + value;
      value = sum + offset;
    }
    if (x < kZero) {
      value = -value;
    }
  } else {
    double offset, sum;
    if (x < kZero) {
      offset = kOffsets[2 + which];
      sum = offset + value;
    } else {
      offset = kOffsets[which];
      sum = offset - value;
    }
    value = sum + offset;
  }
  if (saved & 0x08) {
    return done(value);
  }
  return ReportMathError(g, kInexact, function, x, value, saved);
}

}  // namespace

double ArcSin(Guest& g, double x) { return ArcSinCos(g, x, false); }
double ArcCos(Guest& g, double x) { return ArcSinCos(g, x, true); }

double Floor(Guest& g, double x) {
  ScalarDoubles(g);
  constexpr double kWhole = 1e18;  // 0x8206F2B0: above it every double is whole
  const double truncated = double(TruncateToInt64(x));
  const double below = truncated - kOne;
  const double headroom = kWhole - std::fabs(x);
  const double rest = x - truncated;
  double value = rest >= 0.0 ? truncated : below;
  value = headroom >= 0.0 ? value : x;
  return -std::fabs(x) >= 0.0 ? x : value;
}

double Ceil(Guest& g, double x) {
  ScalarDoubles(g);
  constexpr double kWhole = 1e18;  // 0x8206F2B0
  const double truncated = double(TruncateToInt64(x));
  const double above = truncated + kOne;
  const double headroom = kWhole - std::fabs(x);
  const double rest = truncated - x;
  double value = rest >= 0.0 ? truncated : above;
  value = headroom >= 0.0 ? value : x;
  return -std::fabs(x) >= 0.0 ? x : value;
}

namespace {

// log and log10 (sub_8258F5A0).
double LogBase(Guest& g, double x, int function) {
  // Values from the image's read-only data (0x8206F408, 0x8206F458).
  constexpr double kHalfSqrt2 = 0x1.6a09e667f3bcdp-1;
  constexpr double kLn2High = 0x1.6300000000000p-1, kLn2Low = 0x1.bd0105c610ca8p-13;
  constexpr double kLog10E = 0x1.bcb7b1526e50ep-2;
  constexpr double kP0 = 0x1.0624a2016afedp+4, kQ1 = 0x1.38083fa15267ep+8;
  constexpr double kNegP1 = 0x1.007ff12b3b59ap+6, kNegQ0 = 0x1.80bfe9c0d9077p+9;
  constexpr double kNegQ2 = 0x1.1d5804b67ce0fp+5, kNegP2 = 0x1.94415b356bd29p-1;
  const uint32_t saved = SetFloatControl(g, kMathControl, kMathControlMask);
  const auto done = [&](double value) {
    SetFloatControl(g, saved, kMathControlMask);
    return value;
  };
  uint32_t flags = kInvalid;
  double result;
  if (IsSpecial(x)) {
    const int type = SpecialType(x);
    if (type == 1) {
      return done(x);  // log(+inf)
    }
    if (type == 3) {
      return ReportQuietNaN(g, function, x, saved);
    }
    if (type == 4) {
      return ReportMathError(g, kInvalid, function, x, x + kOne, saved);
    }
  }
  if (!(x > kZero)) {
    if (x == kZero) {
      flags = kDivideByZero;
      result = -double(Special().infinity);
    } else {
      result = Special().nan;
    }
    return ReportMathError(g, flags, function, x, result, saved);
  }
  if (x == kOne) {
    return done(kZero);
  }
  // x = f 2^e with f in [sqrt(1/2), sqrt 2): log x = e ln 2 + log f, log f from
  // z = 2 (f - 1) / (f + 1).
  int32_t exponent = 0;
  const double fraction = Decompose(x, &exponent);
  double numerator = fraction - kHalf;
  double denominator;
  if (fraction > kHalfSqrt2) {
    denominator = fraction + kOne;
    numerator = numerator - kHalf;
  } else {
    denominator = numerator + kOne;
    exponent--;
  }
  const double z = numerator / (denominator * kHalf);
  const double w = z * z;
  const double e = double(int64_t(exponent));
  double q = w - kNegQ2;
  const double low = e * kLn2Low;
  double p = NegMulSub(w, kNegP2, kP0);
  q = MulAdd(q, w, kQ1);
  p = MulSub(p, w, kNegP1);
  q = MulSub(q, w, kNegQ0);
  double value = p * w;
  value = value / q;
  value = value + kOne;
  value = MulSub(value, z, low);
  value = MulAdd(e, kLn2High, value);
  if (function == kLog10) {
    value = value * kLog10E;
  }
  if (saved & 0x08) {
    return done(value);
  }
  return ReportMathError(g, kInexact, function, x, value, saved);
}

}  // namespace

double Log(Guest& g, double x) { return LogBase(g, x, kLog); }
double Log10(Guest& g, double x) { return LogBase(g, x, kLog10); }

namespace {

// pow's table (0x8206F2B8): [1 + k] = 2^(-k/16) for k 0 to 16, [18 + k] the low bits of
// 2^(-2k/16), [27] and [28] log2 e and log2 e - 1, [29] to [32] the log series, [33] to [39]
// the 2^x series, [40] and [41] the limits on 16 y log2 x.
constexpr double kPowTable[42] = {
    0.0, 0x1.0000000000000p+0, 0x1.ea4afa2a490dap-1,
    0x1.d5818dcfba487p-1, 0x1.c199bdd85529cp-1, 0x1.ae89f995ad3adp-1,
    0x1.9c49182a3f090p-1, 0x1.8ace5422aa0dbp-1, 0x1.7a11473eb0187p-1,
    0x1.6a09e667f3bcdp-1, 0x1.5ab07dd485429p-1, 0x1.4bfdad5362a27p-1,
    0x1.3dea64c123422p-1, 0x1.306fe0a31b715p-1, 0x1.2387a6e756238p-1,
    0x1.172b83c7d517bp-1, 0x1.0b5586cf9890fp-1, 0x1.0000000000000p-1,
    0.0, -0x1.ea00000000000p-55, 0x1.1100000000000p-56,
    0x1.c600000000000p-57, -0x1.4100000000000p-56, 0x1.6300000000000p-55,
    0x1.ae00000000000p-56, 0x1.9b00000000000p-55, 0x1.8a80000000000p-55,
    0x1.71547652b82fep+0, 0x1.c551d94ae0bf8p-2, 0x1.555555555554dp-4,
    0x1.99999999e080ep-7, 0x1.249242e278dacp-9, 0x1.c78fddb4afc28p-12,
    0x1.62e42fefa39efp-1, 0x1.ebfbdff82c4cep-3, 0x1.c6b08d703026dp-5,
    0x1.3b2ab6e131d98p-7, 0x1.5d87e18d7cd9fp-10, 0x1.42f7ae0384c74p-13,
    0x1.f4edde392cc80p-17, 0x1.4000000000000p+15, -0x1.3fc0000000000p+15,
};
constexpr int kLog2E = 27, kLog2EMinusOne = 28, kLogSeries = 29, kExp2Series = 33,
              kMostSteps = 40, kLeastSteps = 41;
// Values from the image's read-only data.
constexpr double kSixteenth = 0.0625;     // 0x82039BF8
constexpr double kIntegerPowerMost = 128.0;  // 0x8205A848
constexpr double kMinusOne = -1.0;        // 0x8201C298
constexpr double kSixteen = 16.0;         // 0x82013E08
constexpr double kTwo = 2.0;              // 0x820056B8

// pow with an infinite x or y and no NaN (sub_8258E5F0). Returns 1 for an invalid case
// (+-1 to the -inf), its result NaN.
int PowInfinite(double x, double y, double* result) {
  const double magnitude = x < kZero ? -x : x;
  const SpecialValues& special = Special();
  const uint32_t y_high = HighWord(y), x_high = HighWord(x);
  if (y_high == 0x7FF00000 && LowWord(y) == 0) {  // y = +inf
    *result = magnitude > kOne ? double(special.infinity) : magnitude < kOne ? kZero : kOne;
    return 0;
  }
  if (y_high == 0xFFF00000 && LowWord(y) == 0) {  // y = -inf
    if (magnitude > kOne) {
      *result = kZero;
    } else if (magnitude < kOne) {
      *result = special.infinity;
    } else {
      *result = special.nan;
      return 1;
    }
    return 0;
  }
  if (x_high == 0x7FF00000) {  // x = +inf
    if (LowWord(x) == 0) {
      *result = y > kZero ? double(special.infinity) : y < kZero ? kZero : kOne;
    }
    return 0;
  }
  if (x_high == 0xFFF00000 && LowWord(x) == 0) {  // x = -inf: the sign from an odd y
    const int type = IntegerType(y);
    if (y > kZero) {
      const double infinity = special.infinity;
      *result = type == 1 ? -infinity : infinity;
    } else if (!(y < kZero)) {
      *result = kOne;
    } else {
      *result = type == 1 ? double(special.minus_zero) : kZero;
    }
  }
  return 0;
}

}  // namespace

double Pow(Guest& g, double x, double y) {
  const uint32_t saved = SetFloatControl(g, kMathControl, kMathControlMask);
  const auto done = [&](double value) {
    SetFloatControl(g, saved, kMathControlMask);
    return value;
  };
  const auto error = [&](uint32_t flags, double base, double exponent, double result,
                         uint32_t control) {
    return ReportMathError2(g, flags, kPow, base, exponent, result, control);
  };
  const double original_x = x;
  const SpecialValues& special = Special();
  if (FloatClass(y) & 0x60) {
    return done(kOne);  // x to the +-0
  }
  if (FloatClass(x) & 0x60) {
    // +-0 to a power.
    const int type = IntegerType(y);
    if (y < kZero) {
      const double result = type == 1 ? CopySign(special.infinity, x) : double(special.infinity);
      return error(kDivideByZero, x, y, result, saved | 0x04000000);
    }
    if (y > kZero) {
      return done(type == 1 ? x : kZero);
    }
  }
  if (IsSpecial(x) || IsSpecial(y)) {
    const uint32_t x_top = Top16(x) & 0x7FF8, y_top = Top16(y) & 0x7FF8;
    const bool x_signaling = x_top == 0x7FF0 && ((HighWord(x) & 0x7FFFF) != 0 || LowWord(x) != 0);
    const bool y_signaling = y_top == 0x7FF0 && ((HighWord(y) & 0x7FFFF) != 0 || LowWord(y) != 0);
    if (x_signaling || y_signaling) {
      return error(kInvalid, x, y, x + y, saved | 0x01000000);
    }
    if (x_top == 0x7FF8 || y_top == 0x7FF8) {
      return ReportQuietNaN2(g, kPow, x, y, saved | 0x01000000);
    }
    double result = 0.0;
    if (PowInfinite(x, y, &result) != 0) {
      return error(kInvalid, x, y, result, saved | 0x01000000);
    }
    return done(result);
  }
  // A negative x takes a whole y; an odd one gives a negative result.
  double sign = kOne;
  if (x < kZero) {
    const int type = IntegerType(y);
    if (type == 1) {
      sign = kMinusOne;
    } else if (type != 2) {
      return error(kInvalid, x, y, special.nan, saved | 0x01000000);
    }
    x = -x;
  }
  const auto overflow = [&](double value, uint32_t control) {
    return error(kOverflow | kInexact, original_x, y, value, control);
  };
  const auto underflow = [&](double value, uint32_t control) {
    return error(kUnderflow | kInexact, original_x, y, value, control);
  };
  // A huge y: 0, 1 or infinity by x.
  const double y_magnitude = y < kZero ? -y : y;
  if (y_magnitude > double(*At<f64_be>(kPowLargestExponent))) {
    if (y < kZero) {
      y = -y;
      x = kOne / x;
    }
    if (x > kOne) {
      return overflow(double(special.infinity) * sign, saved | 0x10000000);
    }
    if (x < kOne) {
      return underflow(sign * kZero, saved | 0x08000000);
    }
    return done(sign);
  }
  int32_t exponent = 0;
  double fraction = Decompose(x, &exponent);
  double value;
  int32_t scale;
  if (!(y > kIntegerPowerMost) && IntegerType(x) != 0 && IntegerType(y) != 0 && y > kZero) {
    // A whole x to a whole y up to 128: by squaring.
    int32_t n = base::TruncateToInt32(y);
    const int32_t exponent_total = int32_t(uint32_t(n) * uint32_t(exponent));
    value = kOne;
    while (n != 0) {
      if (n & 1) {
        value = value * fraction;
      }
      fraction = fraction * fraction;
      n >>= 1;
    }
    scale = GetExponent(value) + exponent_total;
    if (scale > 2560) {
      const double big = double(special.infinity) * value;
      return error(kOverflow | kInexact, original_x, y, big * sign, saved);
    }
    if (scale < -2557) {
      const double small = value * sign;
      return error(kUnderflow | kInexact, original_x, y, small * kZero, saved);
    }
  } else {
    // log2 x in sixteenths: the nearest 2^(-k/16) to the fraction, then a series.
    int k = 1;
    if (!(fraction > kPowTable[9])) {
      k = 9;
    }
    if (!(fraction > kPowTable[k + 4])) {
      k += 4;
    }
    if (!(fraction > kPowTable[k + 2])) {
      k += 2;
    }
    const int32_t steps = exponent * 16 - k;
    const int32_t step_distance = steps >= 0 ? steps : k - exponent * 16;
    double high, low;
    if (step_distance == 1) {
      high = Log(g, x) * kPowTable[kLog2E];
      low = kZero;
    } else {
      const double nearest = kPowTable[k + 1];
      const double difference = fraction - nearest;
      const double sum = nearest + fraction;
      const double whole = double(int64_t(steps));
      double z = difference - kPowTable[18 + (k + 1) / 2];
      high = whole * kSixteenth;
      z = z / sum;
      z = z * kTwo;
      const double z2 = z * z;
      const double scaled = z * kPowTable[kLog2EMinusOne];
      double series = MulAdd(z2, kPowTable[kLogSeries + 3], kPowTable[kLogSeries + 2]);
      series = MulAdd(series, z2, kPowTable[kLogSeries + 1]);
      series = MulAdd(series, z2, kPowTable[kLogSeries]);
      low = series * z2;
      low = low * z;
      low = MulAdd(low, kPowTable[kLog2E], scaled);
      low = low + z;
    }
    // y log2 x in sixteenths, each part rounded to sixteenths as it goes.
    const auto sixteenths = [](double v) { return double(RoundToInt64(v * kSixteen)) * kSixteenth; };
    const double low_y = low * y;
    const double y_high = double(RoundToInt64(y * kSixteen)) * kSixteenth;
    const double y_low = y - y_high;
    const double w = MulAdd(y_low, high, low_y);
    const double w_high = sixteenths(w);
    double big = MulAdd(y_high, high, w_high);
    const double w_low = w - w_high;
    double whole = sixteenths(big);
    double rest = big - whole;
    rest = rest + w_low;
    const double rest_high = sixteenths(rest);
    whole = whole + rest_high;
    rest = rest - rest_high;
    const double total = whole * kSixteen;
    if (total > kPowTable[kMostSteps]) {
      return overflow(double(special.infinity) * sign, saved | 0x10000000);
    }
    if (total < kPowTable[kLeastSteps]) {
      return underflow(sign * kZero, saved | 0x08000000);
    }
    // 2^(total / 16) = 2^scale 2^(-index/16) 2^rest.
    int32_t total_steps = base::TruncateToInt32(total);
    if (rest > kZero) {
      total_steps++;
      rest = rest - kSixteenth;
    }
    scale = (total_steps >= 0 ? 1 : 0) + total_steps / 16;
    const int index = scale * 16 - total_steps;
    double series = MulAdd(rest, kPowTable[kExp2Series + 6], kPowTable[kExp2Series + 5]);
    for (int i = 4; i >= 0; i--) {
      series = MulAdd(series, rest, kPowTable[kExp2Series + i]);
    }
    series = MulAdd(series, rest, kOne);
    value = series * kPowTable[1 + index];
    scale = GetExponent(value) + scale;
  }
  if (scale > 1024) {
    return overflow(double(special.infinity) * sign, saved | 0x10000000);
  }
  if (scale < -1021) {
    return underflow(sign * kZero, saved | 0x08000000);
  }
  const double result = SetExponent(value, scale) * sign;
  if (saved != 0) {
    SetFloatControl(g, saved | 0x02000000, kMathControlMask);
    return result;
  }
  return error(kInexact, original_x, y, result, 0x02000000);
}

}  // namespace game::crt

// The overrides

#define SBX_CRT_MATH_FALLBACK(name) \
  REX_FUNC_PROLOGUE();              \
  if (!SBX_GET(native_c_runtime)) { \
    __imp__##name(ctx, base);       \
    return;                         \
  }                                 \
  Guest g(ctx, base);

using game::crt::Guest;
using guest::At;
using guest::u32_be;
using f64_be = guest::be<double>;
namespace crt = game::crt;

// sin
extern "C" REX_FUNC(sub_8258E140) {
  SBX_CRT_MATH_FALLBACK(sub_8258E140)
  ctx.f1.f64 = crt::Sin(g, ctx.f1.f64);
}

// cos
extern "C" REX_FUNC(sub_8258E218) {
  SBX_CRT_MATH_FALLBACK(sub_8258E218)
  ctx.f1.f64 = crt::Cos(g, ctx.f1.f64);
}

// tan
extern "C" REX_FUNC(sub_8258E2F0) {
  SBX_CRT_MATH_FALLBACK(sub_8258E2F0)
  ctx.f1.f64 = crt::Tan(g, ctx.f1.f64);
}

// atan
extern "C" REX_FUNC(sub_8258DF28) {
  SBX_CRT_MATH_FALLBACK(sub_8258DF28)
  ctx.f1.f64 = crt::ArcTan(g, ctx.f1.f64);
}

// atan2(y in f1, x in f2)
extern "C" REX_FUNC(sub_8258E010) {
  SBX_CRT_MATH_FALLBACK(sub_8258E010)
  ctx.f1.f64 = crt::ArcTan2(g, ctx.f1.f64, ctx.f2.f64);
}

// asin and acos's body (r4 1 for acos)
extern "C" REX_FUNC(sub_8258D730) {
  SBX_CRT_MATH_FALLBACK(sub_8258D730)
  ctx.f1.f64 = crt::ArcSinCos(g, ctx.f1.f64, ctx.r4.u32 != 0);
}

// asin
extern "C" REX_FUNC(sub_8258DA08) {
  SBX_CRT_MATH_FALLBACK(sub_8258DA08)
  ctx.f1.f64 = crt::ArcSin(g, ctx.f1.f64);
}

// acos
extern "C" REX_FUNC(sub_8258DA10) {
  SBX_CRT_MATH_FALLBACK(sub_8258DA10)
  ctx.f1.f64 = crt::ArcCos(g, ctx.f1.f64);
}

// floor
extern "C" REX_FUNC(sub_8258E540) {
  SBX_CRT_MATH_FALLBACK(sub_8258E540)
  ctx.f1.f64 = crt::Floor(g, ctx.f1.f64);
}

// ceil
extern "C" REX_FUNC(sub_8258FAB0) {
  SBX_CRT_MATH_FALLBACK(sub_8258FAB0)
  ctx.f1.f64 = crt::Ceil(g, ctx.f1.f64);
}

// log and log10's body (r4 the function's number)
extern "C" REX_FUNC(sub_8258F5A0) {
  SBX_CRT_MATH_FALLBACK(sub_8258F5A0)
  ctx.f1.f64 = crt::LogBase(g, ctx.f1.f64, ctx.r4.s32);
}

// log
extern "C" REX_FUNC(sub_8258F7C8) {
  SBX_CRT_MATH_FALLBACK(sub_8258F7C8)
  ctx.f1.f64 = crt::Log(g, ctx.f1.f64);
}

// log10
extern "C" REX_FUNC(sub_8258F7C0) {
  SBX_CRT_MATH_FALLBACK(sub_8258F7C0)
  ctx.f1.f64 = crt::Log10(g, ctx.f1.f64);
}

// pow
extern "C" REX_FUNC(sub_8258E778) {
  SBX_CRT_MATH_FALLBACK(sub_8258E778)
  ctx.f1.f64 = crt::Pow(g, ctx.f1.f64, ctx.f2.f64);
}

// sqrt
extern "C" REX_FUNC(sub_825962D0) {
  SBX_CRT_MATH_FALLBACK(sub_825962D0)
  ctx.f1.f64 = crt::SquareRoot(g, ctx.f1.f64);
}

// _ctrlfp
extern "C" REX_FUNC(sub_825964C0) {
  SBX_CRT_MATH_FALLBACK(sub_825964C0)
  ctx.r3.u64 = crt::SetFloatControl(g, ctx.r3.u32, ctx.r4.u32);
}

// Raises status bits.
extern "C" REX_FUNC(sub_82596524) {
  SBX_CRT_MATH_FALLBACK(sub_82596524)
  crt::RaiseFloatStatus(g, ctx.r3.u32);
}

// The status and control word.
extern "C" REX_FUNC(sub_825964F0) {
  SBX_CRT_MATH_FALLBACK(sub_825964F0)
  ctx.r3.u64 = crt::FloatStatus(g);
}

// The status and control word (a second copy).
extern "C" REX_FUNC(sub_82596554) {
  SBX_CRT_MATH_FALLBACK(sub_82596554)
  ctx.r3.u64 = crt::FloatStatus(g);
}

// _control87(0, 0)
extern "C" REX_FUNC(sub_82590FE8) {
  SBX_CRT_MATH_FALLBACK(sub_82590FE8)
  ctx.r3.u64 = crt::FloatControlWord(g);
}

// The control word in the portable form.
extern "C" REX_FUNC(sub_82590E00) {
  SBX_CRT_MATH_FALLBACK(sub_82590E00)
  ctx.r3.u64 = crt::PortableControlWord(ctx.r3.u32);
}

// Infinities and NaNs.
extern "C" REX_FUNC(sub_82596350) {
  SBX_CRT_MATH_FALLBACK(sub_82596350)
  ctx.r3.u64 = uint64_t(crt::SpecialType(ctx.f1.f64));
}

// _fpclass
extern "C" REX_FUNC(sub_82590CE0) {
  SBX_CRT_MATH_FALLBACK(sub_82590CE0)
  ctx.r3.u64 = crt::FloatClass(ctx.f1.f64);
}

// Adds to the exponent field.
extern "C" REX_FUNC(sub_82596318) {
  SBX_CRT_MATH_FALLBACK(sub_82596318)
  ctx.f1.f64 = crt::AddExponent(ctx.f1.f64, ctx.r4.s32);
}

// _set_exp
extern "C" REX_FUNC(sub_825962D8) {
  SBX_CRT_MATH_FALLBACK(sub_825962D8)
  ctx.f1.f64 = crt::SetExponent(ctx.f1.f64, ctx.r4.s32);
}

// _get_exp
extern "C" REX_FUNC(sub_82596300) {
  SBX_CRT_MATH_FALLBACK(sub_82596300)
  ctx.r3.s64 = crt::GetExponent(ctx.f1.f64);
}

// _decomp: the exponent to [r4].
extern "C" REX_FUNC(sub_825963D8) {
  SBX_CRT_MATH_FALLBACK(sub_825963D8)
  int32_t exponent = 0;
  ctx.f1.f64 = crt::Decompose(ctx.f1.f64, &exponent);
  *At<u32_be>(ctx.r4.u32) = uint32_t(exponent);
}

// Whole, odd or even.
extern "C" REX_FUNC(sub_8258E580) {
  SBX_CRT_MATH_FALLBACK(sub_8258E580)
  ctx.r3.u64 = uint64_t(crt::IntegerType(ctx.f1.f64));
}

// _copysign
extern "C" REX_FUNC(sub_82590C40) {
  SBX_CRT_MATH_FALLBACK(sub_82590C40)
  ctx.f1.f64 = crt::CopySign(ctx.f1.f64, ctx.f2.f64);
}

// Rounds to a whole number.
extern "C" REX_FUNC(sub_82596650) {
  SBX_CRT_MATH_FALLBACK(sub_82596650)
  ctx.f1.f64 = crt::RoundToWhole(ctx.f1.f64);
}

// An unsigned 64-bit value to a double.
extern "C" REX_FUNC(sub_82590900) {
  SBX_CRT_MATH_FALLBACK(sub_82590900)
  ctx.f1.f64 = crt::UnsignedToDouble(ctx.r3.u64);
}

// _handle_exc: the result at [r4].
extern "C" REX_FUNC(sub_82595C18) {
  SBX_CRT_MATH_FALLBACK(sub_82595C18)
  f64_be* result = At<f64_be>(ctx.r4.u32);
  double value = *result;
  ctx.r3.u64 = uint64_t(crt::HandleMaskedExceptions(g, ctx.r3.u32, &value, ctx.r5.u32));
  *result = value;
}

// _errcode
extern "C" REX_FUNC(sub_82595EB8) {
  SBX_CRT_MATH_FALLBACK(sub_82595EB8)
  ctx.r3.u64 = crt::MathErrorType(ctx.r3.u32);
}

// errno from a matherr type.
extern "C" REX_FUNC(sub_82595E70) {
  SBX_CRT_MATH_FALLBACK(sub_82595E70)
  crt::SetErrnoForMathError(g, ctx.r3.u32);
}

// _umatherr
extern "C" REX_FUNC(sub_82595F00) {
  SBX_CRT_MATH_FALLBACK(sub_82595F00)
  ctx.f1.f64 = crt::CallMathErrorHook(g, ctx.r3.u32, ctx.r4.s32, ctx.f1.f64, ctx.f2.f64,
                                      ctx.f3.f64, ctx.r8.u32);
}

// _except1
extern "C" REX_FUNC(sub_82596110) {
  SBX_CRT_MATH_FALLBACK(sub_82596110)
  ctx.f1.f64 = crt::ReportMathError(g, ctx.r3.u32, ctx.r4.s32, ctx.f1.f64, ctx.f2.f64,
                                    ctx.r7.u32);
}

// _except1 for two arguments.
extern "C" REX_FUNC(sub_825961E8) {
  SBX_CRT_MATH_FALLBACK(sub_825961E8)
  ctx.f1.f64 = crt::ReportMathError2(g, ctx.r3.u32, ctx.r4.s32, ctx.f1.f64, ctx.f2.f64,
                                     ctx.f3.f64, ctx.r8.u32);
}

// _handle_qnan1
extern "C" REX_FUNC(sub_82596008) {
  SBX_CRT_MATH_FALLBACK(sub_82596008)
  ctx.f1.f64 = crt::ReportQuietNaN(g, ctx.r3.s32, ctx.f1.f64, ctx.r5.u32);
}

// _handle_qnan2
extern "C" REX_FUNC(sub_82596090) {
  SBX_CRT_MATH_FALLBACK(sub_82596090)
  ctx.f1.f64 = crt::ReportQuietNaN2(g, ctx.r3.s32, ctx.f1.f64, ctx.f2.f64, ctx.r6.u32);
}

// pow with an infinite argument: the result to [r5].
extern "C" REX_FUNC(sub_8258E5F0) {
  SBX_CRT_MATH_FALLBACK(sub_8258E5F0)
  f64_be* out = At<f64_be>(ctx.r5.u32);
  double result = *out;
  ctx.r3.u64 = uint64_t(crt::PowInfinite(ctx.f1.f64, ctx.f2.f64, &result));
  *out = result;
}
