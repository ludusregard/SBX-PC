// Table patches in mod packages: a package's TABLES/<Table>.xml is a table
// patch in table_dump.h's format ("Patches"; what sbx --diff-tables writes):
// only the values it changes, never a whole dump.
//
//   <Table Name="CarTires" Mode="patch">
//     <Row Index="12" front_rim="17" rear_rim="17" />
//     <Row Key="25" kind="1" />            by the table's Key field (TABLES.xml)
//     <Constant Name="gravity" Value="9.8" />
//     <String Index="3" Value="Z33" />     the stock count appends one
//     <Bytes Offset="64">00FF</Bytes>      raw tables
//     <Row Add="true" From="7" rim="18" />  a growable table: an added row
//   </Table>
//
// This file reads a patch into the values it sets (checked against the
// schema, for the conflicts between packages) and merges several packages'
// patches over the player's dump in load order with ApplyTablePatch, one after
// another, so a later package's value for a field wins. The merged text is
// what the engine reads in place of the table's file (system/tables.h).

#pragma once

#include "launcher/table_dump.h"

#include <string>
#include <vector>

namespace launcher {

// One value a patch sets.
struct TableEdit {
  uint32_t row = 0;    // a rows table's row (when `key` is empty), a string's index, a raw table's byte
  std::string key;     // a rows table's row by its key field's value, when there was no dump to look it up in
  std::string field;   // a rows table's field, a constants table's constant; empty for a string or byte
  std::string value;   // in the dump's text format (a byte: two hex digits)
  bool appended = false;  // a row appended without an Index (`row`: its place in the patch)
};

struct TablePatch {
  std::string table;
  std::string source;  // who it's from (a package's id), for messages
  std::string file;    // shown in messages
  std::string text;    // the patch file, for ApplyTablePatch
  std::vector<TableEdit> edits;
};

// The file is a dumped table (<Table Name="..."> without Mode="patch").
bool IsTableDump(const std::string& text);

// Reads a patch of the table `name` (its file's name) against the schema.
// `base` is the player's dump of the table ("" when it isn't installed: row
// keys and string indexes are checked at the merge then; with it the patch
// must apply to it). False with `errors` when the file isn't a patch of a
// table the schema has, or an entry names something the table doesn't have
// or a value doesn't read. Rows can be added only to a growable table
// (table_dump.h, "Growable tables").
bool ReadTablePatch(const std::vector<TableSchema>& schema, const std::string& name, const std::string& text,
                    const std::string& base, TablePatch& patch, std::vector<std::string>& errors);

// Whether the patch sets every field of every row (a dump written as a patch).
bool PatchSetsEverything(const TableSchema& table, const TablePatch& patch);

// A field two patches set (rows two packages append are each their own).
struct TableConflict {
  std::string table;
  std::string where;           // "row 12 front_rim", "constant gravity", "string 3"
  std::string first, second;   // the patches' sources; the second wins
  std::string first_value, second_value;
};

// `base` (the table's dumped file) with `patches` applied over it in order
// (ApplyTablePatch): the table's file text with the merged values. A patch
// that doesn't apply over what's before it (a key no row has, strings that no
// longer fit) is left out, with the reason in `problems`. False with `error`
// when `base` isn't the table's file.
bool MergeTablePatches(const TableSchema& table, const std::string& base, const std::vector<const TablePatch*>& patches,
                       std::string& merged, std::vector<TableConflict>& conflicts, std::vector<std::string>& problems,
                       std::string& error);

}  // namespace launcher
