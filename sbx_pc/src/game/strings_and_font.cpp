// The string table, string formatting, the game's swprintf wrapper and the
// font: set-up, load, layout, glyph vertices and Font::DrawPass. The rotation
// of turned text, the shader compiler and vswprintf stay recompiled.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/c_runtime.h"
#include "game/command_list.h"
#include "game/data_file.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/render_services.h"
#include "game/strings.h"
#include "game/units.h"
#include "game/text_encoding.h"
#include "game/video_output.h"
#include "game/shader_compile.h"
#include "hooks/new_content.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "renderer/device_resources.h"
#include "renderer/resource_hooks.h"

#include <bit>
#include <climits>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>


namespace {
using game::FontIsLoaded;
using game::TheFont;

using game::Font;
using game::FontChannels;
using game::FontPage;
using game::FontShaderSource;
using game::Glyph;
using game::GlyphVertex;
using game::StringTable;
using game::TextStyle;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kPageReadWrite = 4;

// Text::Load's font page and string file masks.
constexpr uint32_t kTextFontPages = 0xF;
constexpr uint32_t kTextStringFiles = 0x8001;

// The font pages' asset ids (22654 to 22657), one word each.
constexpr uint32_t kFontPageAssets = 0x82007BF4;
// Font::OnPageLoaded, the archive's per-page callback.
constexpr uint32_t kFontOnPageLoaded = 0x82109280;
constexpr uint32_t kStringFileAssets = 0x82007D68;  // The string files' asset ids.
constexpr uint32_t kStringsOnLoaded = 0x8210A980;
// The four pixel shaders' HLSL C strings.
constexpr uint32_t kFontShaderTexts = 0x825F32C4;

constexpr float kThousandth = 0.001f;  // 0x820029B0.

// A rotation's turns per degree (0x82007C10).
constexpr double kTurnsPerDegree = 1.0 / 360.0;


StringTable* TheTable() { return At<StringTable>(*At<u32_be>(game::kStringTable)); }

// --- Float steps as the game's code makes them ---

// a * b + c, rounded once.
float FusedMultiplyAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}

using base::TruncateToInt32;

// The low 16 bits of a 64-bit truncation toward zero, held at the type's ends; 0 for a NaN.
uint16_t TruncateToHalfword(double value) {
  constexpr double kTwoTo63 = 9223372036854775808.0;
  if (std::isnan(value) || value < -kTwoTo63) {
    return 0;
  }
  if (value >= kTwoTo63) {
    return 0xFFFF;
  }
  return uint16_t(int64_t(value));
}

// --- The string table ---

// Strings::Init
void StringsInit(Guest& g) {
  u32_be* holder = At<u32_be>(game::kStringTable);
  if (*holder != 0) {
    return;
  }
  *holder = game::memory::AllocateVirtual(g, 0u, uint32_t(sizeof(StringTable)), kMemCommit,
                   kPageReadWrite);  // VirtualAlloc
  StringTable* table = TheTable();
  for (int i = 0; i < StringTable::kFiles; i++) {
    table->files[i] = 0;
    table->use_counts[i] = 0;
  }
  table->file_mask = 0;
}


// Strings::IsLoaded: also needs the font loaded.
bool TableIsLoaded(StringTable* table) {
  bool all = true;
  int asked = 0;
  for (int i = 0; i < StringTable::kFiles; i++) {
    if ((table->file_mask & (1u << i)) == 0) {
      continue;
    }
    if (table->loaded[i] == 0) {
      all = false;
    }
    asked++;
  }
  return asked > 0 && all && FontIsLoaded(TheFont());
}

// Strings::FormatGrouped's "%d" / ",%03d" recursion. The game compares
// magnitude * 0.001 with 1 in float. INT32_MIN's magnitude stays negative and
// prints as itself.
std::u16string GroupedDigits(int32_t magnitude) {
  if (float(magnitude) * kThousandth < 1.0f) {
    const std::string digits = std::to_string(magnitude);
    return std::u16string(digits.begin(), digits.end());
  }
  const int32_t rest = magnitude % 1000;
  std::u16string text = GroupedDigits((magnitude - rest) / 1000);
  const char group[4] = {char('0' + rest / 100), char('0' + rest / 10 % 10),
                         char('0' + rest % 10), 0};
  text += u',';
  text.append(group, group + 3);
  return text;
}

uint32_t Swprintf(Guest& g, uint32_t buffer, uint32_t format, uint32_t args);

// Strings::FormatGrouped: the digits are added to the end of `out`. A
// negative value then puts the whole output after a '-': "-%s" is printed
// into a buffer on the original's frame and copied back (so INT32_MIN gives
// "--2147483648"; the print stops at a 0xFFFF unit, and a long output runs
// past the buffer as in the game).
void StringsFormatGrouped(Guest& g, int32_t value, uint32_t out) {
  constexpr uint32_t kNegativeFormat = 0x82007E24;  // UTF-16 "-%s"
  constexpr uint32_t kFrameBytes = 640;
  constexpr uint32_t kArgument = 32;  // swprintf's va_list, in this frame's parameter area.
  constexpr uint32_t kBuffer = 96;
  const bool negative = value < 0;
  const int32_t magnitude = negative ? int32_t(0u - uint32_t(value)) : value;
  const std::u16string digits = GroupedDigits(magnitude);

  uint32_t end = out;
  while (*At<u16_be>(end) != 0) {
    end += 2;
  }
  for (char16_t c : digits) {
    *At<u16_be>(end) = uint16_t(c);
    end += 2;
  }
  *At<u16_be>(end) = 0;
  if (!negative) {
    return;
  }

  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t buffer = frame.Local(kBuffer);
  *At<guest::be<uint64_t>>(frame.Local(kArgument)) = out;
  Swprintf(g, buffer, kNegativeFormat, frame.Local(kArgument));
  // wcscpy, a unit at a time (the buffer may have run over `out`).
  uint32_t to = out;
  for (uint32_t from = buffer;; from += 2, to += 2) {
    const uint16_t c = *At<u16_be>(from);
    *At<u16_be>(to) = c;
    if (c == 0) {
      break;
    }
  }
}

// --- A string with its arguments ---

// UTF-16 "%%%dd", "%%.%df" and "%%0%dd".
constexpr uint32_t kWidthFormat = 0x82007E40;
constexpr uint32_t kPrecisionFormat = 0x82007E4C;
constexpr uint32_t kZeroPaddedFormat = 0x82007E5C;

// Argument codes, each taking the next 8-byte va_list slot: 0xFFD7 a string
// id (formatted with the slots after it), 0xFFEC-0xFFF5 an int at least
// 0xFFF5 - c wide, 0xFFE2-0xFFEB a double with 0xFFEB - c decimals,
// 0xFFD8-0xFFE1 an int zero-padded to 0xFFE1 - c digits, 0xFFD3 an int with
// thousands separators, 0xFFD2 a number through the font.
constexpr uint16_t kInnerString = 0xFFD7;
constexpr uint16_t kGroupedInt = 0xFFD3;
constexpr uint16_t kFontNumber = 0xFFD2;

// Stack frames of Strings::FormatV and Format; vswprintf and
// Font::FormatNumber are handed pointers into them.
constexpr uint32_t kFormatVFrame = 2752;
constexpr uint32_t kFormatFrame = 2736;
constexpr uint32_t kNumberArgument = 80;
constexpr uint32_t kNumberFormat = 96;
constexpr uint32_t kNumberText = 608;
constexpr uint32_t kNumberTextBytes = 2048;

// A va_list slot: 8 bytes, 8-aligned.
struct IntSlot {
  uint8_t unknown_0[4];
  i32_be value;
};
GUEST_SIZE(IntSlot, 8);
struct StringIdSlot {
  uint8_t unknown_0[6];
  u16_be id;
};
GUEST_SIZE(StringIdSlot, 8);
using DoubleSlot = guest::be<double>;
constexpr uint32_t kSlotBytes = 8;

uint32_t NextSlot(uint32_t& args) {
  const uint32_t slot = (args + kSlotBytes - 1) & ~(kSlotBytes - 1);
  args = slot + kSlotBytes;
  return slot;
}

void Append(u16_be* out, const u16_be* text) {
  while (*out != 0) {
    out++;
  }
  do {
    *out++ = *text;
  } while (*text++ != 0);
}

void ClearNumberText(uint32_t text) {
  std::memset(At<uint8_t>(text), 0, kNumberTextBytes);
}

