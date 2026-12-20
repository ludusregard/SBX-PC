// The game's C runtime as native code: the math library,
// its floating-point environment and error reporting, the formatters and the
// float-to-text conversion, the number parsers and the scanf core, the string
// and memory functions, and the C++ library's locks. Each function gives the
// results the console's library gives, bit for bit: the math kernels run the
// library's own reductions and polynomials in its order of operations.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game::crt {

using guest::Guest;

// Per-thread data, errno and locks.

// The runtime's data for a thread (_tiddata).
struct ThreadData {
  guest::u32_be thread_id;
  guest::u32_be handle;
  guest::i32_be errno_value;
  guest::u32_be dos_errno;
  uint8_t unknown_16[4];
  guest::u32_be rand_seed;  // rand's state, 1 at creation
  uint8_t unknown_24[12];
  // Buffers the library allocates on first use, freed with the thread (probably the
  // error text, the temporary names, the time texts and the conversion buffer).
  guest::u32_be error_text;
  uint8_t unknown_40[4];
  guest::u32_be name_buffer;
  uint8_t unknown_48[4];
  guest::u32_be wide_name_buffer;
  uint8_t unknown_56[4];
  guest::u32_be time_text;
  uint8_t unknown_64[4];
  guest::u32_be time_fields;
  guest::u32_be conversion_buffer;
  uint8_t unknown_76[16];
  guest::u32_be exception_actions;  // the exception action table (_pxcptacttab)
  uint8_t unknown_96[100];
};
GUEST_OFFSET(ThreadData, errno_value, 8);
GUEST_OFFSET(ThreadData, rand_seed, 20);
GUEST_OFFSET(ThreadData, error_text, 36);
GUEST_OFFSET(ThreadData, name_buffer, 44);
GUEST_OFFSET(ThreadData, wide_name_buffer, 52);
GUEST_OFFSET(ThreadData, time_text, 60);
GUEST_OFFSET(ThreadData, time_fields, 68);
GUEST_OFFSET(ThreadData, conversion_buffer, 72);
GUEST_OFFSET(ThreadData, exception_actions, 92);
GUEST_SIZE(ThreadData, 196);
// _getptd_noexit (sub_8258FEB0): the thread's data, made on its first call; null when that
// fails. GetLastError's value survives the call.
ThreadData* GetThreadDataOrNull(Guest& g);
// _getptd (sub_8258FF70): as above; a failure ends the program (_amsg_exit).
ThreadData* GetThreadData(Guest& g);
void SetDataGetter(Guest& g);  // __set_flsgetvalue, sub_8258FDF0
// errno's and _doserrno's addresses (sub_8258DA80, sub_8258DAB8).
uint32_t ErrnoAddress(Guest& g);
uint32_t DosErrnoAddress(Guest& g);
int32_t ErrnoFromOsError(uint32_t error);          // sub_8258DA18
void SetErrnoFromOsError(Guest& g, uint32_t error);  // _dosmaperr, sub_8258DAF0
// The runtime's numbered locks (_lock, _unlock: sub_82598EA0, sub_82598D40).
void Lock(Guest& g, int32_t number);
void Unlock(Guest& g, int32_t number);
// _onexit (sub_8258C6E0): `function` added to the exit table (grown on the heap); the
// function, or 0 when the table couldn't grow. atexit (sub_8258C7E8) over it.
uint32_t RegisterExitFunction(Guest& g, uint32_t function);
int32_t AtExit(Guest& g, uint32_t function);  // atexit (sub_8258C7E8): 0, or -1

// wcslen and wcscmp (sub_8258F2F8, sub_8258D630) and rand (sub_8258F558: 0 to 32767).
int32_t Wcslen(const guest::u16_be* text);
int32_t Wcscmp(const guest::u16_be* a, const guest::u16_be* b);
int32_t Rand(Guest& g);
// _cfltcvt_init and _init_pointers (sub_8258C530, sub_8258FD88: 0).
void InitFloatConversion();
uint32_t InitPointers();
// An empty function many classes share as their destructor (sub_821611F0).
void EmptyFunction();

// The floating-point environment.

