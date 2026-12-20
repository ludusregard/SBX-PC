// Where a growable table's rows are, as its TableRef reads them
// (game/table_refs.h): plain arithmetic on guest addresses, no memory, so the
// launcher tests check it too.

#pragma once

#include <cstdint>

namespace game {

struct TableRows {
  uint32_t address = 0;  // the stock rows
  uint32_t count = 0;
  uint32_t stride = 0;
  uint32_t extension = 0;  // the added rows (the content arena)
  uint32_t added = 0;
  uint32_t fallback = 0;       // the row an index past the rows reads
  bool fallback_past = false;  // or what follows the stock rows, as the original
};

// One part of a table placed as TABLES.xml says: with a Split, the first part
// (rows before it, and the added rows) or the second (from it, no added rows).
inline TableRows PartRows(uint32_t address, uint32_t count, uint32_t stride, uint32_t split, uint32_t extension,
                          uint32_t added, uint32_t fallback, bool fallback_past, bool second_part) {
  if (second_part) {
    return {address + split * stride, count - split, stride, 0, 0, 0, fallback_past};
  }
  return {address, split ? split : count, stride, extension, added, fallback, fallback_past};
}

// Row `index`'s address: a stock row, an added row (from the stock count on),
// or past them (`in_rows` false) the fallback row, or with fallback_past what
// follows the stock rows, up to as many rows again (row 0 beyond).
inline uint32_t RowAddress(const TableRows& rows, uint32_t index, bool& in_rows) {
  in_rows = true;
  if (index < rows.count) {
    return rows.address + index * rows.stride;
  }
  if (index - rows.count < rows.added) {
    return rows.extension + (index - rows.count) * rows.stride;
  }
  in_rows = false;
  if (rows.fallback_past) {
    return rows.address + (index < 2 * rows.count ? index : 0) * rows.stride;
  }
  return rows.address + rows.fallback * rows.stride;
}

}  // namespace game