// Strings::Get: uses the id's low 16 bits. Past the last file, a mod
// package's new text (docs/modding.md, "New text"); any other id returns the
// table itself, as the original leaves it in r3 and callers read it as the
// string.
uint32_t StringsGet(Guest& g, StringTable* table, uint32_t id) {
  const i32_be* first_ids = At<i32_be>(game::kStringFileFirstIds);
  const int32_t index = int32_t(id & 0xFFFF);
  for (int i = 0; i < StringTable::kFiles; i++) {
    if (index < first_ids[i + 1]) {
      // Unit tags ({speed:300} and the like) resolve per the units setting.
      return units::Resolve(g, uint32_t(index),
                            AddressOf(At<game::DataFile>(table->files[i])->Entry(index - first_ids[i], false)));
    }
  }
  if (const uint32_t text = new_content::Strings().Text(uint32_t(index))) {
    return units::Resolve(g, uint32_t(index), text);
  }
  return AddressOf(table);
}

// `args` is a guest va_list.
uint32_t Swprintf(Guest& g, uint32_t buffer, uint32_t format, uint32_t args) {
  return game::crt::FormatWideToBuffer(g, buffer, format, args);  // vswprintf
}

// Strings::FormatV and Strings::Format. Format leaves 0xFFD2 as it is.
uint32_t FormatString(Guest& g, uint32_t table, uint32_t out, uint32_t id, uint32_t args,
                      uint32_t frame_bytes, bool font_numbers) {
  guest::StackFrame frame(g.ctx, frame_bytes);
  const uint32_t argument = frame.Local(kNumberArgument);
  const uint32_t format = frame.Local(kNumberFormat);
  const uint32_t number = frame.Local(kNumberText);
  const uint32_t text = StringsGet(g, At<StringTable>(table), id);
  ClearNumberText(number);

  // Builds the format from the width or precision, then prints the value.
  auto print = [&](uint32_t format_format, uint32_t width, uint64_t value) {
    *At<guest::be<uint64_t>>(argument) = width;
    Swprintf(g, format, format_format, argument);
    *At<guest::be<uint64_t>>(argument) = value;
    Swprintf(g, number, format, argument);
  };

  for (uint32_t at = text; *At<u16_be>(at) != 0; at += 2) {
    const uint16_t c = *At<u16_be>(at);
    if (c == kInnerString) {
      const uint32_t slot = NextSlot(args);
      const uint16_t inner = At<StringIdSlot>(slot)->id;
      ClearNumberText(number);
      Append(At<u16_be>(out), At<u16_be>(game::StringsFormatV(g, table, number, inner, args)));
    } else if (c > 0xFFEB && c <= 0xFFF5) {
      const uint32_t slot = NextSlot(args);
      print(kWidthFormat, 0xFFF5u - c, uint32_t(At<IntSlot>(slot)->value));
      Append(At<u16_be>(out), At<u16_be>(number));
    } else if (c > 0xFFE1 && c <= 0xFFEB) {
      const uint32_t slot = NextSlot(args);
      // Rounded to float, as the game does.
      const double value = float(*At<DoubleSlot>(slot));
      print(kPrecisionFormat, 0xFFEBu - c, std::bit_cast<uint64_t>(value));
      Append(At<u16_be>(out), At<u16_be>(number));
    } else if (c > kInnerString && c <= 0xFFE1) {
      const uint32_t slot = NextSlot(args);
      print(kZeroPaddedFormat, 0xFFE1u - c, uint32_t(At<IntSlot>(slot)->value));
      Append(At<u16_be>(out), At<u16_be>(number));
    } else if (c == kGroupedInt) {
      const uint32_t slot = NextSlot(args);
      ClearNumberText(number);
      StringsFormatGrouped(g, At<IntSlot>(slot)->value, number);
      Append(At<u16_be>(out), At<u16_be>(number));
    } else if (c == kFontNumber && font_numbers) {
      const uint32_t slot = NextSlot(args);
      ClearNumberText(number);
      game::FontFromMultibyte(g, number, uint32_t(At<IntSlot>(slot)->value));
      Append(At<u16_be>(out), At<u16_be>(number));
    } else {
      const u16_be character[2] = {c, 0};
      Append(At<u16_be>(out), character);
    }
  }
  return out;
}


// --- Font::Font and its shaders ---


constexpr uint32_t kFontVertexSource = 0x825F32C0;
constexpr uint32_t kFontVertexElements = 0x825F3280;
constexpr uint32_t kShaderEntry = 0x82001BC4;          // "main".
constexpr uint32_t kVertexShaderProfile = 0x82001BCC;  // "vs_3_0".
constexpr uint32_t kPixelShaderProfile = 0x82007C04;   // "ps_2_0".

// Font::CreateShaders' frame: D3DXCompileShader reads the low words of its
// stack argument slots at +80 and +88.
struct CompileFrame {
  uint8_t linkage[80];
  u32_be unknown_80;  // Never read.
  u32_be errors_out;
  u32_be unknown_88;
  u32_be constant_table_out;
  u32_be shader;
  u32_be errors;
  uint8_t unknown_104[56];
};
GUEST_SIZE(CompileFrame, 160);
GUEST_OFFSET(CompileFrame, errors_out, 84);
GUEST_OFFSET(CompileFrame, shader, 96);

// No error check, as the original.
uint32_t CompileShader(Guest& g, CompileFrame* frame, uint32_t source, uint32_t length,
                       uint32_t profile, uint32_t flags, Guest::Function* create) {
  frame->constant_table_out = 0;
  frame->errors_out = AddressOf(&frame->errors);
  game::D3DXCompileShader(g, source, length, profile, &frame->shader, &frame->errors, nullptr);
  const uint32_t code = g.CallVirtual(At<u32_be>(frame->shader), game::GpuBufferSlots::kPointer);
  const uint32_t shader = g.Call(create, code);
  g.CallVirtual(At<u32_be>(frame->shader), game::GpuBufferSlots::kRelease);
  return shader;
}

// Font::CreateShaders
void FontCreateShaders(Guest& g, Font* font) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(CompileFrame)));
  CompileFrame* frame = At<CompileFrame>(stack.Local(0));
  frame->unknown_80 = 0;
  frame->unknown_88 = 0;
  font->vertex_declaration =
      renderer::device::CreateVertexDeclaration(g, kFontVertexElements);  // CreateVertexDeclaration
  const uint32_t source = *At<u32_be>(kFontVertexSource);
  uint32_t length = 0;
  while (*At<char>(source + length) != 0) {
    length++;
  }
  // Flags 0: in the original r9 is the strlen's last byte read.
  font->vertex_shader = CompileShader(g, frame, source, length, kVertexShaderProfile, 0u,
                                      sub_822A7388);  // VertexShader::Create
  const FontShaderSource* sources = At<FontShaderSource>(game::kFontShaderSources);
  for (int i = 0; i < 4; i++) {
    font->pixel_shaders[i] = CompileShader(g, frame, sources[i].text, sources[i].length,
                                           kPixelShaderProfile, 0u, sub_822A7250);  // PixelShader::Create
  }
}

// Font::Font
void FontConstruct(Guest& g, Font* font) {
  guest::StackFrame stack(g.ctx, 128);  // The original's, the lock's word at +88.
  void* owner = At<void>(g.CallVirtual(At<void>(*At<u32_be>(game::kDisplay)), game::DisplaySlots::kVideoOutput));
  font->video_output = g.CallVirtual(owner, game::VideoOutputSlots::kSettings);
  void* renderer = At<void>(g.CallVirtual(At<void>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene));
  font->command_list = g.CallVirtual(renderer, game::RenderSceneSlots::kCommandList);
  renderer = At<void>(g.CallVirtual(At<void>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene));
  font->render_queue = g.CallVirtual(renderer, game::RenderSceneSlots::kRenderQueue);

  u32_be* lock = At<u32_be>(stack.Local(88));
  *lock = game::VideoOutputLockDevice(g, At<game::DisplaySettings>(uint32_t(font->video_output)));  // Device::Lock
  FontCreateShaders(g, font);
  game::VideoOutputUnlockDevice(g, At<game::DisplaySettings>(uint32_t(font->video_output)), lock);  // Device::Unlock

  for (int i = 0; i < Font::kPages; i++) {
    font->pages[i] = nullptr;
    font->page_files[i] = 0;
  }
  static constexpr uint8_t kColors[10][3] = {
      {255, 234, 0}, {44, 242, 242}, {82, 240, 105}, {198, 66, 14}, {0, 255, 0},
      {127, 127, 127}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
  };
  for (int i = 0; i < 10; i++) {
    for (int c = 0; c < 3; c++) {
      font->colors[i][c] = kColors[i][c];
    }
  }
  font->page_mask = 0;
}

