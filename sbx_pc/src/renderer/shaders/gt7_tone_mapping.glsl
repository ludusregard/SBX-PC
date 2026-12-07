// The GT7 tone mapping operator (Polyphony Digital, "Driving Toward Reality",
// SIGGRAPH 2025), ported from its sample gt7_tone_mapping.cpp (ICtCp mode).
// Frame-buffer values: 1.0 is 100 cd/m^2, linear Rec.2020.
//
// MIT License
//
// Copyright (c) 2025 Polyphony Digital Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

const float kGt7SdrPaperWhite = 250.0;     // cd/m^2
const float kGt7ReferenceLuminance = 100.0;  // cd/m^2 at 1.0

float gt7_smooth_step(float x, float edge0, float edge1) {
  float t = (x - edge0) / (edge1 - edge0);
  if (x < edge0) return 0.0;
  if (x > edge1) return 1.0;
  return t * t * (3.0 - 2.0 * t);
}

// "GT Tone Mapping" curve with convergent shoulder.
struct Gt7Curve {
  float peak, alpha, mid_point, linear_section, toe_strength;
  float k_a, k_b, k_c;
};

Gt7Curve gt7_curve(float monitor_intensity, float alpha, float gray_point, float linear_section,
                   float toe_strength) {
  Gt7Curve c;
  c.peak = monitor_intensity;
  c.alpha = alpha;
  c.mid_point = gray_point;
  c.linear_section = linear_section;
  c.toe_strength = toe_strength;
  float k = (linear_section - 1.0) / (alpha - 1.0);
  c.k_a = c.peak * linear_section + c.peak * k;
  c.k_b = -c.peak * k * exp(linear_section / k);
  c.k_c = -1.0 / (k * c.peak);
  return c;
}

float gt7_curve_eval(Gt7Curve c, float x) {
  if (x < 0.0) return 0.0;
  float weight_linear = gt7_smooth_step(x, 0.0, c.mid_point);
  float weight_toe = 1.0 - weight_linear;
  float shoulder = c.k_a + c.k_b * exp(x * c.k_c);
  if (x < c.linear_section * c.peak) {
    float toe_mapped = c.mid_point * pow(x / c.mid_point, c.toe_strength);
    return weight_toe * toe_mapped + weight_linear * x;
  }
  return shoulder;
}

// SMPTE ST 2084 (PQ), in frame-buffer values.
float gt7_eotf_pq(float n) {
  const float m1 = 0.1593017578125, m2 = 78.84375;
  const float c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
  n = clamp(n, 0.0, 1.0);
  float np = pow(n, 1.0 / m2);
  float l = max(np - c1, 0.0);
  l = l / (c2 - c3 * np);
  l = pow(l, 1.0 / m1);
  return l * 10000.0 / kGt7ReferenceLuminance;
}

float gt7_inverse_eotf_pq(float v) {
  const float m1 = 0.1593017578125, m2 = 78.84375;
  const float c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
  float y = v * kGt7ReferenceLuminance / 10000.0;
  float ym = pow(max(y, 0.0), m1);
  return exp2(m2 * (log2(c1 + c2 * ym) - log2(1.0 + c3 * ym)));
}

vec3 gt7_rgb_to_ictcp(vec3 rgb) {
  float l = (rgb.r * 1688.0 + rgb.g * 2146.0 + rgb.b * 262.0) / 4096.0;
  float m = (rgb.r * 683.0 + rgb.g * 2951.0 + rgb.b * 462.0) / 4096.0;
  float s = (rgb.r * 99.0 + rgb.g * 309.0 + rgb.b * 3688.0) / 4096.0;
  float l_pq = gt7_inverse_eotf_pq(l), m_pq = gt7_inverse_eotf_pq(m), s_pq = gt7_inverse_eotf_pq(s);
  return vec3((2048.0 * l_pq + 2048.0 * m_pq) / 4096.0,
              (6610.0 * l_pq - 13613.0 * m_pq + 7003.0 * s_pq) / 4096.0,
              (17933.0 * l_pq - 17390.0 * m_pq - 543.0 * s_pq) / 4096.0);
}

