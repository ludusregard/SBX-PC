// Native file layer objects (--native_file_layer): the File, AsyncFile and
// GameFile constructors and destructors, GameFile's opens by name (read,
// write, async), and the Path/GamePath file name builders. The objects live
// on recompiled callers' stacks.
//
// File's own calls (OpenRead, OpenWrite, Close, Seek, Read, Write) and
// AsyncFile::Open are here too, over
// the system's file calls (CreateFile, which the patch loader and
// --log_file_opens wrap, ReadFile, WriteFile, SetFilePointer), which stay
// with the system layer. The archive stays recompiled.

#include "base/settings.h"
#include "game/std_types.h"
#include "hooks/guest_call.h"

#include <cstring>

SBX_SETTING_BOOL(native_file_layer, true, "Overrides", "Data and Saves",
                 "File layer objects and paths.");

namespace {

using game::String;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

constexpr uint32_t kGameFileVtable = 0x82002228;
constexpr uint32_t kAsyncFileVtable = 0x820699EC;
constexpr uint32_t kFileVtable = 0x82068E3C;
constexpr uint32_t kStreamVtable = 0x82068DD8;
constexpr uint32_t kPathVtable = 0x82069A1C;
constexpr uint32_t kGamePathVtable = 0x82002258;

// File, and AsyncFile and GameFile over it (no added fields).
struct File {
  u32_be vtable;
  i32_be handle;  // -1 while closed.
  u32_be position;
  u32_be size;

  void Construct(uint32_t class_vtable) {
    position = 0;
    handle = -1;
    size = 0;
    vtable = class_vtable;
  }
  // The handle isn't closed.
  void Destroy() { vtable = kStreamVtable; }
};

GUEST_SIZE(File, 16);
GUEST_OFFSET(File, handle, 4);

// Path, and GamePath over it.
struct Path {
  u32_be vtable;
  char text[540];