// --- The font's set-up and load ---

// Font::Init
void FontInit(Guest& g) {
  const uint32_t font = game::memory::AllocateVirtual(g, 0u, uint32_t(sizeof(Font)), kMemCommit,
                               kPageReadWrite);  // VirtualAlloc
  *At<u32_be>(game::kFont) = font;
  FontConstruct(g, At<Font>(font));
}

// Font::Load
void FontLoad(Guest& g, Font* font, uint32_t mask) {
  font->page_mask = font->page_mask | mask;
  for (int i = 0; i < Font::kPages; i++) {
    if ((mask & (1u << i)) == 0 || font->page_files[i] != 0) {
      continue;
    }
    font->pages[i] =
        At<FontPage>(game::memory::OperatorNew(g, uint32_t(sizeof(FontPage))));  // operator new
    const uint32_t asset = *Element<u32_be>(kFontPageAssets, i);
    const uint32_t size = game::ArchiveAssetSize(asset);  // Archive::AssetSize
    font->page_files[i] =
        game::memory::AllocateVirtual(g, 0u, size, kMemCommit, kPageReadWrite);  // VirtualAlloc
    font->pages[i]->loaded = 0;
    game::ArchiveLoad(g, asset, font->page_files[i], kFontOnPageLoaded, AddressOf(font->pages[i]),
                      0u,
                      0u);  // Archive::Load
  }
}

// --- The font's layout ---

FontPage* PageOf(Font* font, uint32_t index) {
  return *Element<ptr<FontPage>>(AddressOf(font->pages), index);
}

// In whole pixels, the low 16 bits kept.
float GlyphAdvance(const Font* font, uint16_t c, float glyph_scale) {
  const uint32_t advance = font->page->GlyphFor(c)->Advance();
  return float(TruncateToHalfword(float(advance) * glyph_scale));
}

// Font::SetParams
void FontSetParams(Font* font, TextStyle* style) {
  font->style = style;
  auto start = [](int32_t position, int32_t origin, float scale) {
    const double moved = -std::fma(double(scale) - 1.0, double(float(origin)),
                                   -double(float(position)));
    return float(TruncateToInt32(moved));
  };
  font->start_x = start(style->x, style->scale_origin_x, style->scale_x);
  font->start_y = start(style->y, style->scale_origin_y, style->scale_y);
  font->letter_spacing = float(int32_t(style->letter_spacing));
  font->line_spacing = float(int32_t(style->line_spacing));
}

// Font::LineGlyphs
uint16_t FontLineGlyphs(const u16_be* line) {
  uint16_t count = 0;
  for (; *line != 0; line++) {
    const uint16_t c = *line;
    if (c == game::kPageBreak || c == '\n') {
      break;
    }
    if (!game::IsColorCode(c)) {
      count++;
    }
  }
  return count;
}

// Font::LineWidth: justified text returns the unscaled advances alone.
float FontLineWidth(Font* font, const u16_be* line) {
  float width = 0.0f;
  for (; *line != 0; line++) {
    const uint16_t c = *line;
    if (c == game::kPageBreak || c == '\n') {
      break;
    }
    if (game::IsColorCode(c)) {
      continue;
    }
    const TextStyle* style = font->style;
    const float advance = GlyphAdvance(font, c, style->glyph_scale_x);
    if (style->horizontal_align == TextStyle::kJustify) {
      width = advance + width;
    } else {
      width = (advance + font->letter_spacing) + width;
    }
  }
  const TextStyle* style = font->style;
  if (style->horizontal_align == TextStyle::kJustify) {
    return width;
  }
  return (width - font->letter_spacing) * style->scale_x;
}

}  // namespace

// Font::TextWidth: a '\n' counts its own advance in the line it starts.
float game::FontTextWidth(Guest& g, Font* font, TextStyle* style, const u16_be* text) {
  g.ctx.fpscr.disableFlushMode();
  FontSetParams(font, style);
  font->page = PageOf(font, style->page);
  const bool justified = style->horizontal_align == TextStyle::kJustify;
  float widest = 0.0f;
  float line = 0.0f;
  for (; *text != 0; text++) {
    const uint16_t c = *text;
    if (c == game::kPageBreak) {
      break;
    }
    if (c == '\n') {
      if (line > widest) {
        widest = line;
      }
      line = 0.0f;
    } else if (game::IsColorCode(c)) {
      continue;
    }
    const float advance = GlyphAdvance(font, c, style->glyph_scale_x);
    line = (justified ? advance : advance + font->letter_spacing) + line;
  }
  if (line > widest) {
    widest = line;
  }
  return (widest - font->letter_spacing) * style->scale_x;
}