// The library's floating-point control word (_ctrlfp, sub_825964C0): sets the bits in `mask`
// from `control` (the exception enables written inverted, as the library keeps them) and
// returns the old word in the same form. Each math function sets round-to-nearest with
// (kMathControl, kMathControlMask) on entry and restores the returned word on the way out.
uint32_t SetFloatControl(Guest& g, uint32_t control, uint32_t mask);
constexpr uint32_t kMathControl = 0xF8;
constexpr uint32_t kMathControlMask = 0xC007FEFF;
// Raises the status bits `bits` (sub_82596524).
void RaiseFloatStatus(Guest& g, uint32_t bits);
// The status and control word (sub_825964F0, sub_82596554).
uint32_t FloatStatus(Guest& g);
// The control word in the library's portable form (_control87(0, 0), sub_82590FE8, with
// sub_82590E00 the conversion).
uint32_t FloatControlWord(Guest& g);
uint32_t PortableControlWord(uint32_t control);

// Number classes and parts.

// Infinities and NaNs (sub_82596350): 1 +inf, 2 -inf, 3 a quiet NaN, 4 a signaling NaN, 0 the rest.
int SpecialType(double x);
// _fpclass (sub_82590CE0): one of the _FPCLASS_ bits.
uint32_t FloatClass(double x);
// x with `delta` added to its exponent field (sub_82596318), the sign and fraction kept.
double AddExponent(double x, int32_t delta);
// x with its exponent field set for 2^exponent times its fraction in [0.5, 1) (_set_exp, sub_825962D8).
double SetExponent(double x, int32_t exponent);
// x's exponent as _set_exp counts it (_get_exp, sub_82596300).
int32_t GetExponent(double x);
// The fraction in [0.5, 1) with the sign, and the exponent (_decomp, sub_825963D8).
double Decompose(double x, int32_t* exponent);
// 0 if x isn't a whole number, 1 if it's odd, 2 if it's even (sub_8258E580).
int IntegerType(double x);
// x with y's sign (_copysign, sub_82590C40).
double CopySign(double x, double y);
// x rounded to a whole number in the current rounding mode (sub_82596650).
double RoundToWhole(double x);
// The unsigned 64-bit value as a double, the bits below the 53 kept dropped (sub_82590900).
double UnsignedToDouble(uint64_t value);

// Error reporting: the exception flags (kInexact...) of a result, how the
// library reports them, and the function's number in the matherr table.
constexpr uint32_t kInexact = 0x10, kUnderflow = 0x02, kOverflow = 0x01, kDivideByZero = 0x04,
                   kInvalid = 0x08;
double ReportMathError(Guest& g, uint32_t flags, int function, double x, double result,
                       uint32_t saved_control);  // _except1, sub_82596110
double ReportMathError2(Guest& g, uint32_t flags, int function, double x, double y,
                        double result, uint32_t saved_control);  // sub_825961E8
double ReportQuietNaN(Guest& g, int function, double x, uint32_t saved_control);  // sub_82596008
double ReportQuietNaN2(Guest& g, int function, double x, double y,
                       uint32_t saved_control);  // sub_82596090

// The math functions. Each takes and returns doubles as the game passes them.
double Sin(Guest& g, double x);              // sub_8258E140
double Cos(Guest& g, double x);              // sub_8258E218
double Tan(Guest& g, double x);              // sub_8258E2F0
double ArcTan(Guest& g, double x);           // sub_8258DF28
double ArcTan2(Guest& g, double y, double x);  // sub_8258E010
double ArcSin(Guest& g, double x);           // sub_8258DA08
double ArcCos(Guest& g, double x);           // sub_8258DA10
double Floor(Guest& g, double x);            // sub_8258E540
double Ceil(Guest& g, double x);             // sub_8258FAB0
double Log(Guest& g, double x);              // sub_8258F7C8
double Log10(Guest& g, double x);            // sub_8258F7C0
double Pow(Guest& g, double x, double y);    // sub_8258E778
double SquareRoot(Guest& g, double x);       // sub_825962D0

// Streams