  void Construct() {
    text[0] = 0;
    vtable = kPathVtable;
  }
};
GUEST_SIZE(Path, 544);
GUEST_OFFSET(Path, text, 4);

enum PathKind : uint32_t {
  kPathPlain = 0,
  kPathPlain2 = 1,
  kPathWithFolders = 2,  // The two folder strings below, then the name.
};
constexpr uint32_t kPlainFormat = 0x82069A28;
constexpr uint32_t kPlain2Format = 0x82069A34;
constexpr uint32_t kFoldersFormat = 0x82069A40;
constexpr uint32_t kFolderString1 = 0x8264EBF8;  // std::strings
constexpr uint32_t kFolderString2 = 0x8264EBDC;

// Path::Build: other kinds print nothing.
char* BuildPath(Guest& g, Path* path, uint32_t kind, const char* name) {
  if (name == nullptr) {
    return nullptr;
  }
  if (kind == kPathWithFolders) {
    guest_call::InFrame(g.ctx, g.base, 96, 0x825792F0, [&](uint32_t) {
      g.Call(sub_8258ED70, path->text, kFoldersFormat, At<String>(kFolderString2)->Text(),
             At<String>(kFolderString1)->Text(), name);  // sprintf
    });
  } else if (kind == kPathPlain || kind == kPathPlain2) {
    guest_call::InFrame(g.ctx, g.base, 96, 0x82579310, [&](uint32_t) {
      g.Call(sub_8258ED70, path->text, kind == kPathPlain ? kPlainFormat : kPlain2Format, name);
    });
  }
  return path->text;
}

// The originals' frame sizes, with the Path at +80.
constexpr uint32_t kOpenByNameFrame = 640;
constexpr uint32_t kSetPathFrame = 624;
struct PathFrame {
  uint8_t linkage[80];
  Path path;
};
GUEST_OFFSET(PathFrame, path, 80);


// GamePath's sets.
char* SetGamePath(Guest& g, Path* game_path, uint32_t kind, const char* name,
                  uint32_t return_address) {
  guest_call::InFrame(g.ctx, g.base, kSetPathFrame, return_address, [&](uint32_t frame) {
    Path* built = &At<PathFrame>(frame)->path;
    built->Construct();
    if (const char* text = BuildPath(g, built, kind, name)) {
      std::strcpy(game_path->text, text);
    }
    built->vtable = kPathVtable;  // ~Path
  });
  return game_path->text;
}

// ---- File's calls

constexpr uint32_t kGenericRead = 0x80000000;
constexpr uint32_t kShareRead = 1;
constexpr uint32_t kOpenExisting = 3;
constexpr uint32_t kNormalAttributes = 128;

// The file layer's error hook (sub_8209AD48), run on every failure.
void ReportFileError(Guest& g) { g.Call(sub_8209AD48); }

// File::OpenRead: an open file isn't opened again (an error, false).
bool FileOpenRead(Guest& g, File* file, uint32_t name) {
  if (file->handle == -1) {
    const int32_t handle = int32_t(g.Call(sub_82292F48, name, kGenericRead, kShareRead, 0,  // CreateFile
                                          kOpenExisting, kNormalAttributes, 0));
    file->handle = handle;
    if (handle != -1) {
      file->size = g.Call(sub_82294028, handle, 0);  // GetFileSize
      return true;
    }
  }
  ReportFileError(g);
  return false;
}

constexpr uint32_t kGenericWrite = 0x40000000;
constexpr uint32_t kShareWrite = 2;
constexpr uint32_t kCreateAlways = 2;
constexpr uint32_t kOpenAlways = 4;
// Overlapped, unbuffered, sequential reads of a read-only file.
constexpr uint32_t kAsyncReadAttributes = 0x68000001;

// File::OpenWrite: a new file (an existing one is emptied). An open file
// isn't opened again (an error, false). The mode isn't read.
bool FileOpenWrite(Guest& g, File* file, uint32_t name, uint32_t /*mode*/) {
  if (file->handle == -1) {
    const int32_t handle = int32_t(g.Call(sub_82292F48, name, kGenericWrite, kShareWrite, 0,  // CreateFile
                                          kCreateAlways, kNormalAttributes, 0));
    file->handle = handle;
    if (handle != -1) {
      return true;
    }
  }
  ReportFileError(g);
  return false;
}

// AsyncFile::Open: for overlapped reads; `mode` points to a byte, 0 to make
// the file when it's missing. Neither an open file nor a failure reports an
// error.
bool AsyncFileOpen(Guest& g, File* file, uint32_t name, uint32_t mode) {
  if (file->handle != -1) {
    return false;
  }
  const uint32_t disposition = *At<uint8_t>(mode) == 0 ? kOpenAlways : kOpenExisting;
  const int32_t handle = int32_t(g.Call(sub_82292F48, name, kGenericRead, kShareRead, 0,  // CreateFile
                                        disposition, kAsyncReadAttributes, 0));
  file->handle = handle;
  if (handle == -1) {
    return false;
  }
  file->size = g.Call(sub_82294028, handle, 0);  // GetFileSize
  return true;
}

// File::OpenRead's signature, with the mode the opens by name pass on.
bool FileOpenReadMode(Guest& g, File* file, uint32_t name, uint32_t /*mode*/) {
  return FileOpenRead(g, file, name);
}

using OpenFunction = bool (*)(Guest& g, File* file, uint32_t name, uint32_t mode);

// GameFile's opens by name.
bool OpenByName(Guest& g, File* file, const char* name, uint32_t mode, OpenFunction open) {
  guest::StackFrame frame(g.ctx, kOpenByNameFrame);
  Path* path = &At<PathFrame>(frame.Local(0))->path;
  path->Construct();
  const char* text = BuildPath(g, path, kPathPlain, name);
  const bool opened = open(g, file, guest::AddressOf(text), mode);
  path->vtable = kPathVtable;  // ~Path
  return opened;
}

void FileClose(Guest& g, File* file) {
  if (file->handle != -1) {
    g.Call(sub_82292860, int32_t(file->handle));  // CloseHandle
    file->handle = -1;
  }
  file->position = 0;
  file->size = 0;
}

enum SeekFrom : uint32_t { kSeekStart = 0, kSeekCurrent = 1, kSeekEnd = 2 };

// File::Seek. The game's own bug: the system's file pointer is moved by the
// origin's number, not the distance; the file's position is kept from the
// distance (from the end counts as from here).
bool FileSeek(Guest& g, File* file, const u32_be* distance, const u32_be* from) {
  if (file->handle == -1) {
    ReportFileError(g);
    return false;
  }
  // The original maps the origin through a {0, 1, 2} table on its frame.
  const uint32_t origin = *from;
  if (int32_t(g.Call(sub_8259FAA8, int32_t(file->handle), origin, 0, origin)) == -1) {  // SetFilePointer
    ReportFileError(g);
    return false;
  }
  switch (uint32_t(*from)) {
    case kSeekStart:
      file->position = *distance;
      break;
    case kSeekCurrent:
    case kSeekEnd:
      file->position += *distance;
      break;
    default:
      break;
  }
  return true;
}

// The byte count ReadFile and WriteFile give back, on the caller's frame.
constexpr uint32_t kReadFrame = 112;
constexpr uint32_t kWriteFrame = 128;
constexpr uint32_t kCountLocal = 80;

// File::Read: the bytes read (0 on a failure).
uint32_t FileRead(Guest& g, File* file, uint32_t buffer, const u32_be* length) {
  guest::StackFrame frame(g.ctx, kReadFrame);
  u32_be* read = At<u32_be>(frame.Local(kCountLocal));
  *read = 0;
  if (g.Call(sub_82293A10, int32_t(file->handle), buffer, uint32_t(*length), read, 0) == 0) {  // ReadFile
    ReportFileError(g);
    return 0;
  }
  file->position += *read;
  return *read;
}

constexpr uint32_t kFileSource = 0x82068E24;  // The file layer's source file name.
constexpr uint32_t kSourceLineFormat = 0x82068E1C;  // "%s(%d):"
constexpr uint32_t kWriteFailed = 0x82068DF0;  // "WriteFile( 0x%x, 0x%x, 0x%x, 0x%x, NULL )"

// File::Write: the bytes written. A failure prints the call and stops the game.
uint32_t FileWrite(Guest& g, File* file, uint32_t buffer, const u32_be* length) {
  guest::StackFrame frame(g.ctx, kWriteFrame);
  u32_be* written = At<u32_be>(frame.Local(kCountLocal));
  *written = 0;
  if (g.Call(sub_82293798, int32_t(file->handle), buffer, uint32_t(*length), written, 0) != 0) {  // WriteFile
    file->position += *written;
    return *written;
  }
  g.Call(sub_82586A00, kSourceLineFormat, kFileSource, 155);  // the debug print
  g.Call(sub_82586A00, kWriteFailed, int32_t(file->handle), buffer, uint32_t(*length), written);
  // The original stops here with a write to address 0.
  *reinterpret_cast<volatile uint32_t*>(guest::Host(0)) = 0;
  return 0;
}

void DeleteIfAsked(Guest& g, void* object, uint32_t flags) {
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, object);  // operator delete
  }
}

}  // namespace