namespace {

// Font::LineX: justify sets the letter spacing. An unknown alignment returns
// the line's width.
float FontLineX(Font* font, const u16_be* line) {
  const float line_width = FontLineWidth(font, line);
  const float width = float(TruncateToInt32(line_width));
  const TextStyle* style = font->style;
  const float box_width = float(int32_t(style->box_width));
  switch (uint32_t(style->horizontal_align)) {
    case TextStyle::kAlignStart:
      return font->start_x;
    case TextStyle::kAlignCenter: {
      const float middle = FusedMultiplyAdd(box_width * style->scale_x, 0.5f, font->start_x);
      return float(TruncateToInt32(FusedMultiplyAdd(-width, 0.5f, middle)));
    }
    case TextStyle::kAlignEnd: {
      const float right = FusedMultiplyAdd(box_width, style->scale_x, font->start_x);
      return float(TruncateToInt32(right - width));
    }
    case TextStyle::kJustify: {
      const uint16_t glyphs = FontLineGlyphs(line);
      const float start = font->start_x;
      if (glyphs > 1) {
        font->letter_spacing = (box_width - width) / float(int32_t(glyphs) - 1);
      }
      return start;
    }
    default:
      return line_width;
  }
}

// Font::LineY: justify sets the line spacing. An unknown alignment returns
// nothing; the caller's f1 stays.
std::optional<float> FontLineY(Font* font, uint16_t line_count, uint16_t line) {
  const TextStyle* style = font->style;
  const float glyph_scale_y = style->glyph_scale_y;
  const float scale_y = style->scale_y;
  const uint16_t line_height =
      TruncateToHalfword(float(font->page->header->cell_height) * glyph_scale_y);
  const float height = float(line_height);
  const float spacing = font->line_spacing;
  const float lines = float(line_count);
  const float index = float(line);
  const float block = FusedMultiplyAdd(height + spacing, lines, -spacing) * scale_y;
  const int32_t box_height = style->box_height;

  switch (uint32_t(style->vertical_align)) {
    case TextStyle::kAlignStart:
      return FusedMultiplyAdd((height + spacing) * index, scale_y, font->start_y);
    case TextStyle::kAlignCenter: {
      const float middle = FusedMultiplyAdd(float(box_height / 2), scale_y, font->start_y);
      const float top = FusedMultiplyAdd(-block, 0.5f, middle);
      return FusedMultiplyAdd((height + spacing) * index, scale_y, top);
    }
    case TextStyle::kAlignEnd: {
      const float bottom = FusedMultiplyAdd(float(box_height), scale_y, font->start_y);
      return FusedMultiplyAdd((height + spacing) * index, scale_y, bottom - block);
    }
    case TextStyle::kJustify: {
      if (line_count <= 1) {
        return float(font->start_y);
      }
      const int32_t fill = int32_t(uint32_t(box_height) - uint32_t(line_height) * line_count);
      const float new_spacing = float(fill / (int32_t(line_count) - 1));
      font->line_spacing = new_spacing;
      return FusedMultiplyAdd((height + new_spacing) * index, scale_y, font->start_y);
    }
    default:
      return std::nullopt;
  }
}

// Font::CountGlyphs: returns the text's length.
uint32_t FontCountGlyphs(Font* font, u32_be* counts, const u16_be* text) {
  uint32_t length = 0;
  while (text[length] != 0) {
    length++;
  }
  for (uint32_t i = 0; i < length; i++) {
    const uint16_t c = text[i];
    if (c == '\n' || c == ' ' || game::IsColorCode(c)) {
      continue;
    }
    counts[font->page->GlyphFor(c)->Channel()] += 1;
  }
  return length;
}

// Font::OutCode: 1 left, 2 right, 4 inside; 8 above, 16 below, 32 inside.
uint32_t FontOutCode(const Font* font, float x, float y) {
  const TextStyle* style = font->style;
  const float left = float(int32_t(style->clip_left));
  const float right = float(int32_t(uint32_t(int32_t(style->clip_left)) +
                                    uint32_t(int32_t(style->clip_width))));
  const float top = float(int32_t(style->clip_top));
  const float bottom = float(int32_t(uint32_t(int32_t(style->clip_top)) +
                                     uint32_t(int32_t(style->clip_height))));
  uint32_t code = x < left ? 1 : x > right ? 2 : 4;
  code |= y < top ? 8 : y > bottom ? 16 : 32;
  return code;
}

// Font::ClipGlyph: false when the glyph is wholly outside.
bool FontClipGlyph(Font* font, GlyphVertex* vertices) {
  const TextStyle* style = font->style;
  const int32_t left = style->clip_left;
  if (left == 0 && style->clip_top == 0 && style->clip_width == 0 && style->clip_height == 0) {
    return true;
  }
  auto edge = [](int32_t start, int32_t size) {
    return float(int32_t(uint32_t(start) + uint32_t(size)));
  };
  // Vertex 0 is the top left, 1 the top right, 2 the bottom left.
  if (vertices[0].y > edge(style->clip_top, style->clip_height) ||
      vertices[2].y < float(int32_t(style->clip_top)) ||
      vertices[0].x > edge(style->clip_left, style->clip_width) ||
      vertices[1].x < float(left)) {
    return false;
  }
  for (int i = 0; i < 6; i++) {
    GlyphVertex& vertex = vertices[i];
    const uint32_t code = FontOutCode(font, vertex.x, vertex.y);
    if ((code & 4) && (code & 32)) {
      continue;
    }
    if (code & 1) {
      const float old_x = vertex.x;
      const float x = float(int32_t(font->style->clip_left));
      vertex.x = x;
      const float texels = (x - old_x) / font->style->scale_x;
      vertex.u = texels / float(uint32_t(font->page->texture_width)) + vertex.u;
    } else if (code & 2) {
      const float old_x = vertex.x;
      const float x = edge(font->style->clip_left, font->style->clip_width);
      vertex.x = x;
      const float texels = (old_x - x) / font->style->scale_x;
      vertex.u = vertex.u - texels / float(uint32_t(font->page->texture_width));
    }
    if (code & 8) {
      const float old_y = vertex.y;
      const float y = float(int32_t(font->style->clip_top));
      vertex.y = y;
      const float texels = (y - old_y) / font->style->scale_y;
      vertex.v = texels / float(uint32_t(font->page->texture_height)) + vertex.v;
    } else if (code & 16) {
      const float old_y = vertex.y;
      const float y = edge(font->style->clip_top, font->style->clip_height);
      vertex.y = y;
      const float texels = (old_y - y) / font->style->scale_y;
      vertex.v = vertex.v - texels / float(uint32_t(font->page->texture_height));
    }
  }
  return true;
}

// Font::RotateVertex: the vertex's position through the font's transform, as a point
// (w 1). The point sits at +80 of the original's 112-byte frame.
void RotateVertex(Guest& g, Font* font, GlyphVertex* vertex) {
  guest::StackFrame frame(g.ctx, 112);
  game::Vector* point = At<game::Vector>(frame.Local(80));
  point->x = vertex->x;
  point->y = vertex->y;
  point->z = vertex->z;
  point->w = 1.0f;
  game::VectorTransform(g, point, &font->transform, point);  // Vector::Transform
  vertex->x = point->x;
  vertex->y = point->y;
  vertex->z = point->z;
}

// Font::AddGlyph. A zero-width cell or a sheet narrower than a cell leaves no
// columns; the original's divisions by that trap only to log and give 0, so
// the glyph's cell is taken as a column of row 0.
void FontAddGlyph(Guest& g, Font* font, uint16_t c, uint32_t color, double x, double y) {
  const FontPage* page = font->page;
  const game::GlyphTableHeader* header = page->header;
  const Glyph* glyph = page->GlyphFor(c);
  const TextStyle* style = font->style;
  const uint32_t cell_width = header->cell_width;
  const uint32_t cell_height = header->cell_height;
  const uint32_t texture_width = page->texture_width;
  const uint32_t texture_height = page->texture_height;
  const uint32_t columns = cell_width != 0 ? uint16_t(texture_width / cell_width) : 0;
  const uint32_t cell = glyph->cell;
  const uint32_t column = columns != 0 ? cell % columns : cell;
  const uint32_t row = columns != 0 ? cell / columns : 0;

  const float width = (style->glyph_scale_x * style->scale_x) * float(cell_width);
  const float height = (style->glyph_scale_y * style->scale_y) * float(cell_height);
  const float u0 = float(column * cell_width) / float(texture_width);
  const float u1 = float(cell_width) / float(texture_width) + u0;
  const float v0 = float(row * cell_height) / float(texture_height);
  const float v1 = float(cell_height) / float(texture_height) + v0;
  const float x0 = float(x), x1 = float(double(width) + x);
  const float y0 = float(y), y1 = float(double(height) + y);

  FontChannels* channels = At<FontChannels>(game::kFontChannels);
  const uint32_t channel = glyph->Channel();
  GlyphVertex* vertices = At<GlyphVertex>(channels->write_pointers[channel]);
  const GlyphVertex corners[6] = {
      {x0, y0, 0.0f, color, u0, v0}, {x1, y0, 0.0f, color, u1, v0},
      {x0, y1, 0.0f, color, u0, v1}, {x0, y1, 0.0f, color, u0, v1},
      {x1, y0, 0.0f, color, u1, v0}, {x1, y1, 0.0f, color, u1, v1},
  };
  for (int i = 0; i < 6; i++) {
    vertices[i] = corners[i];
  }

  const float turns = float(double(float(style->rotation)) * kTurnsPerDegree);
  if (turns != float(TruncateToInt32(turns))) {
    for (int i = 0; i < 6; i++) {
      RotateVertex(g, font, &vertices[i]);
    }
  } else if (!FontClipGlyph(font, vertices)) {
    channels->glyph_counts[channel] -= 1;
    return;
  }
  channels->write_pointers[channel] += 6 * uint32_t(sizeof(GlyphVertex));
}

// Font::BuildVertices: 0xFFD6 restores the style's color, 0xFFF6-0xFFFF pick
// the font's ten colors; alpha stays the style's. Page breaks are walked
// through too.
void FontSetUpRotation(Guest& g, Font* font);

void FontBuildVertices(Guest& g, Font* font, const u16_be* text) {
  guest::StackFrame frame(g.ctx, 208);  // The original's, so SetUpRotation's matrices sit as they did.
  uint32_t length = 0;
  while (text[length] != 0) {
    length++;
  }
  uint16_t line_count = 1;
  for (const u16_be* c = text; *c != 0 && *c != game::kPageBreak; c++) {
    if (*c == '\n') {
      line_count++;
    }
  }

  const TextStyle* style = font->style;
  const uint32_t alpha = uint8_t(TruncateToHalfword(style->alpha * 255.0f));
  auto argb = [alpha](uint32_t red, uint32_t green, uint32_t blue) {
    return alpha << 24 | red << 16 | green << 8 | blue;
  };
  uint32_t color = argb(style->red, style->green, style->blue);

  // A line's start; LineY leaves x as y for an unknown alignment.
  float x = 0.0f, y = 0.0f;
  auto start_line = [&](const u16_be* line, uint16_t index) {
    x = FontLineX(font, line);
    y = FontLineY(font, line_count, index).value_or(x);
  };
  start_line(text, 0);

  const float turns = float(double(float(font->style->rotation)) * kTurnsPerDegree);
  if (turns != float(TruncateToInt32(turns))) {
    FontSetUpRotation(g, font);
  }

  uint16_t line = 0;
  for (uint32_t i = 0; i < length; i++) {
    const uint16_t c = text[i];
    style = font->style;
    const float advance = GlyphAdvance(font, c, style->glyph_scale_x);
    if (c == '\n') {
      line++;
      start_line(&text[i + 1], line);
      continue;
    }
    if (c == game::kColorCode) {
      color = argb(font->style->red, font->style->green, font->style->blue);
      continue;
    }
    if (c >= game::kFirstColorCode) {
      const uint8_t* rgb = font->colors[0xFFFF - c];
      color = argb(rgb[0], rgb[1], rgb[2]);
      continue;
    }
    if (c != ' ') {
      FontAddGlyph(g, font, c, color, x, y);
      style = font->style;
      if (style->second_pass != 0) {
        game::FontPoint* point =
            Element<game::FontPoint>(AddressOf(font->second_pass_points), i);
        point->x = FusedMultiplyAdd(style->second_offset_x, style->scale_x, x);
        point->y = FusedMultiplyAdd(style->second_offset_y, style->scale_y, y);
      }
      style = font->style;
    }
    x = FusedMultiplyAdd(font->letter_spacing + advance, style->scale_x, x);
  }
}

// Font::SetUpRotation's frame: the matrices it builds and hands the matrix
// library.
struct RotationFrame {
  uint8_t linkage[80];
  game::Matrix identity;
  uint8_t unknown_144[16];
  game::Matrix to_pivot;  // Then to the pivot and turned.
  game::Matrix turn;      // Then back from the pivot.
  uint8_t unknown_288[64];
};
GUEST_SIZE(RotationFrame, 352);
GUEST_OFFSET(RotationFrame, identity, 80);
GUEST_OFFSET(RotationFrame, to_pivot, 160);
GUEST_OFFSET(RotationFrame, turn, 224);

using game::Identity;

// Font::SetUpRotation: the transform turns the text by the style's rotation
// about its scale origin (x + scale_origin_x, y + scale_origin_y).
void FontSetUpRotation(Guest& g, Font* font) {
  constexpr float kDegreesToRadians = 0.017453292f;  // 0x82002920
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(RotationFrame)));
  RotationFrame* frame = At<RotationFrame>(stack.Local(0));
  const TextStyle* style = font->style;
  const float angle = style->rotation * kDegreesToRadians;
  const uint32_t pivot_x = uint32_t(int32_t(style->x)) + uint32_t(int32_t(style->scale_origin_x));
  const uint32_t pivot_y = uint32_t(int32_t(style->y)) + uint32_t(int32_t(style->scale_origin_y));

  frame->identity = Identity();
  renderer::Memcpy(g, AddressOf(&font->transform), AddressOf(&frame->identity), 64u);  // memcpy

  frame->to_pivot = Identity();
  frame->to_pivot.position.x = float(int32_t(0u - pivot_x));
  frame->to_pivot.position.y = float(int32_t(0u - pivot_y));
  frame->to_pivot.position.z = 0.0f;
  game::MatrixRotationZ(g, &frame->turn, angle);  // Matrix::RotateZ
  game::MatrixMultiply(g, &frame->to_pivot, &frame->to_pivot, &frame->turn);  // Matrix::Multiply

  frame->turn = Identity();
  frame->turn.position.x = float(int32_t(pivot_x));
  frame->turn.position.y = float(int32_t(pivot_y));
  frame->turn.position.z = 0.0f;
  game::MatrixMultiply(g, &font->transform, &frame->to_pivot, &frame->turn);  // Matrix::Multiply
}