// A stdio stream (FILE). sprintf and the like build one over their buffer (kStreamString).
struct Stream {
  guest::u32_be ptr;     // the next byte to write
  guest::i32_be count;   // room left before the buffer must be flushed
  guest::u32_be base;    // the buffer
  guest::u32_be flags;   // kStream*
  guest::i32_be file;    // the file handle
  guest::i32_be char_buffer;
  guest::i32_be buffer_size;
  guest::u32_be temp_name;
};
GUEST_SIZE(Stream, 32);
constexpr uint32_t kStreamRead = 0x1, kStreamWrite = 0x2, kStreamNoBuffer = 0x4,
                   kStreamOwnBuffer = 0x8, kStreamEnd = 0x10, kStreamError = 0x20,
                   kStreamString = 0x40, kStreamReadWrite = 0x80, kStreamUserBuffer = 0x100;

// The C locale's information (__initiallocinfo): the fields the runtime reads here; the
// structure goes on past them.
struct LocaleInfo {
  uint8_t unknown_0[172];
  guest::u32_be most_bytes_per_char;  // mb_cur_max
  uint8_t unknown_176[12];
  guest::u32_be conversions;          // its lconv: the decimal point's string first
  uint8_t unknown_192[8];
  guest::u32_be character_types;      // the ctype table: a 16-bit word per character
};
GUEST_OFFSET(LocaleInfo, most_bytes_per_char, 172);
GUEST_OFFSET(LocaleInfo, conversions, 188);
GUEST_OFFSET(LocaleInfo, character_types, 200);
GUEST_SIZE(LocaleInfo, 204);

// A file handle's entry in the handle table (ioinfo, 44 bytes).
struct HandleInfo {
  guest::u32_be os_handle;
  uint8_t flags;  // 0x20: appending; 0x80 and 0x02 together: a device
  uint8_t pipe_char;  // a byte read ahead ('\n' when none)
  uint8_t unknown_6[2];
  guest::u32_be lock_made;  // the handle's critical section below is made
  uint8_t unknown_12[28];   // the handle's critical section
  uint8_t text_mode;  // nonzero: a text or wide mode the formatters won't use
  uint8_t peek_chars[2];  // more bytes read ahead ('\n' when none)
  uint8_t unknown_43;
};
GUEST_OFFSET(HandleInfo, flags, 4);
GUEST_OFFSET(HandleInfo, pipe_char, 5);
GUEST_OFFSET(HandleInfo, lock_made, 8);
GUEST_OFFSET(HandleInfo, peek_chars, 41);
GUEST_OFFSET(HandleInfo, text_mode, 40);
GUEST_SIZE(HandleInfo, 44);
// A file handle's entry (the bad-handle entry for -1 and -2).
const HandleInfo& HandleInfoOf(int32_t handle);
// isleadbyte in the C locale (sub_8259C308).
bool IsLeadByte(uint8_t c);
// mbtowc in the C locale (sub_8259D938): a byte to a wide character; 1, or 0 for the
// terminator or no source.
int32_t ByteToWide(uint32_t destination, uint32_t source, uint32_t count);
// The C locale's longest multibyte character (its locale information's mb_cur_max).
uint32_t MostBytesPerChar();

// The standard streams (__iob, sub_82592F38): stdin, stdout, stderr.
constexpr uint32_t kStandardStreamTable = 0x8265B4B0;
// _fileno (sub_825968F8).
int32_t StreamFile(Guest& g, Stream* stream);
// _invalid_parameter with no details (sub_82595740): the handler if one is set, else a trap.
void InvalidParameter(Guest& g);
// %n is allowed (_get_printf_count_output, sub_82592100).
bool PrintCountAllowed();
// _flsbuf (sub_825948A0): writes the buffer out and `ch` after it; ch, or -1 on an error.
int FlushBuffer(Guest& g, int ch, Stream* stream);
// write_char (sub_82594A78): `*written` counts the characters, -1 after an error.
void WriteChar(Guest& g, int ch, Stream* stream, int32_t* written);
// write_multi_char (sub_82594B10).
void WriteChars(Guest& g, uint32_t text, int32_t length, Stream* stream, int32_t* written);
// _output_l (sub_82594BA8): the printf core. `arguments` is the va_list (a guest address of
// 8-byte slots). Returns the characters written, -1 on an error.
int32_t FormatOutput(Guest& g, Stream* stream, uint32_t format, uint32_t arguments);
// vsprintf and _vsprintf_l (sub_8258C930, sub_8258C870): into `buffer` with no limit.
int32_t FormatToBuffer(Guest& g, uint32_t buffer, uint32_t format, uint32_t arguments);
// _vsnprintf_l (sub_82590980): at most `size` characters; -1 when they didn't all fit.
int32_t FormatToBufferCounted(Guest& g, uint32_t buffer, uint32_t size, uint32_t format,
                              uint32_t arguments);