#define SBX_FILE_LAYER_FALLBACK(name)     \
  REX_FUNC_PROLOGUE();                    \
  if (!SBX_GET(native_file_layer)) {  \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  Guest g(ctx, base);

// Constructors and destructors: r3 = the object, left as is.

extern "C" REX_FUNC(sub_82572488) {  // File::File
  SBX_FILE_LAYER_FALLBACK(sub_82572488)
  At<File>(ctx.r3.u32)->Construct(kFileVtable);
}

// File::OpenRead: r4 the name; 1 when opened.
extern "C" REX_FUNC(sub_825721C0) {
  SBX_FILE_LAYER_FALLBACK(sub_825721C0)
  ctx.r3.u64 = FileOpenRead(g, At<File>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// File::OpenWrite: r4 the name; 1 when opened.
extern "C" REX_FUNC(sub_82572140) {
  SBX_FILE_LAYER_FALLBACK(sub_82572140)
  ctx.r3.u64 = FileOpenWrite(g, At<File>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32) ? 1 : 0;
}

// AsyncFile::Open: r4 the name, r5 the mode byte's address; 1 when opened.
extern "C" REX_FUNC(sub_825790C0) {
  SBX_FILE_LAYER_FALLBACK(sub_825790C0)
  ctx.r3.u64 = AsyncFileOpen(g, At<File>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82572250) {  // File::Close
  SBX_FILE_LAYER_FALLBACK(sub_82572250)
  FileClose(g, At<File>(ctx.r3.u32));
}

// File::Seek: r4 the distance's address, r5 the origin's; 1 when moved.
extern "C" REX_FUNC(sub_825722A0) {
  SBX_FILE_LAYER_FALLBACK(sub_825722A0)
  ctx.r3.u64 = FileSeek(g, At<File>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), At<u32_be>(ctx.r5.u32)) ? 1 : 0;
}

// File::Read: r4 the buffer, r5 the length's address; the bytes read.
extern "C" REX_FUNC(sub_82572370) {
  SBX_FILE_LAYER_FALLBACK(sub_82572370)
  ctx.r3.u64 = FileRead(g, At<File>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// File::Write: r4 the buffer, r5 the length's address; the bytes written.
extern "C" REX_FUNC(sub_825723E8) {
  SBX_FILE_LAYER_FALLBACK(sub_825723E8)
  ctx.r3.u64 = FileWrite(g, At<File>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// Stream's deleting destructor (vtable slot 0): r4 the flags.
extern "C" REX_FUNC(sub_825724B0) {
  SBX_FILE_LAYER_FALLBACK(sub_825724B0)
  File* file = At<File>(ctx.r3.u32);
  file->vtable = kStreamVtable;
  DeleteIfAsked(g, file, ctx.r4.u32);
  ctx.r3.u64 = guest::AddressOf(file);
}

extern "C" REX_FUNC(sub_82572130) {  // File::~File
  SBX_FILE_LAYER_FALLBACK(sub_82572130)
  At<File>(ctx.r3.u32)->Destroy();
}

extern "C" REX_FUNC(sub_82579070) {  // AsyncFile::AsyncFile
  SBX_FILE_LAYER_FALLBACK(sub_82579070)
  At<File>(ctx.r3.u32)->Construct(kAsyncFileVtable);
}

extern "C" REX_FUNC(sub_825790B0) {  // AsyncFile::~AsyncFile
  SBX_FILE_LAYER_FALLBACK(sub_825790B0)
  At<File>(ctx.r3.u32)->Destroy();
}

extern "C" REX_FUNC(sub_820A69B8) {  // GameFile::GameFile
  SBX_FILE_LAYER_FALLBACK(sub_820A69B8)
  At<File>(ctx.r3.u32)->Construct(kGameFileVtable);
}

extern "C" REX_FUNC(sub_820A69F8) {  // GameFile::~GameFile
  SBX_FILE_LAYER_FALLBACK(sub_820A69F8)
  At<File>(ctx.r3.u32)->Destroy();
}

extern "C" REX_FUNC(sub_825791D8) {  // Path::Path
  SBX_FILE_LAYER_FALLBACK(sub_825791D8)
  At<Path>(ctx.r3.u32)->Construct();
}

extern "C" REX_FUNC(sub_825791F8) {  // Path::~Path
  SBX_FILE_LAYER_FALLBACK(sub_825791F8)
  At<Path>(ctx.r3.u32)->vtable = kPathVtable;
}

extern "C" REX_FUNC(sub_820A6B98) {  // GamePath::GamePath (also its destructor)
  SBX_FILE_LAYER_FALLBACK(sub_820A6B98)
  At<Path>(ctx.r3.u32)->vtable = kGamePathVtable;
}

// Path::Build: r3 = the path, r4 = the kind, r5 = the name.
extern "C" REX_FUNC(sub_82579250) {
  SBX_FILE_LAYER_FALLBACK(sub_82579250)
  ctx.r3.u64 = guest::AddressOf(
      BuildPath(g, At<Path>(ctx.r3.u32), ctx.r4.u32, At<char>(ctx.r5.u32)));
}

// GamePath::SetGame: r3 = the game path, r4 = the name.
extern "C" REX_FUNC(sub_820A6BA8) {
  SBX_FILE_LAYER_FALLBACK(sub_820A6BA8)
  ctx.r3.u64 = guest::AddressOf(
      SetGamePath(g, At<Path>(ctx.r3.u32), kPathPlain, At<char>(ctx.r4.u32), 0x820A6BDC));
}

// GamePath::Set: SetGame with the second plain kind.
extern "C" REX_FUNC(sub_820A6C20) {
  SBX_FILE_LAYER_FALLBACK(sub_820A6C20)
  ctx.r3.u64 = guest::AddressOf(
      SetGamePath(g, At<Path>(ctx.r3.u32), kPathPlain2, At<char>(ctx.r4.u32), 0x820A6C54));
}

// GameFile::OpenRead, OpenWrite and OpenAsync by name: r3 = the file, r4 =
// the name, r5 passed on to File::OpenRead, File::OpenWrite or AsyncFile::Open.
extern "C" REX_FUNC(sub_820A6A70) {
  SBX_FILE_LAYER_FALLBACK(sub_820A6A70)
  ctx.r3.u64 = OpenByName(g, At<File>(ctx.r3.u32), At<char>(ctx.r4.u32), ctx.r5.u32, FileOpenReadMode);
}

extern "C" REX_FUNC(sub_820A6A08) {
  SBX_FILE_LAYER_FALLBACK(sub_820A6A08)
  ctx.r3.u64 = OpenByName(g, At<File>(ctx.r3.u32), At<char>(ctx.r4.u32), ctx.r5.u32, FileOpenWrite);
}

extern "C" REX_FUNC(sub_820A6AD8) {
  SBX_FILE_LAYER_FALLBACK(sub_820A6AD8)
  ctx.r3.u64 = OpenByName(g, At<File>(ctx.r3.u32), At<char>(ctx.r4.u32), ctx.r5.u32, AsyncFileOpen);
}

// Deleting destructors (vtable slot 0): r3 = the object, r4 = the flags.
extern "C" REX_FUNC(sub_820A6B40) {  // GameFile
  SBX_FILE_LAYER_FALLBACK(sub_820A6B40)
  File* file = At<File>(ctx.r3.u32);
  file->Destroy();
  DeleteIfAsked(g, file, ctx.r4.u32);
  ctx.r3.u64 = guest::AddressOf(file);
}

extern "C" REX_FUNC(sub_82579178) {  // AsyncFile
  SBX_FILE_LAYER_FALLBACK(sub_82579178)
  File* file = At<File>(ctx.r3.u32);
  file->Destroy();
  DeleteIfAsked(g, file, ctx.r4.u32);
  ctx.r3.u64 = guest::AddressOf(file);
}

extern "C" REX_FUNC(sub_82579208) {  // Path
  SBX_FILE_LAYER_FALLBACK(sub_82579208)
  Path* path = At<Path>(ctx.r3.u32);
  path->vtable = kPathVtable;
  DeleteIfAsked(g, path, ctx.r4.u32);
  ctx.r3.u64 = guest::AddressOf(path);
}

extern "C" REX_FUNC(sub_820A6C98) {  // GamePath
  SBX_FILE_LAYER_FALLBACK(sub_820A6C98)
  Path* path = At<Path>(ctx.r3.u32);
  path->vtable = kGamePathVtable;
  DeleteIfAsked(g, path, ctx.r4.u32);
  ctx.r3.u64 = guest::AddressOf(path);
}

// AsyncFile::Detach: doesn't close the handle.
extern "C" REX_FUNC(sub_82579160) {
  SBX_FILE_LAYER_FALLBACK(sub_82579160)
  File* file = At<File>(ctx.r3.u32);
  const int32_t handle = file->handle;
  file->handle = -1;
  ctx.r3.u64 = uint32_t(handle);
}

// Path::Text
extern "C" REX_FUNC(sub_825791F0) {
  SBX_FILE_LAYER_FALLBACK(sub_825791F0)
  ctx.r3.u64 = guest::AddressOf(At<Path>(ctx.r3.u32)->text);
}