// Font::LayOutPositioned: the second pass, in the second color. Each drawn
// character goes where the first pass put it (second_pass_points); line x and
// y are worked out only for what justify sets.
void FontLayOutPositioned(Guest& g, Font* font, const u16_be* text) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, so SetUpRotation's matrices sit as they did.
  uint32_t length = 0;
  while (text[length] != 0) {
    length++;
  }
  uint16_t line_count = 1;
  for (const u16_be* c = text; *c != 0 && *c != game::kPageBreak; c++) {
    if (*c == '\n') {
      line_count++;
    }
  }

  const TextStyle* style = font->style;
  const uint32_t alpha = uint8_t(TruncateToHalfword(style->second_alpha * 255.0f));
  const uint32_t color = alpha << 24 | uint32_t(style->second_red) << 16 |
                         uint32_t(style->second_green) << 8 | uint32_t(style->second_blue);

  FontLineX(font, text);
  FontLineY(font, line_count, 0);

  const float turns = float(double(float(font->style->rotation)) * kTurnsPerDegree);
  if (turns != float(TruncateToInt32(turns))) {
    FontSetUpRotation(g, font);
  }

  for (uint32_t i = 0; i < length; i++) {
    const uint16_t c = text[i];
    if (c == ' ' || c == '\n' || game::IsColorCode(c)) {
      continue;
    }
    const game::FontPoint* point =
        Element<game::FontPoint>(AddressOf(font->second_pass_points), i);
    const double x = point->x;
    const double y = point->y;
    FontAddGlyph(g, font, c, color, x, y);
  }
}

// --- The draw's commands ---


// Payload slots of the commands the font records.
struct TextureValue {
  u32_be sampler;
  u32_be texture;
  uint8_t unknown_8[8];
};
struct StateValue {
  u32_be state;
  u32_be value;
  uint8_t unknown_8[8];
};
struct ScissorValue {
  u16_be left;
  u16_be top;
  u16_be width;
  u16_be height;
  uint8_t unknown_8[8];
};
struct ObjectValue {  // A vertex declaration or shader.
  u32_be object;
  uint8_t unknown_4[12];
};
GUEST_SIZE(TextureValue, 16);
GUEST_SIZE(StateValue, 16);
GUEST_SIZE(ScissorValue, 16);
GUEST_SIZE(ObjectValue, 16);

constexpr uint32_t kSetRenderState = 1;
constexpr uint32_t kSetSamplerState = 2;
constexpr uint32_t kSetTexture = 4;
constexpr uint32_t kSetVertexShader = 8;
constexpr uint32_t kSetPixelShader = 9;
constexpr uint32_t kSetVertexDeclaration = 10;
constexpr uint32_t kDrawPrimitiveUp = 19;
constexpr uint32_t kInlineData = 21;
constexpr uint32_t kSetScissorRect = 31;
constexpr uint32_t kEndCommands = 36;

// Device render and sampler state ids and values.
constexpr uint32_t kCullMode = 56;
constexpr uint32_t kAlphaBlendEnable = 60;
constexpr uint32_t kSourceBlend = 72;
constexpr uint32_t kDestinationBlend = 76;
constexpr uint32_t kScissorTestEnable = 200;
constexpr uint32_t kViewportEnable = 308;  // Probably: off while the text is drawn.
constexpr uint32_t kSourceAlpha = 6;
constexpr uint32_t kInverseSourceAlpha = 7;
constexpr uint32_t kMagFilter = 16;
constexpr uint32_t kMinFilter = 20;
constexpr uint32_t kMipFilter = 24;
constexpr uint32_t kTriangleList = 4;
constexpr uint32_t kVerticesPerGlyph = 6;

// The depth the second pass is drawn at (0x820067E0); the first is at 0.
constexpr float kSecondPassDepth = -1000.0f;

class Recorder {
 public:
  Recorder(Guest& g, uint32_t list) : g_(g), list_(list) {}

  template <typename T>
  T* Slot() {
    return At<T>(game::CommandListTake(g_, At<game::CommandList>(list_), 1u));  // CommandList::AllocateSlots
  }
  void Begin(uint32_t id, uint32_t count) {
    game::Command* command = Slot<game::Command>();
    command->command = id;
    command->count = count;
    command->argument = 0;
  }
  void RenderState(uint32_t state, uint32_t value) {
    StateValue* slot = Slot<StateValue>();
    slot->state = state;
    slot->value = value;
  }
  void SamplerState(uint32_t state, uint32_t value) {
    game::SamplerStateItem* slot = Slot<game::SamplerStateItem>();
    slot->sampler = 0;
    slot->state = state;
    slot->value = value;
  }
  void Object(uint32_t id, uint32_t object) {
    Begin(id, 1);
    Slot<ObjectValue>()->object = object;
  }

 private:
  Guest& g_;
  uint32_t list_;
};