// sprintf (sub_8258ED70): the arguments' words stored to the caller's home
// slots (its stack + 32), where the original's va_list reads them. The
// buffer, the format and the arguments as guest pointers or words.
int32_t FormatToBufferFromWords(Guest& g, uint32_t buffer, uint32_t format, const uint64_t* words,
                                int count);
template <typename Buffer, typename Format, typename... Args>
int32_t Sprintf(Guest& g, Buffer buffer, Format format, Args... args) {
  static_assert(sizeof...(Args) <= 6);
  const uint64_t words[] = {Guest::Word(args)..., 0};
  return FormatToBufferFromWords(g, uint32_t(Guest::Word(buffer)), uint32_t(Guest::Word(format)),
                                 words, int(sizeof...(Args)));
}

// The wide write_char (sub_82596DD8).
void WriteWideChar(Guest& g, uint16_t ch, Stream* stream, int32_t* written);
// _woutput_l (sub_82596E40): the wide printf core.
int32_t FormatWideOutput(Guest& g, Stream* stream, uint32_t format, uint32_t arguments);
// vswprintf and _vswprintf_l (sub_8258F420, sub_8258F320).
int32_t FormatWideToBuffer(Guest& g, uint32_t buffer, uint32_t format, uint32_t arguments);
// _vsnwprintf_l (sub_8259D7F0): `count` wide characters at most.
int32_t FormatWideToBufferCounted(Guest& g, uint32_t buffer, uint32_t count, uint32_t format,
                                  uint32_t arguments);

// Memory and strings (guest addresses).
uint32_t FillMemory(uint32_t destination, uint8_t value, uint32_t size);           // memset
uint32_t CopyForward(uint32_t destination, uint32_t source, uint32_t size);        // sub_8258CFB0
uint32_t MoveMemory(Guest& g, uint32_t destination, uint32_t source, uint32_t size);  // memmove
int32_t CopyMemoryChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source,
                          uint32_t size);  // memcpy_s
int32_t MoveMemoryChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source,
                          uint32_t size);  // memmove_s
uint32_t CopyWideString(uint32_t destination, uint32_t source);                   // wcscpy
uint32_t CopyStringCounted(uint32_t destination, uint32_t source, uint32_t count);  // strncpy
int32_t CopyStringChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source);  // strcpy_s
int32_t CopyWideStringChecked(Guest& g, uint32_t destination, uint32_t room,
                              uint32_t source);  // wcscpy_s
uint32_t FindLastChar(uint32_t text, int32_t c);       // strrchr
uint32_t FindString(uint32_t text, uint32_t pattern);  // strstr
int32_t CompareNoCase(uint32_t a, uint32_t b);         // _stricmp
int32_t CompareCounted(uint32_t a, uint32_t b, uint32_t count);  // strncmp
uint32_t BinarySearch(Guest& g, uint32_t key, uint32_t base, uint32_t count, uint32_t width,
                      uint32_t compare);  // bsearch
// _input_l, the scanf core (ScanFormat).
constexpr uint32_t kScanCore = 0x82597A28;
// _snscanf's body (sub_8258F9A0): `scanner` (the scanf core) over a string stream.
int32_t ScanString(Guest& g, uint32_t scanner, uint32_t text, uint32_t count, uint32_t format,
                   uint32_t locale, uint32_t arguments);
// _snscanf (sub_8258FA50): the first five arguments go to the caller's home
// slots (its frame's +40, as the original stores them), the rest follow on
// its frame.
int32_t ScanText(Guest& g, uint32_t text, uint32_t count, uint32_t format,
                 const uint64_t (&arguments)[5]);


// Extended precision (c_runtime_long_double.cpp)

