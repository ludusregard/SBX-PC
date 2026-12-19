// renderer::device's present path (device_present.h): the shader register
// split with the state reset after it, the present interval's wait and its
// interrupt callback, and Swap with the display mode, gamma ramp, video
// scaler, EDRAM retraining and present statistics under it, written as the
// library writes them.

#include "renderer/device_present.h"

#include "base/float_convert.h"
#include "renderer/device_calls.h"
#include "renderer/device_link.h"
#include "renderer/device_object.h"
#include "renderer/device_resolves.h"
#include "renderer/scaler_filters.h"

#include "game/c_runtime.h"
#include "game/threads.h"
#include "guest/kernel/clock.h"
#include "guest/kernel/video.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <climits>
#include <cstring>

namespace renderer::device {
namespace present {
namespace {

using guest::AddressOf;
using guest::At;
using guest::StackFrame;
using link::CommandWriter;
using guest::u32_be;

DeviceObject& Device(uint32_t device) { return *At<DeviceObject>(device); }

// --- The shader register split ---

// The split when none is given: 64 registers each.
constexpr uint32_t kDefaultGprAllocation = 0x40400;

// The registers the state reset's draws set (marked to be sent again).
constexpr uint32_t kOutputModeRegister = 0x2208;
constexpr uint32_t kHiZControlRegister = 0x2203;
constexpr uint32_t kPixelCenterRegister = 0x2302;
// Fetch constant 0 (the draws' vertices) in the shader state mask.
constexpr uint64_t kFetchConstant0 = 1ull << 63;

// The draws' room: seven words of vertices, cleared.
constexpr uint32_t kResetDrawWords = 7;
constexpr uint32_t kResetDrawAlignment = 4;
constexpr uint32_t kResetDraws = 2;
// The scissor the draws need: 16 x 16 from the corner.
constexpr int32_t kResetScissorSize = 16;

// A 15-bit coordinate of the screen scissor's words, with its sign.
int32_t ScissorCoordinate(uint32_t word, uint32_t shift) {
  return int32_t((word >> shift) << 17) >> 17;
}

// The scissor's registers set again (the library's scissor commands,
// sub_8229E560: only their dirty bits are kept, as for SetScissorRect).
void MarkScissor(DeviceObject& d) { d.shader_state_dirty |= 0x3800; }

// --- The present interval ---

// D3DPRESENT_INTERVAL_IMMEDIATE: no wait.
constexpr uint32_t kIntervalImmediate = 0x80000000;
// The interval's three waits (one, two or three blanks: D3DPRESENT_INTERVAL
// ONE, TWO, THREE as 1, 2, 4; 0 is the default, one).
constexpr uint32_t kIntervalThree = 4;
// The front buffer's base address bits in its fetch constant's second word.
constexpr uint32_t kFetchAddressMask = 0xFFFFF000;
// The interrupt's callback (PresentIntervalReached).
constexpr uint32_t kIntervalCallback = 0x8229DCC8;

// GPU command words: register 0x579 set to 1; a wait until the interrupt
// block's wait word equals a value (memory, equal; polled every 256).
constexpr uint32_t kIntervalRegister = 0x00000579;
constexpr uint32_t kWaitRegisterMemory = 0xC0043C00;
constexpr uint32_t kWaitMemoryEqual = 19;
constexpr uint32_t kWaitAllBits = 0xFFFFFFFF;
constexpr uint32_t kWaitPollInterval = 256;
constexpr uint32_t kGpuAddressWord = 2;  // the address's low bits: a word

// The wait until the interrupt block's wait word is `value`.
void PutIntervalWait(CommandWriter& commands, const DeviceObject& d, uint32_t value) {
  commands.Put(kWaitRegisterMemory);
  commands.Put(kWaitMemoryEqual);
  const uint32_t wait_word = guest::AddressOf(&At<InterruptBlock>(d.interrupt_block)->wait_word);
  commands.Put(link::GpuAddress(wait_word) | kGpuAddressWord);
  commands.Put(value);
  commands.Put(kWaitAllBits);
  commands.Put(kWaitPollInterval);
}

// The vertical blanks the interval waits for. Intervals other than these
// (TWO_HUNDRED etc. aren't the game's) give the word the library's frame
// holds at +80 (it never writes it).
uint32_t IntervalBlanks(uint32_t interval, const StackFrame& frame) {
  if (interval <= 1) {
    return 1;
  }
  if (interval == 2) {
    return 2;
  }
  if (interval == kIntervalThree) {
    return 3;
  }
  return *At<u32_be>(frame.Local(80));
}

// The display the scanline registers describe: the console's 720 lines at
// 60 Hz, counted on the time base.
constexpr uint64_t kTicksPerRefresh =
    guest::kernel::clock::kTimeBaseFrequency / uint64_t(guest::kernel::kVideoRefreshRate);
constexpr uint32_t kDisplayLines = guest::kernel::kVideoHeight;
// The line count's bits in its register.
constexpr uint32_t kLineCountMask = 0xFFF;
constexpr uint32_t kFullPercent = 100;

}  // namespace

// --- The shader register split ---

void ResetGpuState(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  calls::SendRegisters(d);
  // The two IM_LOAD_IMMEDIATE commands with the shaders (0x82013278) and the
  // program registers aren't written.
  calls::MarkClearState(d);
  // What the draws change: their shaders, fetch constant 0, the output mode
  // and the registers they set.
  calls::MarkDirty(d, 0x2200);
  calls::MarkDirty(d, kHiZControlRegister);
  calls::MarkDirty(d, 0x2104);
  calls::MarkDirty(d, kOutputModeRegister);
  calls::MarkDirty(d, 0x2280);
  d.other_state_dirty |= other_state::kVertexShader | other_state::kPixelShader;
  calls::MarkDirty(d, kPixelCenterRegister);
  d.shader_state_dirty |= kFetchConstant0;

  // The draws' 16 x 16 corner must be inside the screen scissor: else the
  // library sets the scissor for them and puts it back after, which leaves
  // only its registers marked.
  const uint32_t top_left = d.window_scissor[0], bottom_right = d.window_scissor[1];
  const bool scissor_changed = ScissorCoordinate(top_left, 0) > 0 ||
                               ScissorCoordinate(top_left, 16) > 0 ||
                               ScissorCoordinate(bottom_right, 0) < kResetScissorSize ||
                               ScissorCoordinate(bottom_right, 16) < kResetScissorSize;
  if (scissor_changed) {
    MarkScissor(d);
  }
  // The draws' vertices: their rooms taken and cleared.
  for (uint32_t i = 0; i < kResetDraws; i++) {
    const uint32_t room = link::Room(g, device, kResetDrawWords, kResetDrawAlignment);
    if (room == 0) {
      return;  // out of room
    }
    game::crt::FillMemory(room, 0, kResetDrawWords * 4);
  }
}

void SetShaderGprAllocation(Guest& g, uint32_t device, uint32_t, uint32_t vertex_registers,
                            uint32_t pixel_registers) {
  DeviceObject& d = Device(device);
  uint32_t allocation = (vertex_registers & 0x7F) << 12 | (pixel_registers & 0x7F) << 4;
  if (allocation == 0) {
    allocation = kDefaultGprAllocation;
  }
  d.gpr_allocation = allocation;
  // Its register commands (0x5C8, then 0xD00 nine times) aren't written.
  ResetGpuState(g, device);
}

// --- The present interval ---

void WaitForPresentInterval(Guest& g, uint32_t device) {
  // The library's frame: an interval it doesn't know takes its +80 word.
  StackFrame frame(g.ctx, 128);
  DeviceObject& d = Device(device);
  if (d.present_interval != kIntervalImmediate &&
      (d.front_buffer_fetch[1] & kFetchAddressMask) != 0) {
    uint32_t write = d.command_write;
    if (write > d.command_limit) {
      write = g.Call(sub_8229C8D8, device);  // ends the segment (wrapped)
    }
    CommandWriter commands(write);
    commands.Put(kIntervalRegister);
    commands.Put(1);
    PutIntervalWait(commands, d, 1);
    // The interval in blanks and the immediate threshold (render state 384).
    const uint32_t blanks = IntervalBlanks(d.present_interval, frame);
    const uint32_t threshold = (d.blend_enables >> 23) & 0x7F;
    commands = CommandWriter(
        link::WriteInterrupt(d, commands.at(), 0, kIntervalCallback, blanks << 16 | threshold));
    PutIntervalWait(commands, d, 0);
    d.command_write = commands.at();
  }
  d.flags_10929 |= device_flags_10929::kIntervalWaited;
}

DisplayPosition CurrentDisplayPosition() {
  DisplayPosition position;
  position.lines = kDisplayLines;
  const uint64_t into_refresh = game::kernel::TimeBase() % kTicksPerRefresh;
  position.line = uint32_t(into_refresh * kDisplayLines / kTicksPerRefresh);
  return position;
}

void PresentIntervalReached(Guest&, uint32_t argument) {
  DeviceObject& d = Device(link::LibraryDevice());
  const uint32_t blanks = argument >> 16;
  const uint32_t threshold = argument & 0xFFFF;
  const uint32_t vblanks = d.vblank_count;
  const uint32_t presented_at = d.presented_vblank;
  d.interval_callbacks = d.interval_callbacks + 1;
  // The blanks still to wait.
  int32_t remaining = int32_t(blanks - vblanks + presented_at);
  if (remaining <= 0) {
    // The display's line as a percent of its lines (the library reads the
    // GPU's scanline registers): past the threshold, wait one more blank.
    const DisplayPosition position = CurrentDisplayPosition();
    uint32_t percent = position.line * kFullPercent / (position.lines & kLineCountMask) + 1;
    if (percent >= kFullPercent) {
      percent = kFullPercent;
    }
    if (percent > threshold) {
      remaining = 1;
    } else {
      At<InterruptBlock>(d.interrupt_block)->wait_word = 0;  // the GPU's wait ends
      d.presented_vblank = d.vblank_count;
    }
  }
  d.vblanks_to_wait = uint32_t(remaining);
}

namespace {

// --- Swap ---

// The device's flags_10930 bits the present path uses.
// The display's own gamma ramp was sent for a display change (the kept ramp
// goes back when it ends).
constexpr uint8_t kGammaSent = 0x01;
constexpr uint8_t kClocksUngated = 0x04;  // the clocks' gating off: the performance counters count
constexpr uint8_t kScalerPending = 0x40;  // a video mode's scaler waits for the next Swap
// flags_10929's display mode request (SetDisplayMode at the next Swap, then
// the display's forced output let go).
constexpr uint8_t kDisplayModePending = 0x20;
// flags_10929's mark of a GPU hang's dump to finish.
constexpr uint8_t kHangDump = 0x02;

// The front buffer header Swap keeps (the texture's resource words and its
// fetch constant).
constexpr uint32_t kFrontBufferHeaderBytes = 52;
// The front buffer texture's fetch constant words Swap reads.
// (Its words 1 to 3.)
struct FrontBufferFetch {
  u32_be format_address;  // the format (bits 0-5) and base address (bits 12-31)
  u32_be size;            // width - 1 (bits 0-12), height - 1 (bits 13-25)
  u32_be word3;           // bit 31: the size counts two more
};
constexpr uint32_t kFrontBufferFetchOffset = 32;  // in the texture
constexpr uint32_t kTextureFetchConstant = 28;    // in the texture: its fetch constant

// The front buffer format whose gamma ramp is the piece form (the 10-bit
// float one), and the formats SendGamma is told.
constexpr uint32_t kFloatFrontBufferFetchFormat = 7;
constexpr uint32_t kFormatX8R8G8B8 = 0x28280106;
constexpr uint32_t kFormatFloat10 = 0x28280136;

// The swap packet's room in the command buffer, in words.
constexpr uint32_t kSwapPacketWords = 64;
// The kernel's system command buffer (VdGetSystemCommandBuffer): 148 bytes.
constexpr uint32_t kSystemCommandBufferBytes = 148;

// Time stamps: eight words from the progress block's +64; a stamp's ring
// holds at most six.
constexpr uint32_t kStampWords = 16;  // the progress block word the ring starts at
constexpr uint32_t kStampMask = 7;
constexpr uint32_t kStampsHeld = 6;
constexpr uint32_t kStampMarker = 0xDEADBEEF;

// The kernel variable slot of the EDRAM calibration lock.
constexpr uint32_t kCalibrationLockSlot = 0x82000734;
// EDRAM retraining's command room, in words, and its work buffer (on the
// frame) in bytes.
constexpr uint32_t kRetrainWords = 4096;
constexpr uint32_t kRetrainBufferBytes = 2048;

// GPU command words.
constexpr uint32_t Register(uint32_t index) { return index; }  // one register's write
constexpr uint32_t kRegisterReadModifyWrite = 0xC0022100;  // register, AND mask, OR value
constexpr uint32_t kStampWrite = 0xC0025800;               // event write: 3 words
constexpr uint32_t kStampWriteEvent = 0x80000003;
constexpr uint32_t kWaitRegister = 3;  // a wait's kind: a register, polled
constexpr uint32_t kBinMaskLow = 0xC0006000;
constexpr uint32_t kBinMaskHigh = 0xC0006100;
constexpr uint32_t kBinSelectLow = 0xC0006200;
constexpr uint32_t kBinSelectHigh = 0xC0006300;
constexpr uint32_t kAllBins = 0xFFFFFFFF;
// The registers.
constexpr uint32_t kWaitUntil = 0x5C8;
constexpr uint32_t kWaitIdle = 0x20000;  // WAIT_UNTIL: the 3D engine idle
constexpr uint32_t kBackendControl = 0xF01;
constexpr uint32_t kClipPlane0 = 0x2388;
constexpr uint32_t kClipPlanes = 6;
constexpr uint32_t kDisplayUpdateLock = 0x1838;
constexpr uint32_t kDisplayControl = 0x1841;
constexpr uint32_t kDisplaySurfaceAddress = 0x1844;
constexpr uint32_t kDisplayFlipControl = 0x1852;
constexpr uint32_t kGammaMode = 0x1921;     // and 0x1922, the entry index
constexpr uint32_t kGammaIndex = 0x1922;
constexpr uint32_t kGammaPiece = 0x1924;
constexpr uint32_t kGammaColor = 0x1925;
constexpr uint32_t kGammaWriteMask = 0x1927;
constexpr uint32_t kGammaControl = 0x1930;
constexpr uint32_t kScalerEnable = 0x1964;
constexpr uint32_t kScalerUpdate = 0x1973;
constexpr uint32_t kScalerUpdateLock = 0x10000;
constexpr uint32_t kOutputControl = 0x1E4E;
constexpr uint32_t kClockGating0 = 0x81;
constexpr uint32_t kClockGating1 = 0x82;
// The display's surface address register through the GPU's register window
// (written by the processor when the GPU is gone).
constexpr uint32_t kDisplaySurfaceAddressWindow = 0x7FC86110;
// The performance counters' clock gating words (the library's data).
constexpr uint32_t kCounterGating0 = 0x82955D50;
constexpr uint32_t kCounterGating1 = 0x82955D54;
constexpr uint32_t kCounterGatingBits = 0x80010000;

// Debug and graphics monitors (the kernel's monitor data: none in SBX).
constexpr uint32_t kGraphicsMonitorSlot = 0x820007A4;
constexpr uint32_t kMonitorPresent = 46;    // the present's notification
constexpr uint32_t kMonitorCaptureDone = 27;
// A debug monitor's table (its +32): +12 starts the performance capture,
// +16 answers the present's request.
constexpr uint32_t kDebugMonitorTable = 32;
constexpr uint32_t kPerformanceCaptureFile = 0x82013F34;  // "e:\xbperfview.cap"

// The capture's state (the library's data) and its steps.
constexpr uint32_t kCaptureState = 0x82956270;
constexpr uint32_t kCaptureFile = 0x82956170;   // the file a monitor named (state 11)
constexpr uint32_t kUnnamedCapture = 0x82013E44;  // "unnamed.pix2"
constexpr uint32_t kCrashDumpCapture = 0x82013F24;  // "crashdump.pix2"
constexpr uint32_t kCaptureTag = 0x82013F1C;  // the GPU hang's tag for the monitor
constexpr uint32_t kCrashDumpText = 0x82013E58;  // the GPU hang's message
constexpr uint32_t kCaptureRecorderVtable = 0x82016B24;  // reach: slots 4, 9, 10
constexpr uint32_t kCaptureRecorderBytes = 840;
namespace capture_state {
constexpr uint32_t kIdle = 0;
constexpr uint32_t kReset2 = 2;  // 2 and 4: back to idle
constexpr uint32_t kReset4 = 4;
constexpr uint32_t kStartNamed = 11;    // a capture to the monitor's file
constexpr uint32_t kRecording = 12;
constexpr uint32_t kStartUnnamed = 13;
constexpr uint32_t kRecordingHang = 14;  // a GPU hang's capture
constexpr uint32_t kStartHang = 15;     // the GPU hang reported
}  // namespace capture_state
// The capture recorder's virtual functions (slots 4, 9 and 10, written
// below): Release, Finish, Start.
// The graphics monitor's routines (its record's words): allocate, free.
constexpr uint32_t kMonitorAllocate = 12;
constexpr uint32_t kMonitorFree = 16;
constexpr uint32_t kMonitorPresentHook = 4;  // called with 0 at each present

// The performance counters' set-up record (on the frame, from +96).
constexpr uint32_t kCounterSetupBytes = 240;

u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

// The command write position, the segment ended first when it's past its
// limit.
uint32_t CommandWrite(Guest& g, uint32_t device) {
  const DeviceObject& d = Device(device);
  uint32_t write = d.command_write;
  if (write > d.command_limit) {
    write = g.Call(sub_8229C8D8, device);  // ends the segment (wrapped)
  }
  return write;
}

// The monitors' records: the graphics monitor's, the debug monitor's.
uint32_t GraphicsMonitor() { return Word(Word(kGraphicsMonitorSlot)); }
uint32_t DebugMonitor() { return Word(Word(game::kernel::kDebugMonitorSlot)); }

// A notification to the graphics monitor's routine (its first word), or
// without one to the debug monitor's.
void NotifyMonitor(Guest& g, uint32_t code, uint32_t argument) {
  uint32_t routine = 0;
  const uint32_t graphics = GraphicsMonitor();
  if (graphics != 0) {
    routine = Word(graphics);
  } else {
    const uint32_t debug = DebugMonitor();
    if (debug != 0) {
      routine = Word(debug + game::kernel::kDebugMonitorRoutine);
    }
  }
  if (routine != 0) {
    g.CallAddress(routine, code, argument);
  }
}

// The debug monitor's table (0 without a monitor).
uint32_t DebugMonitorTable() {
  const uint32_t debug = DebugMonitor();
  return debug != 0 ? uint32_t(Word(debug + kDebugMonitorTable)) : 0u;
}

// --- The capture recorder ---

// A block the graphics monitor allocated for the capture, freed on release.
struct CaptureRecord {
  u32_be block;
  u32_be unknown_4;  // cleared when the capture finishes
  u32_be unknown_8;
};
GUEST_SIZE(CaptureRecord, 12);

constexpr uint32_t kCaptureRecords = 64;

// The capture recorder (840 bytes, from the graphics monitor's allocator).
struct CaptureRecorder {
  u32_be vtable;
  CaptureRecord records[kCaptureRecords];
  u32_be unknown_772;
  u32_be flags;  // capture_recorder_flags
  u32_be unknown_780[6];
  u32_be progress_block;  // the device's progress block (GPU address)
  u32_be unknown_808[2];
  u32_be unknown_816[6];
};
GUEST_SIZE(CaptureRecorder, 840);
GUEST_OFFSET(CaptureRecorder, records, 4);
GUEST_OFFSET(CaptureRecorder, flags, 776);
GUEST_OFFSET(CaptureRecorder, progress_block, 804);
GUEST_OFFSET(CaptureRecorder, unknown_816, 816);

namespace capture_recorder_flags {
constexpr uint32_t kFailed = 0x80000000;
constexpr uint32_t kQuiet = 0x20000000;  // no notifications; Finish reports a failure
constexpr uint32_t kRecording = 0x10000000;
constexpr uint32_t kState = 0xFC000000;  // cleared by Start
}  // namespace capture_recorder_flags

CaptureRecorder& Recorder(uint32_t recorder) { return *At<CaptureRecorder>(recorder); }

// The monitor's notification for capture data, and its record: two words
// (2, 32), then the data's size in words and its address.
constexpr uint32_t kMonitorCaptureData = 43;
struct CaptureDataRecord {
  u32_be kind;   // 2
  u32_be bytes;  // 32
  u32_be words;
  u32_be data;
};
GUEST_SIZE(CaptureDataRecord, 16);
// The data's header: what it is, its size and three words of its own.
struct CaptureDataHeader {
  u32_be kind;
  u32_be size;
  u32_be values[3];
};
GUEST_SIZE(CaptureDataHeader, 20);
constexpr uint32_t kCaptureDataCopied = 8;  // data of this kind is sent from a copy
constexpr uint32_t kCaptureCopyAttributes = 0x24800000;

// The capture data notification: to the graphics monitor's routine when
// there is a graphics monitor (none when it has no routine), else to the
// debug monitor's, which the library calls without checking it.
void NotifyCaptureData(Guest& g, uint32_t record) {
  uint32_t routine;
  if (const uint32_t graphics = GraphicsMonitor(); graphics != 0) {
    routine = Word(graphics);
    if (routine == 0) {
      return;
    }
  } else {
    const uint32_t debug = DebugMonitor();
    if (debug == 0) {
      return;
    }
    routine = Word(debug + game::kernel::kDebugMonitorRoutine);
  }
  g.CallAddress(routine, kMonitorCaptureData, record);
}

// The capture data sent to the monitor: the header, then (when there is any)
// the data, from a copy for kind 8. Nothing while the recorder is quiet. The
// records sit on the library's frame (224 bytes): the header's record at 80,
// the data's at 96 (or the copy's at 112), the header at 128; every word
// written.
void SendCaptureData(Guest& g, uint32_t recorder, uint32_t kind, uint32_t data, uint32_t size,
                     uint32_t value0, uint32_t value1, uint32_t value2) {
  StackFrame frame(g.ctx, 224);
  CaptureDataHeader& header = *At<CaptureDataHeader>(frame.Local(128));
  header.kind = kind;
  header.size = size;
  header.values[0] = value0;
  header.values[1] = value1;
  header.values[2] = value2;
  if (Recorder(recorder).flags & capture_recorder_flags::kQuiet) {
    return;
  }
  CaptureDataRecord& header_record = *At<CaptureDataRecord>(frame.Local(80));
  header_record.kind = 2;
  header_record.bytes = 32;
  header_record.words = 5;
  header_record.data = frame.Local(128);
  NotifyCaptureData(g, frame.Local(80));
  if (size == 0) {
    return;
  }
  if (kind != kCaptureDataCopied) {
    CaptureDataRecord& record = *At<CaptureDataRecord>(frame.Local(96));
    record.kind = 2;
    record.bytes = 32;
    record.words = size >> 2;
    record.data = data;
    NotifyCaptureData(g, frame.Local(96));
    return;
  }
  const uint32_t copy = g.Call(sub_82295118, size, kCaptureCopyAttributes);  // XMemAlloc
  g.Call(sub_8258CB90, copy, data, size);  // memcpy (wrapped)
  CaptureDataRecord& record = *At<CaptureDataRecord>(frame.Local(112));
  record.kind = 2;
  record.bytes = 32;
  record.words = size >> 2;
  record.data = copy;
  NotifyCaptureData(g, frame.Local(112));
  g.Call(sub_822951B0, copy, kCaptureCopyAttributes);  // XMemFree
}

// A capture recorder made by the graphics monitor (none without one).
uint32_t MakeCaptureRecorder(Guest& g) {
  uint32_t recorder = 0;
  const uint32_t graphics = GraphicsMonitor();
  if (graphics != 0 && Word(graphics + kMonitorAllocate) != 0) {
    recorder = g.CallAddress(Word(graphics + kMonitorAllocate), kCaptureRecorderBytes);
  }
  if (recorder == 0) {
    return 0;
  }
  Word(recorder) = kCaptureRecorderVtable;
  // 64 records of three words, cleared.
  for (uint32_t i = 0; i < 64 * 3; i++) {
    Word(recorder + 4 + 4 * i) = 0;
  }
  return recorder;
}

void FreeCaptureRecorder(Guest& g, uint32_t recorder) {
  if (recorder == 0) {
    return;
  }
  ReleaseCaptureRecorder(g, recorder, 0);
  const uint32_t graphics = GraphicsMonitor();
  if (graphics != 0 && Word(graphics + kMonitorFree) != 0) {
    g.CallAddress(Word(graphics + kMonitorFree), recorder);
  }
}

// A capture begins: the commands so far finished, a recorder made and
// started on the progress block.
void StartCapture(Guest& g, uint32_t device) {
  link::FinishCommands(g, device);
  const uint32_t recorder = MakeCaptureRecorder(g);
  if (recorder != 0) {
    DeviceObject& d = Device(device);
    d.capture_object = recorder;
    StartCaptureRecorder(recorder, link::GpuAddress(d.progress_block));
  }
}

// The capture ends: the recorder finishes with the front buffer's fetch
// constant and is freed.
void FinishCapture(Guest& g, uint32_t device) {
  link::FinishCommands(g, device);
  DeviceObject& d = Device(device);
  const uint32_t recorder = d.capture_object;
  if (recorder != 0) {
    // The library hands Finish the front buffer's fetch constant, which it
    // doesn't read.
    FinishCaptureRecorder(g, recorder);
    FreeCaptureRecorder(g, recorder);
    d.capture_object = 0;
  }
}

}  // namespace

uint32_t ReleaseCaptureRecorder(Guest& g, uint32_t recorder, uint32_t flags) {
  StackFrame frame(g.ctx, 112);
  CaptureRecorder& r = Recorder(recorder);
  r.vtable = kCaptureRecorderVtable;
  {
    // The blocks freed last first, each through the monitor's free routine
    // (read again for each).
    StackFrame free_frame(g.ctx, 112);
    for (uint32_t i = kCaptureRecords; i-- > 0;) {
      const uint32_t block = r.records[i].block;
      if (block == 0) {
        continue;
      }
      const uint32_t graphics = GraphicsMonitor();
      if (graphics != 0 && Word(graphics + kMonitorFree) != 0) {
        g.CallAddress(Word(graphics + kMonitorFree), block);
      }
    }
  }
  if (flags & 1) {
    g.Call(sub_8258C868, recorder);  // operator delete
  }
  return recorder;
}

uint32_t FinishCaptureRecorder(Guest& g, uint32_t recorder) {
  constexpr uint32_t kFail = 0x80004005;         // E_FAIL
  constexpr uint32_t kOutOfMemory = 0x8007000E;  // E_OUTOFMEMORY
  StackFrame frame(g.ctx, 112);
  CaptureRecorder& r = Recorder(recorder);
  if (!(r.flags & capture_recorder_flags::kRecording)) {
    return kFail;
  }
  r.flags = r.flags & ~capture_recorder_flags::kRecording;
  SendCaptureData(g, recorder, 0, 0, 0, 0, 0, 0);
  for (CaptureRecord& record : r.records) {
    record.unknown_4 = 0;
  }
  if (r.flags & (capture_recorder_flags::kFailed | capture_recorder_flags::kQuiet)) {
    return kOutOfMemory;
  }
  return 0;
}

void StartCaptureRecorder(uint32_t recorder, uint32_t progress_block) {
  CaptureRecorder& r = Recorder(recorder);
  r.progress_block = progress_block;
  r.unknown_772 = 0;
  for (u32_be& word : r.unknown_780) {
    word = 0;
  }
  for (u32_be& word : r.unknown_816) {
    word = 0;
  }
  r.unknown_808[0] = 0;
  r.unknown_808[1] = 0;
  r.flags = r.flags & ~capture_recorder_flags::kState;
}

void SetCounterClocks(Guest& g, uint32_t device, uint32_t counters_on) {
  DeviceObject& d = Device(device);
  const uint32_t on_now = (d.flags_10930 >> 2) & 1;
  if (on_now != counters_on) {
    link::FinishCommands(g, device);
    // The clocks' gating: off while the counters count.
    g.Call(__imp__VdEnableDisableClockGating, counters_on == 0 ? 1u : 0u);
    if (counters_on == 0) {
      CommandWriter commands(CommandWrite(g, device));
      commands.Put(kRegisterReadModifyWrite);
      commands.Put(kClockGating0);
      commands.Put(0xFFFFFFFF);
      commands.Put(Word(kCounterGating0) | kCounterGatingBits);
      commands.Put(kRegisterReadModifyWrite);
      commands.Put(kClockGating1);
      commands.Put(0xFFFFFFFF);
      commands.Put(Word(kCounterGating1));
      d.command_write = commands.at();
    }
  }
  d.flags_10930 =
      uint8_t((d.flags_10930 & ~kClocksUngated) | (counters_on == 1 ? kClocksUngated : 0));
  d.counter_state = counters_on != 0 ? 3 : 0;
}

void WriteStampMarker(Guest& g, uint32_t device, uint32_t address) {
  CommandWriter commands(CommandWrite(g, device));
  commands.Put(kStampWrite);
  commands.Put(kStampWriteEvent);
  commands.Put(link::GpuAddress(address));
  commands.Put(kStampMarker);
  Device(device).command_write = commands.at();
}

void SetBackendControl(Guest& g, uint32_t device, uint32_t value) {
  DeviceObject& d = Device(device);
  d.backend_control = (d.backend_control & ~0x3000u) | ((value << 12) & 0x3000);
  CommandWriter commands(CommandWrite(g, device));
  commands.Put(Register(kWaitUntil));
  commands.Put(kWaitIdle);
  commands.Put(Register(kBackendControl));
  commands.Put(d.backend_control);
  d.command_write = commands.at();
}

void SetClipPlane(Guest& g, uint32_t device, uint32_t index, uint32_t plane_address) {
  DeviceObject& d = Device(device);
  const f32_be* plane = At<f32_be>(plane_address);
  f32_be* kept = d.clip_planes[index];
  for (uint32_t i = 0; i < 4; i++) {
    kept[i] = float(plane[i]);
  }
  CommandWriter commands(CommandWrite(g, device));
  commands.Put(Register(kWaitUntil));
  commands.Put(kWaitIdle);
  commands.Put(3u << 16 | (kClipPlane0 + 4 * index));  // four registers
  for (uint32_t i = 0; i < 4; i++) {
    commands.Put(*At<u32_be>(AddressOf(&plane[i])));
  }
  d.command_write = commands.at();
  d.other_state_dirty |= 0x8000000000000000ull >> (46 + index);
}

void ResetDrawState(Guest& g, uint32_t device, uint32_t keep_tiles) {
  DeviceObject& d = Device(device);
  if (keep_tiles == 0) {
    CommandWriter commands(CommandWrite(g, device));
    commands.Put(kBinMaskLow);
    commands.Put(d.tile_select != 0 ? uint32_t(d.tile_select) : kAllBins);
    commands.Put(kBinSelectLow);
    commands.Put(kAllBins);
    commands.Put(kBinMaskHigh);
    commands.Put(0);
    commands.Put(kBinSelectHigh);
    commands.Put(0);
    d.command_write = commands.at();
    SetBackendControl(g, device, (d.backend_control >> 12) & 3);
  }
  calls::SetScissorRect(g, device, AddressOf(&d.scissor_rect));
  for (uint32_t i = 0; i < kClipPlanes; i++) {
    SetClipPlane(g, device, i, AddressOf(d.clip_planes[i]));
  }
  d.vertex_constants_dirty = ~0ull;
  d.pixel_constants_dirty = ~0ull;
  d.shader_state_dirty = ~0ull;
  d.render_state_dirty = ~0ull;
  d.other_state_dirty = ~0ull;
}

uint32_t RetrainEdram(Guest& g, uint32_t device, uint32_t index, uint32_t worker) {
  // The library's frame: the kernel writes the command position at +80,
  // reads +84 and has a work buffer at +96.
  StackFrame frame(g.ctx, 2192);
  g.Call(__imp__KeEnterCriticalRegion);
  game::kernel::EnterCriticalSection(g, Word(kCalibrationLockSlot));
  if (worker != 0) {
    g.Call(__imp__VdRetrainEDRAMWorker, 0u);
  }
  u32_be& write = *At<u32_be>(frame.Local(80));
  *At<u32_be>(frame.Local(84)) = 0;
  write = 0;
  auto retrain = [&] {
    return g.Call(__imp__VdRetrainEDRAM, index, frame.Local(80), kRetrainWords * 4,
                  frame.Local(84), frame.Local(96), kRetrainBufferBytes);
  };
  if (retrain() != 0) {
    if (worker == 0) {
      link::FinishCommands(g, device);
    }
    // Until the kernel is done: its commands into the command buffer, run.
    uint32_t more;
    do {
      write = link::CommandRoom(g, device, kRetrainWords) + 4;
      more = retrain();
      write = write - 4;
      Device(device).command_write = write;
      link::FinishCommands(g, device);
    } while (more != 0);
  }
  game::kernel::LeaveCriticalSection(g, Word(kCalibrationLockSlot));
  g.Call(__imp__KeLeaveCriticalRegion);
  return 1;
}

void CaptureStep(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  u32_be& state = Word(kCaptureState);
  // Starts a capture to `file`: the next state, or idle when the monitor
  // refused it.
  auto start = [&](uint32_t file, uint32_t single_frame, uint32_t next) {
    if (int32_t(g.Call(sub_8259F518, file, 2u, single_frame)) < 0) {  // monitor notification 37
      return uint32_t(capture_state::kIdle);
    }
    StartCapture(g, device);
    return next;
  };
  switch (uint32_t(state)) {
    case capture_state::kReset2:
    case capture_state::kReset4:
      state = capture_state::kIdle;
      break;
    case capture_state::kStartNamed:
      link::FinishCommands(g, device);
      state = start(kCaptureFile, 0, capture_state::kRecording);
      break;
    case capture_state::kRecording:
      FinishCapture(g, device);
      SetCounterClocks(g, device, (d.flags_10930 >> 2) & 1);
      g.Call(sub_8259F5A0, 2u);  // monitor notification 38
      state = capture_state::kIdle;
      break;
    case capture_state::kStartUnnamed:
      state = start(kUnnamedCapture, 1, capture_state::kRecordingHang);
      break;
    case capture_state::kStartHang:
      state = start(kCrashDumpCapture, 1, capture_state::kRecordingHang);
      break;
    case capture_state::kRecordingHang: {
      FinishCapture(g, device);
      g.Call(sub_8259F5A0, 2u);  // monitor notification 38
      const uint32_t debug = DebugMonitor();
      if (debug != 0) {
        g.CallAddress(Word(debug + game::kernel::kDebugMonitorRoutine), kMonitorCaptureDone,
                      kCaptureTag);
      }
      SetCounterClocks(g, device, (d.flags_10930 >> 2) & 1);
      if ((d.flags_10929 & kHangDump) != 0) {
        d.flags_10929 &= uint8_t(~kHangDump);
        if (d.hang_callback != 0) {
          g.CallAddress(d.hang_callback, 0u);
        }
        // The library's debug print (sub_822A9688 formats the text into 260
        // bytes first: it has no fields), then its debugger break.
        g.Call(__imp__DbgPrint, kCrashDumpText);
        ppc_trap(g.ctx, g.base, 22);
      }
      state = capture_state::kIdle;
      break;
    }
    default:
      break;
  }
  NotifyMonitor(g, kMonitorPresent, d.present_count);
}

void PresentStatistics(Guest& g, uint32_t device) {
  // The library's frame: the performance counters' set-up record at +96.
  StackFrame frame(g.ctx, 384);
  DeviceObject& d = Device(device);
  uint32_t next_write = 0;
  const uint32_t flags = d.monitor_flags;
  if ((flags & 0x400) != 0) {
    const uint32_t table = DebugMonitorTable();
    d.monitor_answer = g.CallAddress(Word(table + 16), device);
    d.monitor_flags = 0;
  } else if ((flags & 0x100) != 0) {
    const uint32_t table = DebugMonitorTable();
    const int32_t answer =
        int32_t(g.CallAddress(Word(table + 12), kPerformanceCaptureFile, (flags & 0xFF) << 20));
    d.monitor_answer = uint32_t(answer);
    if (answer < 0) {
      d.monitor_flags = 0;
    } else {
      d.monitor_flags = (d.monitor_flags & ~0x100u) | 0x400;
    }
  }

  // The present count and the time base ticks since the last present.
  const uint32_t last_low = d.present_time_low, last_high = d.present_time_high;
  d.present_count = d.present_count + 1;
  const uint64_t now = game::kernel::TimeBase();
  if ((uint64_t(last_high) << 32 | last_low) != 0) {
    d.present_ticks = uint32_t(now) - last_low;
  }
  const uint64_t counted_48 = d.unknown_20248;
  d.unknown_20248 = 0;
  d.present_time_low = uint32_t(now);
  const uint64_t counted_40 = d.unknown_20240;
  d.present_time_high = uint32_t(now >> 32);
  const uint32_t counter_state = d.counter_state;
  d.unknown_20240 = 0;
  d.unknown_20260 = uint32_t(counted_48);
  d.unknown_20256 = uint32_t(counted_40);

  // The performance counters a debug monitor asked for (counter_state is
  // only set to 1 by the monitor's callback, sub_822ADC40).
  if (counter_state == 1) {
    const uint32_t setup = frame.Local(96);
    game::crt::FillMemory(setup, 0, kCounterSetupBytes);
    auto put = [&](uint32_t offset, uint32_t value) { Word(frame.Local(offset)) = value; };
    put(96, 0);
    put(104, 6);
    put(100, 2);
    put(320, 6);
    put(156, 8);
    put(160, 13);
    put(164, 37);
    put(312, 19);
    put(316, 19);
    put(324, 25);
    put(328, 26);
    put(212, 200);
    put(140, 30);
    if ((d.flags_10930 & kClocksUngated) == 0) {
      SetCounterClocks(g, device, 1);
    }
    for (u32_be& block : d.counter_blocks) {
      if (block == 0) {
        // reach: unused with native_device (only from sub_822AE4A0)
        block = g.Call(sub_82299360, device, 1u);  // the counters' block
      }
    }
    // reach: unused with native_device (only from sub_822AE4A0)
    g.Call(sub_822993F8, device, setup, 0u);  // the counters' set-up commands
    d.counter_read = 0;
    d.counter_state = 2;
    d.counter_write = next_write;
  } else if (counter_state == 2) {
    if ((d.flags_10930 & kClocksUngated) == 0) {
      g.Call(sub_821611F0, device, 1u);  // (empty)
    }
    if (d.counter_write != 2) {
      next_write = d.counter_write + 1;
    }
    if (next_write != d.counter_read) {
      // reach: unused with native_device (only from sub_822AE4A0)
      g.Call(sub_82299A18, device, uint32_t(d.counter_blocks[next_write]), 0u);  // the counters' read
      d.counter_write = next_write;
    }
  }
  CaptureStep(g, device);
  const uint32_t graphics = GraphicsMonitor();
  if (graphics != 0 && Word(graphics + kMonitorPresentHook) != 0) {
    g.CallAddress(Word(graphics + kMonitorPresentHook), 0u);
  }
}

void Swap(Guest& g, uint32_t device, uint32_t front_buffer, uint32_t scaler) {
  // The library's frame: the kernel's swap arguments at +96 to +112, its
  // system command buffer at +160 (148 bytes) and mark at +116, the persist
  // record at +120 and +136; the swap's two stack arguments at +84 and +92.
  StackFrame frame(g.ctx, 384);
  DeviceObject& d = Device(device);
  g.Call(sub_8258CB90, AddressOf(d.front_buffer_header), front_buffer,
         kFrontBufferHeaderBytes);  // memcpy (wrapped)

  // The front buffer: its address, format, size (the kernel's arguments) and
  // the color space.
  const FrontBufferFetch& fetch = *At<FrontBufferFetch>(front_buffer + kFrontBufferFetchOffset);
  const uint32_t size_bias = ((fetch.word3 >> 30) & 2) + 1;
  const uint32_t color_space = d.front_buffer_color_space;
  u32_be& swap_address = *At<u32_be>(frame.Local(96));
  u32_be& swap_height = *At<u32_be>(frame.Local(100));
  u32_be& swap_width = *At<u32_be>(frame.Local(104));
  u32_be& swap_format = *At<u32_be>(frame.Local(108));
  u32_be& swap_color_space = *At<u32_be>(frame.Local(112));
  swap_color_space = color_space;
  swap_format = fetch.format_address & 0x3F;
  swap_address = fetch.format_address & 0xFFFFF000;
  swap_height = ((fetch.size >> 13) & 0x1FFF) + size_bias;
  swap_width = (fetch.size & 0x1FFF) + size_bias;

  // A debug monitor's time stamps: the ring's next two cleared, a marker
  // written into the first.
  bool stamped = false;
  if (d.stamps_on != 0 && d.stamp_write - d.stamp_read < kStampsHeld) {
    auto stamp = [&](uint32_t n) {
      return d.progress_block + 4 * (((d.stamp_write + n) & kStampMask) + kStampWords);
    };
    Word(stamp(0)) = 0;
    Word(stamp(1)) = 0;
    WriteStampMarker(g, device, stamp(0));
    stamped = true;
  }

  // The kernel's swap packet (none while a capture records).
  const uint32_t system_buffer = frame.Local(160);
  if (d.capture_object != 0) {
    game::crt::FillMemory(system_buffer, 0, kSystemCommandBufferBytes);
  } else {
    g.Call(__imp__VdGetSystemCommandBuffer, system_buffer, frame.Local(116));
    const uint32_t room = link::CommandRoom(g, device, kSwapPacketWords);
    Word(frame.Local(84)) = AddressOf(&swap_width);
    Word(frame.Local(92)) = AddressOf(&swap_height);
    g.Call(__imp__VdSwap, room + 4, front_buffer + kTextureFetchConstant,
           d.progress_block + 8, system_buffer, uint32_t(Word(frame.Local(116))),
           AddressOf(&swap_address), AddressOf(&swap_format), AddressOf(&swap_color_space));
    d.command_write = room + 4 * kSwapPacketWords;
  }
  // The system command buffer's words: 1 kept, 2 says the display changed
  // (its scaler settings from +32, 56 bytes; +36 whether they're new; +144
  // whether a pending scaler is dropped).
  d.swap_answer = Word(system_buffer + 4);
  if (stamped) {
    WriteStampMarker(g, device,
                     d.progress_block + 4 * (((d.stamp_write + 1) & kStampMask) + kStampWords));
    d.stamp_write = d.stamp_write + 2;
  }

  bool send_scaler = false;
  bool scaler_sent = false;
  if ((d.flags_10929 & kDisplayModePending) != 0) {
    SetDisplayMode(g, device, AddressOf(&d.back_buffer_width), 1);
  }
  if (scaler != 0 &&
      std::memcmp(At<uint8_t>(scaler), &d.scaler_parameters, sizeof(ScalerParameters)) != 0) {
    g.Call(sub_8258CB90, AddressOf(&d.scaler_parameters), scaler,
           uint32_t(sizeof(ScalerParameters)));  // memcpy (wrapped)
    SetVideoScaler(g, device, scaler);
  }

  if (Word(system_buffer + 8) != 0 && swap_color_space == color_space) {
    // The display changed: the kernel's scaler settings, sent when new.
    const uint32_t settings = system_buffer + 32;
    if (Word(system_buffer + 28) != 0 &&
        std::memcmp(At<uint8_t>(settings), &d.scaler_settings, sizeof(ScalerSettings)) != 0) {
      g.Call(sub_8258CB90, AddressOf(&d.scaler_settings), settings,
             uint32_t(sizeof(ScalerSettings)));  // memcpy (wrapped)
      SendScaler(g, device, swap_width, swap_height, settings);
      scaler_sent = true;
      d.flags_10930 |= kScalerPending;
    } else if ((d.flags_10930 & kScalerPending) != 0 && Word(system_buffer + 144) == 0) {
      send_scaler = true;
    }
    const uint32_t format =
        swap_format == kFloatFrontBufferFetchFormat ? kFormatFloat10 : kFormatX8R8G8B8;
    if ((d.flags_10930 & kGammaSent) == 0) {
      SendGamma(g, device, format, 0);
    }
    d.flags_10930 |= kGammaSent;
  } else {
    if ((d.flags_10930 & kScalerPending) != 0) {
      game::crt::FillMemory(AddressOf(&d.scaler_settings), 0, sizeof(ScalerSettings));
      send_scaler = true;
    }
    if ((d.flags_10930 & kGammaSent) != 0) {
      SendGamma(g, device, d.front_buffer_format, AddressOf(&d.gamma_ramp));
    }
    d.flags_10930 &= uint8_t(~kGammaSent);
  }
  if (send_scaler) {
    d.flags_10930 &= uint8_t(~kScalerPending);
    SendScaler(g, device, swap_width, swap_height, AddressOf(&d.pending_scaler));
    scaler_sent = true;
  }

  // The display's surface address, when it moved.
  if (d.display_address != swap_address) {
    const uint32_t address = link::GpuAddress(swap_address);
    CommandWriter commands(CommandWrite(g, device));
    commands.Put(Register(kDisplaySurfaceAddress));
    commands.Put(address);
    d.command_write = commands.at();
    d.display_address = swap_address;
    if ((d.flags_10929 & device_flags_10929::kNoGpu) != 0) {
      // The GPU is gone: the processor sets it through the register window.
      uint8_t* base = g.base;
      REX_MM_STORE_U32(kDisplaySurfaceAddressWindow, address);
    }
  }
  // After a scaler change: the display's update lock let go once the scaler
  // took it, and the flip.
  if (scaler_sent) {
    CommandWriter commands(CommandWrite(g, device));
    commands.Put(Register(kDisplayUpdateLock));
    commands.Put(0);
    commands.Put(kWaitRegisterMemory);
    commands.Put(kWaitRegister);
    commands.Put(kScalerUpdate);
    commands.Put(0);
    commands.Put(1);
    commands.Put(kWaitPollInterval);
    commands.Put(Register(kDisplayFlipControl));
    commands.Put(1);
    d.command_write = commands.at();
  }
  // A display mode set: the display's output no longer forced, the display
  // kept on through the mode change and the kernel's kept block freed.
  if ((d.flags_10929 & kDisplayModePending) != 0) {
    CommandWriter commands(CommandWrite(g, device));
    commands.Put(kRegisterReadModifyWrite);
    commands.Put(kOutputControl);
    commands.Put(0xFFFFFFFE);
    commands.Put(0);
    d.command_write = commands.at();
    // The persist record: three words cleared, the block's address at +136.
    for (uint32_t offset = 120; offset < 132; offset += 4) {
      Word(frame.Local(offset)) = 0;
    }
    if (g.Call(__imp__VdPersistDisplay, frame.Local(120), frame.Local(136)) != 0) {
      g.Call(__imp__MmFreePhysicalMemory, 1u, uint32_t(Word(frame.Local(136))));
    }
    d.flags_10929 &= uint8_t(~kDisplayModePending);
  }

  // The segment ends with the present; EDRAM retraining; the next segment.
  const uint32_t fence = d.current_fence;
  g.Call(sub_8229C8D8, device);  // ends the segment (wrapped)
  RetrainEdram(g, device, 0, 0);
  link::BeginSegment(g, device, d.ring.segment_min_bytes >> 2);
  d.flags_10929 &= uint8_t(~device_flags_10929::kIntervalWaited);
  d.segment_fences[1] = uint32_t(d.segment_fences[0]);
  d.segment_fences[0] = fence;
  PresentStatistics(g, device);
  ResetDrawState(g, device, 0);
}

// --- Display mode and gamma ---

namespace {

// The gamma ramps' entries.
constexpr uint32_t kRampEntries = 256;
constexpr uint32_t kRampPieces = 128;
// The 10-bit table a display correction makes (1024 entries).
constexpr uint32_t kCorrectionEntries = 1024;
constexpr uint32_t kCorrectionMax = 1023;

// The display's gamma kinds (VdGetCurrentDisplayGamma).
constexpr uint32_t kGammaSrgb = 1;
constexpr uint32_t kGammaBt709 = 2;
constexpr uint32_t kGammaPower = 3;

// The transfer curves' constants (read-only image data).
constexpr float kEntryStep = std::bit_cast<float>(0x3A802008u);  // 0x82013DF8: 1 / 1023
constexpr double kHalf = 0.5;                                     // 0x82002270
constexpr double kCorrectionScale = 1023.0;                       // 0x82013E00
constexpr float kOne = 1.0f;                                      // 0x82000A20
// sRGB.
constexpr double kSrgbLinearLimit = std::bit_cast<double>(0x3FA4B5DCC63F1412ull);   // 0x82013DB8: 0.04045
constexpr float kSrgbLinearScale = std::bit_cast<float>(0x3D9E8391u);              // 0x82013DB4: 1 / 12.92
constexpr float kSrgbOffset = std::bit_cast<float>(0x3D6147AEu);                   // 0x82013DB0: 0.055
constexpr double kSrgbPower = std::bit_cast<double>(0x4003333340000000ull);         // 0x82013DA8: 2.4
constexpr float kSrgbScale = std::bit_cast<float>(0x3F72A76Fu);                    // 0x82013DA0: 1 / 1.055
constexpr double kSrgbEncodeLimit = std::bit_cast<double>(0x3F69A5C37387B719ull);   // 0x82013D98: 0.0031308
constexpr float kSrgbEncodeLinearScale = std::bit_cast<float>(0x414EB852u);        // 0x82013D90: 12.92
constexpr double kSrgbEncodePower = std::bit_cast<double>(0x3FDAAAAAA0000000ull);   // 0x82013D88: 1 / 2.4
constexpr float kSrgbEncodeScale = std::bit_cast<float>(0x3F870A3Du);              // 0x82013D80: 1.055
// BT.709.
constexpr double kBt709LinearLimit = std::bit_cast<double>(0x3FB4C985F06F6944ull);  // 0x82013DF0: 0.0812
constexpr float kBt709LinearScale = std::bit_cast<float>(0x3E638E39u);             // 0x82013DEC: 1 / 4.5
constexpr float kBt709Offset = std::bit_cast<float>(0x3DCAC083u);                  // 0x82013DE8: 0.099
constexpr double kBt709Power = std::bit_cast<double>(0x4001C71C80000000ull);        // 0x82013DE0: 1 / 0.45
constexpr float kBt709Scale = std::bit_cast<float>(0x3F68F065u);                   // 0x82013DD8: 1 / 1.099
constexpr double kBt709EncodeLimit = std::bit_cast<double>(0x3F926E978D4FDF3Bull);  // 0x82013DD0: 0.018
constexpr float kBt709EncodeLinearScale = std::bit_cast<float>(0x40900000u);       // 0x82002528: 4.5
constexpr double kBt709EncodePower = std::bit_cast<double>(0x3FDCCCCCC0000000ull);  // 0x82013DC8: 0.45
constexpr float kBt709EncodeScale = std::bit_cast<float>(0x3F8CAC08u);             // 0x82013DC0: 1.099

float FusedMultiplySubtract(float a, float b, float c) {
  return float(std::fma(double(a), double(b), -double(c)));
}

// sRGB: `decode` from the curve to linear, else back.
float SrgbCurve(Guest& g, float x, bool decode) {
  if (decode) {
    if (!(x > kSrgbLinearLimit)) {
      return x * kSrgbLinearScale;
    }
    return float(game::crt::Pow(g, double((x + kSrgbOffset) * kSrgbScale), kSrgbPower));
  }
  if (!(x > kSrgbEncodeLimit)) {
    return x * kSrgbEncodeLinearScale;
  }
  const float curved = float(game::crt::Pow(g, double(x), kSrgbEncodePower));
  return FusedMultiplySubtract(curved, kSrgbEncodeScale, kSrgbOffset);
}

// BT.709 (a TV's): `decode` from the curve to linear, else back.
float Bt709Curve(Guest& g, float x, bool decode) {
  if (decode) {
    if (x < kBt709LinearLimit) {
      return x * kBt709LinearScale;
    }
    return float(game::crt::Pow(g, double((x + kBt709Offset) * kBt709Scale), kBt709Power));
  }
  if (x < kBt709EncodeLimit) {
    return x * kBt709EncodeLinearScale;
  }
  const float curved = float(game::crt::Pow(g, double(x), kBt709EncodePower));
  return FusedMultiplySubtract(curved, kBt709EncodeScale, kBt709Offset);
}

// The 10-bit correction from an sRGB ramp to the display's curve: for each
// of 1024 levels, sRGB decoded and the display's curve applied.
void DisplayCorrection(Guest& g, uint16_t (&table)[kCorrectionEntries]) {
  // The library's frame: the kernel writes the display's gamma kind at +84
  // and its power at +88.
  StackFrame frame(g.ctx, 2224);
  g.ctx.fpscr.disableFlushMode();  // the library's float math: no flush to zero
  g.Call(__imp__VdGetCurrentDisplayGamma, frame.Local(84), frame.Local(88));
  const uint32_t kind = Word(frame.Local(84));
  const float power = *At<f32_be>(frame.Local(88));
  for (uint32_t i = 0; i < kCorrectionEntries; i++) {
    const float linear = SrgbCurve(g, float(int32_t(i)) * kEntryStep, true);
    float level;
    if (kind == kGammaSrgb) {
      level = SrgbCurve(g, linear, false);
    } else if (kind == kGammaPower) {
      level = float(game::crt::Pow(g, double(linear), double(kOne / power)));
    } else {
      level = Bt709Curve(g, linear, false);  // BT.709 and any other kind
    }
    const int32_t value = base::TruncateToInt32(std::fma(double(level), kCorrectionScale, kHalf));
    table[i] = uint16_t(std::clamp(value, 0, int32_t(kCorrectionMax)));
  }
}

// A ramp corrected for the display: each entry's top 10 bits looked up.
void CorrectRamp(Guest& g, GammaRamp& ramp) {
  uint16_t table[kCorrectionEntries];
  DisplayCorrection(g, table);
  for (uint32_t i = 0; i < kRampEntries; i++) {
    ramp.blue[i] = uint16_t(table[ramp.blue[i] >> 6] << 6);
    ramp.green[i] = uint16_t(table[ramp.green[i] >> 6] << 6);
    ramp.red[i] = uint16_t(table[ramp.red[i] >> 6] << 6);
  }
}

// A piece corrected: its start and end looked up (the end held to 1023).
void CorrectPiece(GammaPiece& piece, const uint16_t (&table)[kCorrectionEntries]) {
  const uint32_t start = piece.base >> 6;
  uint32_t end = start + (piece.delta >> 6);
  if ((end & 0xFFFF) > kCorrectionMax) {
    end = kCorrectionMax;
  }
  piece.base = uint16_t(table[start] << 6);
  piece.delta = uint16_t((table[end & 0xFFFF] - table[start]) << 6);
}

void CorrectRampPwl(Guest& g, GammaRampPwl& ramp) {
  uint16_t table[kCorrectionEntries];
  DisplayCorrection(g, table);
  for (uint32_t i = 0; i < kRampPieces; i++) {
    CorrectPiece(ramp.red[i], table);
    CorrectPiece(ramp.green[i], table);
    CorrectPiece(ramp.blue[i], table);
  }
}

// The identity ramps (corrected for the display with `correct`).
void IdentityRamp(Guest& g, GammaRamp& ramp, bool correct) {
  for (uint32_t i = 0; i < kRampEntries; i++) {
    const uint16_t level = uint16_t(((i * kCorrectionMax / 255) << 6) & 0x3FFFC0);
    ramp.red[i] = level;
    ramp.green[i] = level;
    ramp.blue[i] = level;
  }
  if (correct) {
    CorrectRamp(g, ramp);
  }
}

void IdentityRampPwl(Guest& g, GammaRampPwl& ramp, bool correct) {
  for (uint32_t i = 0; i < kRampPieces; i++) {
    const uint32_t base = (i * 0xFFFF / 127) & 0xFFFF;
    const uint32_t next = (i + 1) * 0xFFFF / 127;
    const uint16_t delta = uint16_t(next - base);
    for (GammaPiece* channel : {ramp.red, ramp.green, ramp.blue}) {
      channel[i].base = uint16_t(base);
      channel[i].delta = delta;
    }
  }
  if (correct) {
    CorrectRampPwl(g, ramp);
  }
}

// The display's lookup table written: its mode (`pieces` for the piece
// form) and the write mask, then each entry and its index.
void PutGammaStart(CommandWriter& commands, uint32_t pieces) {
  commands.Put(1u << 16 | kGammaMode);  // two registers: the mode, the index
  commands.Put(pieces);
  commands.Put(0);
  commands.Put(Register(kGammaWriteMask));
  commands.Put(7);
}
// The entry's register checked (the write took) and the index moved on.
void PutGammaEntryEnd(CommandWriter& commands, uint32_t data_register, uint32_t value,
                      uint32_t index) {
  constexpr uint32_t kConditionalWrite = 0xC0054500;
  commands.Put(kConditionalWrite);
  commands.Put(7);
  commands.Put(data_register);
  commands.Put(value);
  commands.Put(0xFFFFFFFF);
  commands.Put(kGammaIndex);
  commands.Put(index);
}

void SendRamp(Guest& g, uint32_t device, const GammaRamp& ramp) {
  constexpr uint32_t kWords = 5 + kRampEntries * 9;
  CommandWriter commands(link::CommandRoom(g, device, kWords));
  PutGammaStart(commands, 0);
  for (uint32_t i = 0; i < kRampEntries; i++) {
    const uint32_t color =
        uint32_t(ramp.red[i] >> 6) << 20 | uint32_t(ramp.green[i] >> 6) << 10 | ramp.blue[i] >> 6;
    commands.Put(Register(kGammaColor));
    commands.Put(color);
    PutGammaEntryEnd(commands, kGammaColor, color, i + 1);
  }
  Device(device).command_write = commands.at();
}

void SendRampPwl(Guest& g, uint32_t device, const GammaRampPwl& ramp) {
  constexpr uint32_t kWords = 5 + kRampPieces * 11;
  CommandWriter commands(link::CommandRoom(g, device, kWords));
  PutGammaStart(commands, 1);
  for (uint32_t i = 0; i < kRampPieces; i++) {
    commands.Put(2u << 16 | 0x8000 | kGammaPiece);  // three words to the one register
    for (const GammaPiece* channel : {ramp.red, ramp.green, ramp.blue}) {
      commands.Put(uint32_t(channel[i].delta) << 16 | channel[i].base);
    }
    PutGammaEntryEnd(commands, kGammaPiece, 0, i + 1);
  }
  Device(device).command_write = commands.at();
}

// A ramp corrected for the display, kept and sent when the display's
// differs.
void KeepRamp(Guest& g, uint32_t device, GammaRamp ramp) {
  DeviceObject& d = Device(device);
  CorrectRamp(g, ramp);
  if (std::memcmp(&d.gamma_ramp, &ramp, sizeof(GammaRamp)) != 0) {
    d.gamma_ramp = ramp;
    SendRamp(g, device, ramp);
  }
}

void KeepRampPwl(Guest& g, uint32_t device, GammaRampPwl ramp) {
  DeviceObject& d = Device(device);
  CorrectRampPwl(g, ramp);
  if (std::memcmp(&d.gamma_ramp_pwl, &ramp, sizeof(GammaRampPwl)) != 0) {
    d.gamma_ramp_pwl = ramp;
    SendRampPwl(g, device, ramp);
  }
}

}  // namespace

void SetGammaRamp(Guest& g, uint32_t device, uint32_t ramp) {
  KeepRamp(g, device, *At<GammaRamp>(ramp));
}

void SetGammaRampPwl(Guest& g, uint32_t device, uint32_t ramp) {
  KeepRampPwl(g, device, *At<GammaRampPwl>(ramp));
}

void SendGamma(Guest& g, uint32_t device, uint32_t format, uint32_t ramp) {
  const bool pieces = format == kFormatFloat10;
  CommandWriter commands(CommandWrite(g, device));
  commands.Put(kRegisterReadModifyWrite);
  commands.Put(kDisplayControl);
  commands.Put(0xFFFFF8FF);
  commands.Put(pieces ? 0x100 : 0);
  commands.Put(Register(kGammaControl));
  commands.Put(pieces ? 3 : 0);
  Device(device).command_write = commands.at();
  if (pieces) {
    GammaRampPwl identity;
    if (ramp == 0) {
      IdentityRampPwl(g, identity, true);
    }
    SendRampPwl(g, device, ramp == 0 ? identity : *At<GammaRampPwl>(ramp));
  } else {
    GammaRamp identity;
    if (ramp == 0) {
      IdentityRamp(g, identity, true);
    }
    SendRamp(g, device, ramp == 0 ? identity : *At<GammaRamp>(ramp));
  }
}

void SetDisplayMode(Guest& g, uint32_t device, uint32_t parameters_address, uint32_t set_gamma) {
  // The library's frame: the kernel's display information at +80.
  StackFrame frame(g.ctx, 1744);
  DeviceObject& d = Device(device);
  struct Parameters {
    u32_be back_buffer_width;
    u32_be back_buffer_height;
    uint8_t unknown_8[56];
    u32_be front_buffer_format;
    u32_be front_buffer_color_space;
  };
  const Parameters& parameters = *At<Parameters>(parameters_address);
  if (set_gamma != 0) {
    uint32_t mode_flags = 0;
    const uint32_t format = parameters.front_buffer_format & 0x3F;
    if (format != kFloatFrontBufferFetchFormat && format != 54) {
      GammaRamp ramp;
      IdentityRamp(g, ramp, false);
      KeepRamp(g, device, ramp);
    } else {
      GammaRampPwl ramp;
      IdentityRampPwl(g, ramp, false);
      KeepRampPwl(g, device, ramp);
      mode_flags = 0x08000000;  // the 10-bit float output
    }
    uint32_t mode = 0x40000000 | (parameters.front_buffer_color_space & 3) << 28 | mode_flags;
    // A standard definition back buffer (720 x 480 or 576).
    if (parameters.back_buffer_width == 720 &&
        (parameters.back_buffer_height == 480 || parameters.back_buffer_height == 576)) {
      mode |= 2;
    }
    g.Call(__imp__VdSetDisplayMode, mode);
  }
  const uint32_t info_address = frame.Local(80);
  g.Call(__imp__VdGetCurrentDisplayInformation, info_address);
  const guest::kernel::DisplayInformation& info =
      *At<guest::kernel::DisplayInformation>(info_address);
  d.display_width = uint32_t(info.display_width);
  d.display_height = uint32_t(info.display_height);
  d.display_fill_width = uint32_t(info.actual_display_width);
  d.display_color_format = uint32_t(info.front_buffer_color_format);
}

// --- The video scaler ---

namespace {

// The scaler filter a profile other than 0 asks for.
constexpr uint32_t kScalerFilterProfiled = 3;
// The graphics notification the scaler's settings go to.
constexpr uint32_t kNotifyScaler = 1;
// The scaler's command buffer: 200 words, no-ops first; the room the
// scaler's commands take (the lock and wait before, the unlock after).
constexpr uint32_t kScalerWords = 200;
constexpr uint32_t kScalerNoOperation = 0x80000000;
constexpr uint32_t kScalerRoomWords = 220;

// The settings for a video mode's parameters: the source and output, both
// filters 3 when there's a profile, else 0, their parameters 0.
void ScalerFromParameters(const ScalerParameters& parameters, ScalerSettings& settings) {
  settings.source = parameters.source;
  settings.output_width = uint32_t(parameters.output_width);
  settings.output_height = uint32_t(parameters.output_height);
  const uint32_t filter = parameters.filter_profile != 0 ? kScalerFilterProfiled : 0;
  settings.vertical_filter = filter;
  settings.horizontal_filter = filter;
  for (uint32_t i = 0; i < 3; i++) {
    settings.vertical_filter_parameters[i] = 0.0f;
    settings.horizontal_filter_parameters[i] = 0.0f;
  }
}

// The graphics notification routines told the scaler's settings for a
// front buffer of width x height.
void NotifyScaler(Guest& g, uint32_t device, uint32_t width, uint32_t height, uint32_t settings) {
  // The library's frame: the settings worked out at +80, the notice at +144
  // (front buffer and display sizes, then the settings).
  StackFrame frame(g.ctx, 240);
  const DeviceObject& d = Device(device);
  WorkOutScaler(g, device, width, height, settings, frame.Local(80));
  const uint32_t notice = frame.Local(144);
  *At<guest::u16_be>(notice) = uint16_t(width);
  *At<guest::u16_be>(notice + 2) = uint16_t(height);
  *At<guest::u16_be>(notice + 4) = uint16_t(d.display_width);
  *At<guest::u16_be>(notice + 6) = uint16_t(d.display_height);
  g.Call(sub_8258CB90, notice + 8, frame.Local(80), uint32_t(sizeof(ScalerSettings)));  // memcpy (wrapped)
  g.Call(__imp__VdCallGraphicsNotificationRoutines, kNotifyScaler, notice);
}

// The settings kept for the next Swap, and the notification sent: for the
// front buffer's size (or the back buffer's without one).
void KeepScaler(Guest& g, uint32_t device, const ScalerSettings& settings) {
  DeviceObject& d = Device(device);
  uint32_t width, height;
  if (d.auto_front_buffer != 0) {
    const FrontBufferFetch& fetch = *At<FrontBufferFetch>(d.auto_front_buffer + kFrontBufferFetchOffset);
    const uint32_t size_bias = ((fetch.word3 >> 30) & 2) + 1;
    width = (fetch.size & 0x1FFF) + size_bias;
    height = ((fetch.size >> 13) & 0x1FFF) + size_bias;
  } else {
    width = d.back_buffer_width;
    height = d.back_buffer_height;
  }
  g.Call(sub_8258CB90, AddressOf(&d.pending_scaler), AddressOf(&settings),
         uint32_t(sizeof(ScalerSettings)));  // memcpy (wrapped)
  d.flags_10930 |= kScalerPending;
  NotifyScaler(g, device, width, height, AddressOf(&d.pending_scaler));
}

}  // namespace

void SetVideoScaler(Guest& g, uint32_t device, uint32_t parameters) {
  // The library's frame: the settings at +80, handed to KeepScaler.
  StackFrame frame(g.ctx, 144);
  ScalerSettings& settings = *At<ScalerSettings>(frame.Local(80));
  ScalerFromParameters(*At<ScalerParameters>(parameters), settings);
  KeepScaler(g, device, settings);
}

void WorkOutScaler(Guest& g, uint32_t device, uint32_t width, uint32_t height,
                   uint32_t settings_address, uint32_t out_address) {
  const DeviceObject& d = Device(device);
  const ScalerSettings& settings = *At<ScalerSettings>(settings_address);
  // The source: the whole front buffer when none is given.
  int32_t left = settings.source.left, top = settings.source.top;
  int32_t right = settings.source.right, bottom = settings.source.bottom;
  if (left == 0 && right == 0 && top == 0 && bottom == 0) {
    right = int32_t(width);
    bottom = int32_t(height);
  }
  const uint32_t source_width = uint32_t(right - left);
  const uint32_t source_height = uint32_t(bottom - top);
  // The output: the display's width when none is given, its height from the
  // source's shape (the display's height when that's widescreen, taller
  // than the source or than the display).
  uint32_t output_width = settings.output_width;
  if (output_width == 0) {
    output_width = d.display_width;
  }
  uint32_t output_height = settings.output_height;
  if (output_height == 0) {
    output_height = source_width != 0 ? output_width * source_height / source_width : 0;
    if (source_width == 0) {
      ppc_trap(g.ctx, g.base, 0);  // the library's divide check
    }
    if ((d.present_flags & 1) != 0 || (g.Call(__imp__VdQueryVideoFlags) & 1) != 0 ||
        output_height > source_height || output_height > d.display_height) {
      output_height = d.display_height;
    }
  }
  g.Call(sub_8258CB90, out_address, settings_address,
         uint32_t(sizeof(ScalerSettings)));  // memcpy (wrapped)
  ScalerSettings& out = *At<ScalerSettings>(out_address);
  out.output_width = output_width;
  out.output_height = output_height;
  out.source.left = left;
  out.source.top = top;
  out.source.right = right;
  out.source.bottom = bottom;
}

void SendScaler(Guest& g, uint32_t device, uint32_t width, uint32_t height,
                uint32_t settings_address) {
  // The library's frame: the settings worked out at +128, the filter types
  // at +112 and +116, the filters' tables at +992, the scaler's command
  // buffer at +192 (800 bytes); the stack arguments at +84 to +108.
  StackFrame frame(g.ctx, 2528);
  DeviceObject& d = Device(device);
  WorkOutScaler(g, device, width, height, settings_address, frame.Local(128));
  const ScalerSettings& settings = *At<ScalerSettings>(frame.Local(128));

  // Where the picture goes on the display: on a display whose picture
  // fills less than its width, an output (and a source) between the two
  // widths is held to the filled width and centered.
  const uint32_t display_width = d.display_width;
  const uint32_t fill_width = d.display_fill_width;
  uint32_t source_left = uint32_t(int32_t(settings.source.left));
  uint32_t source_width = uint32_t(int32_t(settings.source.right) - int32_t(settings.source.left));
  const uint32_t source_top = uint32_t(int32_t(settings.source.top));
  const uint32_t source_height =
      uint32_t(int32_t(settings.source.bottom) - int32_t(settings.source.top));
  uint32_t output_width = settings.output_width;
  if (fill_width != display_width) {
    if (output_width >= fill_width && output_width <= display_width) {
      output_width = fill_width;
    }
    if (source_width >= fill_width && source_width <= display_width) {
      source_left = (display_width - output_width) >> 1;
      source_width = fill_width;
    }
  }
  const uint32_t output_height = settings.output_height;
  const uint32_t output_left = (fill_width - output_width) >> 1;
  const uint32_t output_top = (uint32_t(d.display_height) - output_height) >> 1;
  auto pair = [](uint32_t high, uint32_t low) { return (high & 0xFFFF) << 16 | (low & 0xFFFF); };

  // The filters: the types (the settings' words 6 and 10, the first picked
  // from the widths, the second from the heights, when 0) at +112 and +116,
  // their tables at +992 (the height filter takes the parameters at +156,
  // the width filter those at +172).
  u32_be& vertical_filter = *At<u32_be>(frame.Local(112));
  u32_be& horizontal_filter = *At<u32_be>(frame.Local(116));
  vertical_filter = uint32_t(settings.vertical_filter);
  horizontal_filter = uint32_t(settings.horizontal_filter);
  scaler::MakeFilters(g, device, pair(source_left, source_top), pair(source_width, source_height),
                      pair(output_left, output_top), pair(output_width, output_height),
                      pair(width, height), frame.Local(116), frame.Local(156), frame.Local(112),
                      frame.Local(172), frame.Local(992));

  // The scaler's commands (no-ops until the kernel writes them) between the
  // display's update lock and the scaler's update.
  const uint32_t scaler_commands = frame.Local(192);
  g.Call(__imp__RtlFillMemoryUlong, scaler_commands, kScalerWords * 4, kScalerNoOperation);
  CommandWriter commands(link::CommandRoom(g, device, kScalerRoomWords));
  commands.Put(Register(kScalerUpdate));
  commands.Put(kScalerUpdateLock);
  commands.Put(Register(kScalerEnable));
  commands.Put(1);
  commands.Put(Register(kScalerUpdate));
  commands.Put(0);
  commands.Put(kWaitRegisterMemory);
  commands.Put(kWaitRegister);
  commands.Put(kScalerUpdate);
  commands.Put(0);
  commands.Put(1);
  commands.Put(kWaitPollInterval);
  commands.Put(Register(kDisplayFlipControl));
  commands.Put(0);
  commands.Put(Register(kDisplayUpdateLock));
  commands.Put(1);
  commands.Put(Register(kScalerUpdate));
  commands.Put(kScalerUpdateLock);
  const uint32_t last = commands.at();
  // The kernel's arguments: the source (unadjusted), the output, the front
  // buffer, the filters and their tables, the command buffer and its size.
  const uint32_t given_left = uint32_t(int32_t(settings.source.left));
  const uint32_t given_top = uint32_t(int32_t(settings.source.top));
  Word(frame.Local(84)) = frame.Local(172);
  Word(frame.Local(92)) = frame.Local(992);
  Word(frame.Local(100)) = scaler_commands;
  Word(frame.Local(108)) = kScalerWords;
  const uint32_t words =
      g.Call(__imp__VdInitializeScalerCommandBuffer, pair(given_left, given_top),
             pair(uint32_t(int32_t(settings.source.right)) - given_left,
                  uint32_t(int32_t(settings.source.bottom)) - given_top),
             pair(output_left, output_top), pair(output_width, output_height),
             pair(width, height), uint32_t(horizontal_filter), frame.Local(156),
             uint32_t(vertical_filter));
  g.Call(sub_8258CB90, last + 4, scaler_commands, words * 4);  // memcpy (wrapped)
  CommandWriter after(last + words * 4);
  after.Put(Register(kScalerUpdate));
  after.Put(0);
  d.command_write = after.at();
}

}  // namespace present
}  // namespace renderer::device