// Font::DrawPass: `pass` 1 is the second pass, laid out by
// Font::LayOutPositioned (recompiled). Records one chunk and hands it to the
// render queue (slot 4) at the style's layer + 1.
void FontDrawPass(Guest& g, Font* font, uint32_t text, uint32_t pass) {
  if (text == 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, 192);  // The original's, so the layouts' matrices sit as they did.
  FontChannels* channels = At<FontChannels>(game::kFontChannels);
  for (u32_be& count : channels->glyph_counts) {
    count = 0;
  }
  if (FontCountGlyphs(font, channels->glyph_counts, At<u16_be>(text)) == 0) {
    return;
  }
  const uint32_t list = font->command_list;
  const uint32_t queue = font->render_queue;
  game::CommandListOpenChunk(g, At<game::CommandList>(list));  // CommandList::OpenChunk
  Recorder record(g, list);

  game::CommandChunkHeader* start = record.Slot<game::CommandChunkHeader>();
  channels->first_slot = AddressOf(start);
  start->kind = 5;
  start->link = 0;

  record.Begin(kSetTexture, 1);
  TextureValue* texture = record.Slot<TextureValue>();
  texture->sampler = 0;
  texture->texture = font->page->texture;

  record.Begin(kSetRenderState, 5);
  record.RenderState(kAlphaBlendEnable, 1);
  record.RenderState(kSourceBlend, kSourceAlpha);
  record.RenderState(kDestinationBlend, kInverseSourceAlpha);
  record.RenderState(kViewportEnable, 0);
  record.RenderState(kCullMode, 0);

  const TextStyle* style = font->style;
  if (style->clip_left == 0 && style->clip_top == 0 && style->clip_width == 0 &&
      style->clip_height == 0) {
    record.Begin(kSetRenderState, 1);
    record.RenderState(kScissorTestEnable, 0);
  } else {
    record.Begin(kSetScissorRect, 1);
    ScissorValue* scissor = record.Slot<ScissorValue>();
    scissor->left = uint16_t(int32_t(font->style->clip_left));
    scissor->top = uint16_t(int32_t(font->style->clip_top));
    scissor->width = uint16_t(int32_t(font->style->clip_width));
    scissor->height = uint16_t(int32_t(font->style->clip_height));
  }

  record.Begin(kSetSamplerState, 3);
  record.SamplerState(kMipFilter, 2);
  record.SamplerState(kMinFilter, 1);
  record.SamplerState(kMagFilter, 1);
  record.Object(kSetVertexDeclaration, font->vertex_declaration);
  record.Object(kSetVertexShader, font->vertex_shader);

  for (int i = 0; i < 4; i++) {
    const uint32_t vertex_count = channels->glyph_counts[i] * kVerticesPerGlyph;
    uint32_t vertices = 0;
    if (vertex_count != 0) {
      const uint32_t bytes = vertex_count * uint32_t(sizeof(GlyphVertex));
      record.Begin(kInlineData, bytes);
      vertices = game::CommandListTakeBytes(g, At<game::CommandList>(list), bytes, 0u);  // CommandList::AllocateBytes
    }
    channels->write_pointers[i] = vertices;
    channels->vertices[i] = vertices;
  }

  if (pass != 0) {
    FontLayOutPositioned(g, font, At<u16_be>(text));
  } else {
    FontBuildVertices(g, font, At<u16_be>(text));
  }

  for (int i = 0; i < 4; i++) {
    // Counts after clipping.
    const uint32_t vertex_count = channels->glyph_counts[i] * kVerticesPerGlyph;
    if (vertex_count == 0) {
      continue;
    }
    record.Object(kSetPixelShader, font->pixel_shaders[i]);
    record.Begin(kDrawPrimitiveUp, 1);
    game::InlineDrawItem* draw = record.Slot<game::InlineDrawItem>();
    draw->type = kTriangleList;
    draw->count = uint16_t(vertex_count);
    draw->stride = uint16_t(sizeof(GlyphVertex));
    draw->vertices = channels->vertices[i];
  }

  record.Begin(kSetRenderState, 1);
  record.RenderState(kViewportEnable, 1);
  record.Begin(kEndCommands, 0);
  game::CommandListCloseChunk(At<game::CommandList>(list));  // CommandList::CloseChunk

  if (channels->first_slot != 0) {
    const uint32_t first = channels->first_slot;
    g.ctx.f1.f64 = pass != 0 ? kSecondPassDepth : 0.0f;
    g.CallVirtual(At<u32_be>(queue), game::RenderQueueSlots::kSubmit, first,
                  uint32_t(int32_t(font->style->layer) + 1));  // RenderQueue::Add
  }
  channels->first_slot = 0;
}

// Font::Draw
void FontDraw(Guest& g, Font* font, TextStyle* style, uint32_t text) {
  FontSetParams(font, style);
  font->page = PageOf(font, style->page);
  FontDrawPass(g, font, text, 0);
  if (font->style->second_pass != 0) {
    font->page = PageOf(font, font->style->second_page);
    FontDrawPass(g, font, text, 1);
  }
}

}  // namespace

// The game's static initializer for kFontShaderSources.
void game::SetFontShaderSources() {
  FontShaderSource* sources = At<FontShaderSource>(game::kFontShaderSources);
  for (int i = 0; i < 4; i++) {
    const uint32_t text = *Element<u32_be>(kFontShaderTexts, i);
    const char* source = At<char>(text);
    uint32_t length = 0;
    while (source[length] != 0) {
      length++;
    }
    sources[i].text = text;
    sources[i].length = length;
    sources[i].unknown_8 = 0;
  }
}


namespace game {

// Font::FromMultibyte: 8-bit (Shift-JIS) text to the font's 16-bit characters. A lead
// byte (129 to 159, 224 to 254) takes the next byte with it, even a terminator; '\n'
// stays as it is, the rest go through the character conversion.
uint32_t FontFromMultibyte(Guest& g, uint32_t out, uint32_t text) {
  u16_be* characters = At<u16_be>(out);
  const uint8_t* in = At<uint8_t>(text);
  uint32_t count = 0;
  while (*in != 0) {
    uint32_t code = *in;
    if ((code > 128 && code <= 159) || (code > 223 && code <= 254)) {
      in++;
      code = code << 8 | *in;
    }
    if (code == '\n') {
      characters[count] = '\n';
    } else {
      characters[count] = uint16_t(game::ShiftJisCodeToUnicode(code));  // mbtowc's table
    }
    in++;
    count++;
  }
  characters[count] = 0;
  return out;
}

uint32_t PageCount(const u16_be* text) {
  uint32_t count = 0;
  for (; *text != 0; text++) {
    if (*text == kPageBreak) {
      count++;
    }
  }
  return count;
}

void CopyPage(u16_be* out, const u16_be* text, int32_t page, int32_t skip) {
  while (page > 0 && *text != 0) {
    if (*text == kPageBreak) {
      page--;
    }
    text++;
  }
  u16_be* end = out;
  while (*end != 0) {
    end++;
  }
  for (; *text != 0 && *text != kPageBreak; text++) {
    if (skip <= 0) {
      *end++ = *text;
      *end = 0;
    }
    if (*text == '\n') {
      skip--;
    }
  }
}

uint32_t StringsFormatV(Guest& g, uint32_t table, uint32_t out, uint32_t id, uint32_t args) {
  return FormatString(g, table, out, id, args, kFormatVFrame, true);
}

uint32_t StringsFormat(Guest& g, uint32_t table, uint32_t out, uint32_t id, uint32_t args) {
  return FormatString(g, table, out, id, args, kFormatFrame, false);
}

void TextDraw(Guest& g, TextStyle* style, uint32_t text) { FontDraw(g, TheFont(), style, text); }

void ReleaseXpr(Guest& g, u32_be* slot) {
  const uint32_t xpr = *slot;
  if (xpr == 0) {
    return;
  }
  game::XprFree(g, At<XPR>(xpr));  // XPR::~XPR
  memory::OperatorDelete(g, xpr);  // operator delete
  *slot = 0;
}

// Text::Init: once at boot.
void TextInit(Guest& g) {
  FontInit(g);
  StringsInit(g);
}

// Strings::Load: the files in `mask` asked for (each use counted); a file
// not in memory yet is read into new memory, its loaded flag set by the
// archive's callback.
void StringsLoad(Guest& g, StringTable* table, uint32_t mask) {
  table->file_mask = table->file_mask | mask;
  for (int i = 0; i < StringTable::kFiles; i++) {
    if ((mask & (1u << i)) == 0) {
      continue;
    }
    table->use_counts[i] += 1;
    if (table->files[i] != 0) {
      continue;
    }
    table->loaded[i] = 0;
    const uint32_t asset = At<u32_be>(kStringFileAssets)[i];
    const uint32_t size = ArchiveAssetSize(asset);  // Archive::GetSize
    const uint32_t file = memory::AllocateVirtual(g, 0u, size, kMemCommit, kPageReadWrite);  // VirtualAlloc
    table->files[i] = file;
    ArchiveLoad(g, At<u32_be>(kStringFileAssets)[i], file, kStringsOnLoaded,
                AddressOf(&table->loaded[i]), 0u, 0u);
  }
}

// Text::Load
void TextLoad(Guest& g) {
  FontLoad(g, TheFont(), kTextFontPages);
  StringsLoad(g, TheTable(), kTextStringFiles);
}

Font* TheFont() { return At<Font>(*At<u32_be>(game::kFont)); }

// Font::IsLoaded
bool FontIsLoaded(Font* font) {
  int asked = 0;
  for (int i = 0; i < Font::kPages; i++) {
    if ((font->page_mask & (1u << i)) == 0) {
      continue;
    }
    asked++;
    if (font->pages[i]->loaded == 0) {
      return false;
    }
  }
  return asked != 0;
}

// Text::IsLoaded
bool TextIsLoaded() { return TableIsLoaded(TheTable()) && FontIsLoaded(TheFont()); }

}  // namespace game