// The library's 12-byte float (_LDBL12): words[0] the sign and 15-bit exponent (bias 0x3FFE
// for a fraction in [0.5, 1)), words[1..5] the fraction from its most significant word, the
// leading bit explicit; the last word holds the rounding bits.
struct LongDouble12 {
  uint16_t words[6] = {};
  // The 32 bits starting at words[first].
  uint32_t Pair(int first) const;
  void SetPair(int first, uint32_t value);
  static LongDouble12 Load(uint32_t address);  // from guest memory (big-endian)
  void Store(uint32_t address) const;
  void ShiftLeft();   // the 96 bits one place up
  void ShiftRight();  // and down
  void Add(const LongDouble12& y);  // the 96 bits added, exponent words included
};
// __ld12mul: x times y.
void Multiply(LongDouble12& x, const LongDouble12& y);
// __multtenpow12: x times 10^power; `scratch` 12 bytes of guest memory for the copy of a
// table entry the library adjusts.
void MultiplyByPowerOfTen(Guest& g, LongDouble12& x, int32_t power, uint32_t scratch);

// The 80-bit float (_LDOUBLE) a double widens to: the sign and exponent, then the 64-bit
// fraction with its leading bit.
struct LongDouble {
  uint16_t sign_exponent = 0;
  uint32_t high = 0;
  uint32_t low = 0;
};
// ___dtold (sub_8259BDE8): the double (its bits) widened exactly.
LongDouble DoubleToLongDouble(uint64_t bits);

// Float to text (c_runtime_format.cpp)

// The decimal digits of a value ($I10_OUTPUT's FOS): the decimal exponent, ' ' or '-', the
// digit count and the digits ("1#INF" and the like for the specials).
struct DecimalDigits {
  guest::i16_be exponent;
  char sign;
  int8_t length;
  char digits[22];
};
GUEST_SIZE(DecimalDigits, 26);
// $I10_OUTPUT (sub_8259E5B8): up to `count` (at most 21) significant digits of `value`,
// rounded; with `fixed` set, `count` digits after the decimal point. 0 for an infinity or
// NaN, else 1. `digits` is a guest DecimalDigits.
int32_t LongDoubleDigits(Guest& g, LongDouble value, int32_t count, bool fixed, uint32_t digits);

// A double's digits as the converters use them (_strflt): the sign ('-' or ' '), the decimal
// point's place, $I10_OUTPUT's result, and the digits (a guest string).
struct FloatDigits {
  int32_t sign = 0;
  int32_t decimal_point = 0;
  int32_t valid = 0;
  uint32_t mantissa = 0;
};
// _fltout2 (sub_8259BEC8): 17 significant digits of the double into `text` (`size` bytes).
FloatDigits DoubleDigits(Guest& g, uint64_t bits, uint32_t text, uint32_t size);
// _fptostr (sub_8259BC58): `digits` digits of `value` into `buffer`, rounded, with
// value.decimal_point moved up when rounding carries out. 0, or an errno code.
int32_t RoundDigits(Guest& g, uint32_t buffer, uint32_t size, int32_t digits, FloatDigits& value);

// The converters behind %e, %f, %g and %a (sub_82593C20, sub_82594358, sub_82594448,
// sub_82593D38): `precision` digits of the double (its bits) into `buffer` (`size` bytes, or
// 0xFFFFFFFF for no limit), 'E'/'X'/'P' with `capitals`. 0, or an errno code.
int32_t FormatExponential(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size,
                          int32_t precision, bool capitals);
int32_t FormatFixed(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size, int32_t precision);
int32_t FormatGeneral(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size,
                      int32_t precision, bool capitals);
int32_t FormatHexadecimal(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size,
                          int32_t precision, bool capitals);
// _cfltcvt_l (sub_82594598): the converter for the format letter.
int32_t ConvertFloat(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size, int32_t format,
                     int32_t precision, bool capitals);
// _forcdecpt_l (sub_825937B0): a decimal point put after the number's digits ("%#.0f").
void ForceDecimalPoint(uint32_t text);
// _cropzeros_l (sub_82593850): the trailing zeros (and a bare decimal point) dropped ("%g").
void CropZeros(uint32_t text);
// The C locale's decimal point.
char DecimalPoint();
// _positive (sub_82593908): the double isn't below zero (a NaN counts as not below).
bool IsNotNegative(Guest& g, uint64_t bits);

