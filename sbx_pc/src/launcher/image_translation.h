// The install table that builds Shutokou Battle X's image data from another
// disc's executable (ASSETS/REMAP/<disc>_image_map.tsv, shipped; written by
// tools/xex_tables/itc_install_table.py). It holds addresses, the two games'
// function map, archive id ranges and, where the other game's value differs,
// a correction per item: none of SBX's data, except the few bytes that have no
// counterpart in the other game at all ('carry' rows, listed by the tool).
//
// One row per line, tab-separated, addresses in hex; '#' starts a comment:
//
//   image BASE SIZE ENTRY STACK DIGEST   SBX's layout and its image digest
//   section NAME START SIZE ro|rw        what the image map holds
//   ids FIRST LAST OFFSET                the other disc's archive ids FIRST to
//                                        LAST (decimal) are SBX's id + OFFSET
//   copy SBX LEN SRC                     the other image's bytes at SRC as they are;
//                                        data pointers translate through these
//   match SBX LEN SRC                    the same, not used for pointers
//   code SBX SRC                         the other image's code address at SRC, as
//                                        SBX's function (function rows)
//   data SBX SRC                         its data address at SRC, as SBX's (through
//                                        the copy rows; inside a copied object up
//                                        to 252 bytes past its start)
//   toc SBX SRC                          its archive id at SRC, as SBX's (ids rows)
//   address SBX VALUE                    an SBX address with no word to translate
//   fix SBX SRC WIDTH DELTAS             its items at SRC (WIDTH bytes, big-endian)
//                                        each plus a delta (decimal, comma-separated)
//   carry SBX BYTES                      no counterpart: SBX's bytes (hex)
//   function SRC SBX                     the function map
//   import LIBRARY SLOT THUNK            SBX's import records (THUNK 0: a variable)
//   field KEY BYTES                      a header field the game reads (image_map.h's
//                                        kImageFieldKeys) that SBX's executable has
//
// Rows write in file order, over sections that start zeroed.

#pragma once

#include "launcher/image_map.h"
#include "launcher/xex_loader.h"

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace launcher {

struct ImageTranslation {
  enum class Kind : uint8_t { kCopy, kMatch, kCode, kData, kToc, kAddress, kFix, kCarry };
  struct Row {
    Kind kind;
    uint32_t at = 0;
    uint32_t source = 0;  // the other image's address, or the address an 'address' row writes
    uint32_t length = 0;  // copy, match
    uint32_t width = 0;   // fix
    std::vector<int64_t> deltas;
    std::vector<uint8_t> bytes;  // carry
  };
  struct Section {
    std::string name;
    uint32_t start = 0, size = 0;
    bool writable = false;
  };
  struct IdRange {
    uint32_t first = 0, last = 0, offset = 0;
  };
  struct Import {
    std::string library;
    uint32_t slot = 0, thunk = 0;
  };

  uint32_t base = 0, image_size = 0, entry = 0, stack_size = 0;
  std::array<uint8_t, 20> digest{};
  std::vector<Section> sections;
  std::vector<IdRange> ids;
  std::vector<Row> rows;
  std::unordered_map<uint32_t, uint32_t> functions;
  std::vector<Import> imports;
  std::vector<ImageField> fields;
};

// False with `error` (naming the line) on a row that doesn't read.
bool ParseImageTranslation(const std::string& text, ImageTranslation& table, std::string& error);

// SBX's image map from the other disc's executable's image.
bool ImageMapFromTranslation(const XexImage& image, const ImageTranslation& table, ImageMap& map,
                             std::string& error);

}  // namespace launcher