#define SBX_STRINGS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();             \
  Guest g(ctx, base);

// --- The string table ---

// Strings::Init
extern "C" GUEST_FUNC(sub_8210A990) {
  SBX_STRINGS_FALLBACK(sub_8210A990)
  StringsInit(g);
}

// Strings::OnLoaded: archive callback; r6 is the file's loaded flag.
extern "C" GUEST_FUNC(sub_8210A980) {
  SBX_STRINGS_FALLBACK(sub_8210A980)
  *At<u32_be>(ctx.r6.u32) = 1;
}

// Strings::Load: r4 a file mask.
extern "C" GUEST_FUNC(sub_8210AA00) {
  SBX_STRINGS_FALLBACK(sub_8210AA00)
  game::StringsLoad(g, At<StringTable>(ctx.r3.u32), ctx.r4.u32);
}

// Strings::Release: r4 is a file mask.
void game::StringsRelease(Guest& g, StringTable* table, uint32_t mask) {
  for (int i = 0; i < StringTable::kFiles; i++) {
    const uint32_t bit = 1u << i;
    if ((mask & bit) == 0 || table->files[i] == 0) {
      continue;
    }
    table->use_counts[i] -= 1;
    if (table->use_counts[i] != 0) {
      continue;
    }
    game::memory::FreeVirtual(g, table->files[i], 0u, kMemRelease);  // VirtualFree
    table->files[i] = 0;
    table->loaded[i] = 0;
    table->file_mask &= ~bit;
  }
}
extern "C" GUEST_FUNC(sub_8210A668) {
  SBX_STRINGS_FALLBACK(sub_8210A668)
  game::StringsRelease(g, At<StringTable>(ctx.r3.u32), ctx.r4.u32);
}

// Font::IsLoaded
extern "C" GUEST_FUNC(sub_821082C0) {
  SBX_STRINGS_FALLBACK(sub_821082C0)
  ctx.r3.u64 = FontIsLoaded(At<Font>(ctx.r3.u32));
}

// Strings::IsLoaded
extern "C" GUEST_FUNC(sub_8210A898) {
  SBX_STRINGS_FALLBACK(sub_8210A898)
  ctx.r3.u64 = TableIsLoaded(At<StringTable>(ctx.r3.u32));
}

// Text::IsLoaded
extern "C" GUEST_FUNC(sub_8220FA18) {
  SBX_STRINGS_FALLBACK(sub_8220FA18)
  ctx.r3.u64 = game::TextIsLoaded() ? 1 : 0;
}

// Strings::Get
extern "C" GUEST_FUNC(sub_8210A930) {
  SBX_STRINGS_FALLBACK(sub_8210A930)
  ctx.r3.u64 = StringsGet(g, At<StringTable>(ctx.r3.u32), ctx.r4.u32);
}

// Strings::FormatGrouped: r3 unused.
extern "C" GUEST_FUNC(sub_8210A7B0) {
  SBX_STRINGS_FALLBACK(sub_8210A7B0)
  const uint32_t out = ctx.r5.u32;
  StringsFormatGrouped(g, ctx.r4.s32, out);
  ctx.r3.u64 = out;
}