vec3 gt7_ictcp_to_rgb(vec3 ictcp) {
  float l = ictcp.x + 0.00860904 * ictcp.y + 0.11103 * ictcp.z;
  float m = ictcp.x - 0.00860904 * ictcp.y - 0.11103 * ictcp.z;
  float s = ictcp.x + 0.560031 * ictcp.y - 0.320627 * ictcp.z;
  float l_lin = gt7_eotf_pq(l), m_lin = gt7_eotf_pq(m), s_lin = gt7_eotf_pq(s);
  return vec3(max(3.43661 * l_lin - 2.50645 * m_lin + 0.0698454 * s_lin, 0.0),
              max(-0.79133 * l_lin + 1.9836 * m_lin - 0.192271 * s_lin, 0.0),
              max(-0.0259499 * l_lin - 0.0989137 * m_lin + 1.12486 * s_lin, 0.0));
}

struct Gt7ToneMapping {
  float sdr_correction;
  float target;      // the display's peak, as a frame-buffer value
  float target_ucs;  // its I in ICtCp
  Gt7Curve curve;
};

// `target_luminance` in cd/m^2: the display's peak for HDR (250 to 10,000);
// for SDR, kGt7SdrPaperWhite with `sdr` true (results 0 to 1).
Gt7ToneMapping gt7_tone_mapping(float target_luminance, bool sdr) {
  Gt7ToneMapping t;
  t.sdr_correction = sdr ? kGt7ReferenceLuminance / kGt7SdrPaperWhite : 1.0;
  t.target = target_luminance / kGt7ReferenceLuminance;
  t.curve = gt7_curve(t.target, 0.25, 0.538, 0.444, 1.280);
  t.target_ucs = gt7_rgb_to_ictcp(vec3(t.target)).x;
  return t;
}

// Linear Rec.2020 frame-buffer values in; tone-mapped values out (SDR: 0 to
// 1 for the sRGB curve; HDR: 0 to target for PQ).
vec3 gt7_apply(Gt7ToneMapping t, vec3 rgb) {
  const float kBlendRatio = 0.6, kFadeStart = 0.98, kFadeEnd = 1.16;
  vec3 ucs = gt7_rgb_to_ictcp(rgb);
  vec3 skewed = vec3(gt7_curve_eval(t.curve, rgb.r), gt7_curve_eval(t.curve, rgb.g),
                     gt7_curve_eval(t.curve, rgb.b));
  vec3 skewed_ucs = gt7_rgb_to_ictcp(skewed);
  float chroma_scale = 1.0 - gt7_smooth_step(ucs.x / t.target_ucs, kFadeStart, kFadeEnd);
  vec3 scaled = gt7_ictcp_to_rgb(vec3(skewed_ucs.x, ucs.y * chroma_scale, ucs.z * chroma_scale));
  vec3 blended = (1.0 - kBlendRatio) * skewed + kBlendRatio * scaled;
  return t.sdr_correction * min(blended, vec3(t.target));
}

// Rec.709 <-> Rec.2020 primaries (linear).
vec3 gt7_rec709_to_rec2020(vec3 c) {
  return vec3(dot(c, vec3(0.6274040, 0.3292820, 0.0433136)),
              dot(c, vec3(0.0690970, 0.9195400, 0.0113612)),
              dot(c, vec3(0.0163916, 0.0880132, 0.8955950)));
}
vec3 gt7_rec2020_to_rec709(vec3 c) {
  return vec3(dot(c, vec3(1.6604910, -0.5876411, -0.0728499)),
              dot(c, vec3(-0.1245505, 1.1328999, -0.0083494)),
              dot(c, vec3(-0.0181508, -0.1005789, 1.1187297)));
}