// Character classes of the C locale (isdigit and the like): the ctype table's word for `c`.
uint16_t CharacterClass(uint32_t c);
constexpr uint16_t kDigitClass = 0x4, kSpaceClass = 0x8, kHexDigitClass = 0x80;


// Text to numbers (c_runtime_parse.cpp)

// __mtold12 (sub_8259D980): `count` decimal digits (0-9 each, the first nonzero) as a 12-byte
// float at `result` (guest memory: the library copies it with memcpy as it goes).
void DigitsToLongDouble12(Guest& g, const int8_t* digits, uint32_t count, uint32_t result);
// __strgtold12_l's result: the value, where the number ended, and flags (1 underflow,
// 2 overflow, 4 no digits).
struct ParsedLongDouble {
  LongDouble12 value;
  uint32_t end = 0;
  int32_t flags = 0;
};
// __strgtold12_l (sub_82599128): a decimal number at `text` (leading spaces skipped). The
// scale and decimal shift move the exponent when the text has no exponent or no point;
// `implicit_exponent` takes a sign after the digits as an exponent. False (errno set) for a
// null locale.
bool TextToLongDouble12(Guest& g, uint32_t text, bool keep_rounding_word, int32_t scale,
                        int32_t decimal_shift, bool implicit_exponent, uint32_t locale,
                        ParsedLongDouble& parsed);
// _ld12cvt's result: the status (kConverted*), the format's high and low words, its width.
constexpr int32_t kConvertedOverflow = 1, kConvertedUnderflow = 2;
struct BinaryResult {
  int32_t status = 0;
  uint32_t high = 0;
  uint32_t low = 0;
  int32_t width = 0;
};
// _ld12tod and _ld12tof (sub_8259C428, sub_8259CB40): the 12-byte float rounded to the binary
// format described at `format_address`.
BinaryResult LongDouble12ToBinary(const LongDouble12& x, uint32_t format_address);
// _atodbl_l and _atoflt_l (sub_8259BB08, sub_8259BBB0): 0, 3 on overflow, 4 on underflow.
int32_t TextToDouble(Guest& g, uint32_t text, uint64_t& bits);
int32_t TextToFloat(Guest& g, uint32_t text, uint32_t& bits);
// _fassign_l (sub_82593928): the text's value stored at `destination` as a double or a float;
// the conversion's status (as TextToDouble).
int32_t AssignFloat(Guest& g, bool is_double, uint32_t destination, uint32_t text);


// The scanf core (c_runtime_parse.cpp)

// _filbuf (sub_82599F00): the stream's buffer refilled; its first byte, or -1.
int32_t FillBuffer(Guest& g, Stream* stream);
// _ungetc_nolock (sub_82592508): `ch` pushed back (a string stream only takes back what it
// held); ch, or -1.
int32_t UngetChar(Guest& g, int32_t ch, Stream* stream);
// _recalloc (sub_82594738): the block resized to count * size bytes; 0 (errno ENOMEM) when
// that overflows.
uint32_t Recalloc(Guest& g, uint32_t block, uint32_t count, uint32_t size);
// The scanf core's float text growth (sub_82597988): when `used` reaches `size`, the text
// moves to the heap (`on_heap` set) or grows there, twice the size. False when out of memory.
bool GrowScanText(Guest& g, uint32_t used, uint32_t& size, uint32_t& text, uint32_t stack_text,
                  int32_t& on_heap);
// _input_l (sub_82597A28): the scanf core. `arguments` is the va_list (8-byte slots, the
// pointers in their low words). The fields assigned, or -1 at the input's end before any.
int32_t ScanFormat(Guest& g, Stream* stream, uint32_t format, uint32_t arguments);


// Start-up and locks (c_runtime_start.cpp)

// std::_Lockit::_Lockit (sub_8258C440): the C++ library's lock `kind` (0-3) entered, the
// kind kept in the 4-byte `lock` record; returns `lock`.
uint32_t LockLibrary(Guest& g, uint32_t lock, uint32_t kind);
// std::_Lockit::~_Lockit (sub_8258C488): the record's lock left.
void UnlockLibrary(Guest& g, uint32_t lock);
// InitializeCriticalSection (sub_8258C4A0): the kernel's RtlInitializeCriticalSection.
void InitializeCriticalSection(Guest& g, uint32_t section);

}  // namespace game::crt