// Strings::FormatV
extern "C" GUEST_FUNC(sub_8210AAC0) {
  SBX_STRINGS_FALLBACK(sub_8210AAC0)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = game::StringsFormatV(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Strings::Format: varargs from r6; r6-r10 are stored into the caller's
// parameter area so the rest follow them as one va_list.
extern "C" GUEST_FUNC(sub_8210ACF0) {
  SBX_STRINGS_FALLBACK(sub_8210ACF0)
  ctx.fpscr.disableFlushMode();
  struct CallerParameters {
    uint8_t unknown_0[40];
    guest::be<uint64_t> varargs[5];  // r6 to r10; the rest follow.
  };
  CallerParameters* parameters = At<CallerParameters>(ctx.r1.u32);
  const PPCRegister* registers[] = {&ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int i = 0; i < 5; i++) {
    parameters->varargs[i] = registers[i]->u64;
  }
  const uint32_t args = AddressOf(parameters->varargs);
  ctx.r3.u64 = game::StringsFormat(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, args);
}

// swprintf: varargs from r5; the first six are stored into the caller's
// parameter area at +32 so the rest follow them as one va_list.
uint32_t game::FormatWideText(Guest& g, uint32_t buffer, uint32_t format,
                              const uint64_t (&arguments)[6]) {
  struct CallerParameters {
    uint8_t unknown_0[32];
    guest::be<uint64_t> varargs[6];  // r5 to r10; the rest follow.
  };
  CallerParameters* parameters = At<CallerParameters>(g.ctx.r1.u32);
  for (int i = 0; i < 6; i++) {
    parameters->varargs[i] = arguments[i];
  }
  const uint32_t args = AddressOf(parameters->varargs);
  return Swprintf(g, buffer, format, args);
}
extern "C" GUEST_FUNC(sub_8210A5C0) {
  SBX_STRINGS_FALLBACK(sub_8210A5C0)
  ctx.r3.u64 = game::FormatWideText(g, ctx.r3.u32, ctx.r4.u32,
                                    {ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64});
}

// Strings::PageCount
extern "C" GUEST_FUNC(sub_8210A6F0) {
  SBX_STRINGS_FALLBACK(sub_8210A6F0)
  ctx.r3.u64 = game::PageCount(At<u16_be>(ctx.r4.u32));
}

// Strings::CopyPage
extern "C" GUEST_FUNC(sub_8210A718) {
  SBX_STRINGS_FALLBACK(sub_8210A718)
  const uint32_t out = ctx.r4.u32;
  game::CopyPage(At<u16_be>(out), At<u16_be>(ctx.r5.u32), ctx.r6.s32, ctx.r7.s32);
  ctx.r3.u64 = out;
}

// --- Text: the font and the table together ---

// Text::Init
extern "C" GUEST_FUNC(sub_8210AEF8) {
  SBX_STRINGS_FALLBACK(sub_8210AEF8)
  game::TextInit(g);
}

// Text::Load
extern "C" GUEST_FUNC(sub_8210AF20) {
  SBX_STRINGS_FALLBACK(sub_8210AF20)
  game::TextLoad(g);
}

// Text::Draw
extern "C" GUEST_FUNC(sub_8210A888) {
  SBX_STRINGS_FALLBACK(sub_8210A888)
  game::TextDraw(g, At<TextStyle>(ctx.r4.u32), ctx.r5.u32);
}

// --- The font ---

// Font::Init
extern "C" GUEST_FUNC(sub_82109B28) {
  SBX_STRINGS_FALLBACK(sub_82109B28)
  FontInit(g);
}

// Font::Font
extern "C" GUEST_FUNC(sub_82109348) {
  SBX_STRINGS_FALLBACK(sub_82109348)
  FontConstruct(g, At<Font>(ctx.r3.u32));
}

// Font::CreateShaders
extern "C" GUEST_FUNC(sub_821089D8) {
  SBX_STRINGS_FALLBACK(sub_821089D8)
  FontCreateShaders(g, At<Font>(ctx.r3.u32));
}

// Font::Load: r4 is a page mask.
extern "C" GUEST_FUNC(sub_821095B8) {
  SBX_STRINGS_FALLBACK(sub_821095B8)
  FontLoad(g, At<Font>(ctx.r3.u32), ctx.r4.u32);
}

// Static initializer for the font's pixel shader sources.
extern "C" GUEST_FUNC(sub_825BE990) {
  SBX_STRINGS_FALLBACK(sub_825BE990)
  game::SetFontShaderSources();
}

// Font::Draw
extern "C" GUEST_FUNC(sub_8210A530) {
  SBX_STRINGS_FALLBACK(sub_8210A530)
  FontDraw(g, At<Font>(ctx.r3.u32), At<TextStyle>(ctx.r4.u32), ctx.r5.u32);
}

// Font::SetParams
extern "C" GUEST_FUNC(sub_82108488) {
  SBX_STRINGS_FALLBACK(sub_82108488)
  ctx.fpscr.disableFlushMode();
  FontSetParams(At<Font>(ctx.r3.u32), At<TextStyle>(ctx.r4.u32));
}

// Font::TextWidth
extern "C" GUEST_FUNC(sub_82108C50) {
  SBX_STRINGS_FALLBACK(sub_82108C50)
  ctx.f1.f64 = game::FontTextWidth(g, At<Font>(ctx.r3.u32), At<TextStyle>(ctx.r4.u32),
                                   At<u16_be>(ctx.r5.u32));
}

// Font::LineWidth
extern "C" GUEST_FUNC(sub_82108578) {
  SBX_STRINGS_FALLBACK(sub_82108578)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = FontLineWidth(At<Font>(ctx.r3.u32), At<u16_be>(ctx.r4.u32));
}

// Font::LineX
extern "C" GUEST_FUNC(sub_82109100) {
  SBX_STRINGS_FALLBACK(sub_82109100)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = FontLineX(At<Font>(ctx.r3.u32), At<u16_be>(ctx.r4.u32));
}

// Font::LineGlyphs
extern "C" GUEST_FUNC(sub_82108930) {
  SBX_STRINGS_FALLBACK(sub_82108930)
  ctx.r3.u64 = FontLineGlyphs(At<u16_be>(ctx.r4.u32));
}

// Font::LineY
extern "C" GUEST_FUNC(sub_82108688) {
  SBX_STRINGS_FALLBACK(sub_82108688)
  ctx.fpscr.disableFlushMode();
  if (std::optional<float> y = FontLineY(At<Font>(ctx.r3.u32), uint16_t(ctx.r4.u32),
                                         uint16_t(ctx.r5.u32))) {
    ctx.f1.f64 = *y;
  }
}

// Font::CountGlyphs
extern "C" GUEST_FUNC(sub_82108330) {
  SBX_STRINGS_FALLBACK(sub_82108330)
  ctx.r3.u64 = FontCountGlyphs(At<Font>(ctx.r3.u32), At<u32_be>(ctx.r4.u32),
                               At<u16_be>(ctx.r5.u32));
}

// Font::OutCode
extern "C" GUEST_FUNC(sub_821083C0) {
  SBX_STRINGS_FALLBACK(sub_821083C0)
  ctx.fpscr.disableFlushMode();
  const guest::f32_be* vertex = At<guest::f32_be>(ctx.r4.u32);
  ctx.r3.u64 = FontOutCode(At<Font>(ctx.r3.u32), vertex[0], vertex[1]);
}

// Font::ClipGlyph
extern "C" GUEST_FUNC(sub_82108DB0) {
  SBX_STRINGS_FALLBACK(sub_82108DB0)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = FontClipGlyph(At<Font>(ctx.r3.u32), At<GlyphVertex>(ctx.r4.u32));
}

// Font::AddGlyph
extern "C" GUEST_FUNC(sub_82109680) {
  SBX_STRINGS_FALLBACK(sub_82109680)
  ctx.fpscr.disableFlushMode();
  FontAddGlyph(g, At<Font>(ctx.r3.u32), uint16_t(ctx.r6.u32), ctx.r7.u32, ctx.f1.f64, ctx.f2.f64);
}

// Font::DrawPass
extern "C" GUEST_FUNC(sub_8210A020) {
  SBX_STRINGS_FALLBACK(sub_8210A020)
  ctx.fpscr.disableFlushMode();
  FontDrawPass(g, At<Font>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// Font::SetUpRotation
extern "C" GUEST_FUNC(sub_82109910) {
  SBX_STRINGS_FALLBACK(sub_82109910)
  ctx.fpscr.disableFlushMode();
  FontSetUpRotation(g, At<Font>(ctx.r3.u32));
}

// Font::LayOutPositioned: returns 0.
extern "C" GUEST_FUNC(sub_82109EB0) {
  SBX_STRINGS_FALLBACK(sub_82109EB0)
  ctx.fpscr.disableFlushMode();
  FontLayOutPositioned(g, At<Font>(ctx.r3.u32), At<u16_be>(ctx.r4.u32));
  ctx.r3.u64 = 0;
}

// Font::BuildVertices
extern "C" GUEST_FUNC(sub_82109BD0) {
  SBX_STRINGS_FALLBACK(sub_82109BD0)
  ctx.fpscr.disableFlushMode();
  FontBuildVertices(g, At<Font>(ctx.r3.u32), At<u16_be>(ctx.r4.u32));
  ctx.r3.u64 = 0;
}

// XPR::Release
extern "C" GUEST_FUNC(sub_82108980) {
  SBX_STRINGS_FALLBACK(sub_82108980)
  game::ReleaseXpr(g, At<u32_be>(ctx.r3.u32));
}

// Font::RotateVertex
extern "C" GUEST_FUNC(sub_82109088) {
  SBX_STRINGS_FALLBACK(sub_82109088)
  RotateVertex(g, At<Font>(ctx.r3.u32), At<GlyphVertex>(ctx.r4.u32));
}

// Font::FromMultibyte: r4 out, r5 the text (r3, the font, unused).
extern "C" GUEST_FUNC(sub_82108B90) {
  SBX_STRINGS_FALLBACK(sub_82108B90)
  ctx.r3.u64 = game::FontFromMultibyte(g, ctx.r4.u32, ctx.r5.u32);
}

// --- Font::LoadSheet (wrapped: src/hooks/font.cpp) ---

namespace {

// Font::LoadSheet (Font::OnPageLoaded, sub_82109280, the archive's callback
// for a font page): the container's entry 0 is the glyph table (its header,
// then the glyphs), entry 1 the sheet's XPR, made into a new XPR whose
// texture 1 is the page's sheet; its size from the texture's level 0.
void FontLoadSheet(Guest& g, game::DataFile* container, FontPage* page) {
  constexpr uint32_t kDescription = 80;  // The texture's level description.
  constexpr uint32_t kDescriptionWidth = 24;
  constexpr uint32_t kDescriptionHeight = 28;
  constexpr uint32_t kSheetTexture = 1;
  guest::StackFrame frame(g.ctx, 144);
  const uint32_t table = AddressOf(container->Entry(0, false));
  page->header.address = table;
  page->glyphs.address = table + uint32_t(sizeof(game::GlyphTableHeader));
  game::XPR* xpr =
      At<game::XPR>(game::memory::OperatorNew(g, uint32_t(sizeof(game::XPR))));  // operator new
  if (xpr != nullptr) {
    game::XprConstruct(xpr);
  }
  page->xpr = AddressOf(xpr);
  const uint32_t sheet = AddressOf(container->Entry(1, false));
  texture_library::CreateXpr(g, At<game::XPR>(uint32_t(page->xpr)), sheet);  // XPR::Create (wrapped)
  page->texture = game::XprGetTexture(At<game::XPR>(page->xpr), kSheetTexture);
  const uint32_t description = frame.Local(kDescription);
  renderer::device::GetTextureLevelDesc(
      At<renderer::device::TextureHeader>(uint32_t(page->texture)), 0u,
      At<renderer::device::SurfaceDescription>(description));  // Texture::GetLevelDesc
  page->texture_width = *At<u32_be>(description + kDescriptionWidth);
  page->texture_height = *At<u32_be>(description + kDescriptionHeight);
  page->loaded = 1;
}

}  // namespace

void game::FontLoadSheet(Guest& g, DataFile* container, FontPage* page) {
  ::FontLoadSheet(g, container, page);
}
