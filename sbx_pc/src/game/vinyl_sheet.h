// The vinyl sheet's host path (--native_vinyl_sheet): the sheet drawn again on
// the host at sheet_resolution times its size, and compressed on the host:
// BC7 for what the renderer draws (renderer/host_textures.h), and DXT5 for
// the game's own texture in place of the texture library's compressor. The
// game's sheet, its placements and the models' UVs stay as they are.
//
// The host copy is drawn on a thread of its own, in the order the game draws
// the sheet, so a 4x sheet doesn't hold up the game: until its BC7 is made,
// the game's DXT5 is drawn.

#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace game::vinyl_sheet {

// --native_vinyl_sheet.
bool On();

// A host copy of a sheet, `scale` times its size each way: ARGB words (as
// the sheet's), rows packed.
struct Canvas {
  uint32_t scale = 1;
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> pixels;
};

// Game thread. Whether the sheet whose pixels are at `sheet` (guest; the
// sheet `width` x `height`) has a host copy, started now from its pixels so
// far if it has none. False with the host path off or sheet_resolution at 1x.
bool StartCopy(uint32_t sheet, uint32_t width, uint32_t height);

// Game thread. A draw into the sheet's host copy, run on the copy's thread
// after the draws queued before it; nothing if the sheet has no copy.
void QueueDraw(uint32_t sheet, std::function<void(Canvas&)> draw);

// The sheet or texture whose data is at `data` is gone (freed, or made
// anew): its host copy and host texture are dropped.
void Forget(uint32_t data);

// Whether Compress takes a sheet of this size.
bool CanCompress(uint32_t width, uint32_t height);

// Vinyl::Compress's encoding, in place of the library's compressor: the
// sheet's locked pixels (`pixels`, `sheet_pitch` bytes a row) as DXT5 into the
// new texture's locked level (`bits`, `pitch`; texture format `format`), then
// the host copy of the sheet at `sheet` (once its draws are done; else the
// sheet's pixels) handed to the renderer as BC7 for that texture.
void Compress(uint32_t sheet, uint32_t pixels, uint32_t sheet_pitch, uint32_t width,
              uint32_t height, uint32_t bits, uint32_t pitch, uint32_t format);

}  // namespace game::vinyl_sheet
