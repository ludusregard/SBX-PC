// The tables: the game data mods edit that sits in the executable's image (car
// tables, gauges, course and menu tables, string and asset id lists). The
// schema, TABLES.xml in the game folder, ships with the engine and holds only
// where each table is and how it's laid out, never its values:
//
//   <Tables Schema="1" Endian="big">
//     <Table Name="CourseRecords" Size="684">                    raw bytes
//       <Build Id="sbx" Address="825F2B94"/>
//     </Table>
//     <Table Name="CarTires" Count="61" Stride="24">              typed rows
//       <Build Id="sbx" Address="82003ED8"/>
//       <Field Name="front_rim" Offset="0" Type="s32"/>
//       <Field Name="front_width" Offset="4" Type="f32"/>
//       <Field Name="asset" Offset="8" Type="u32" Format="hex"/>
//       <Field Name="grip" Offset="12" Type="f32" Count="9"/>
//     </Table>
//   </Tables>
//
// Types: u8 s8 u16 s16 u32 s32 f32. Endian (on Tables or a Table): big (the
// image's order, the default) or little. Format="hex" writes 0x... values.
//
// The installer dumps each table from the image map into its own XML file
// (ASSETS/TABLES/SBX/<name>.xml): one <Row> per entry with a value per field
// (a field with a Count: its values separated by spaces), or <Bytes> lines
// (hex) for a raw table. The engine reads the files back over the image
// before the game starts (src/system/tables.cpp), so an edited file changes
// the game. Only the fields the schema names are written back; the bytes
// between them stay the image's.

#pragma once

#include "launcher/image_map.h"
#include "launcher/known_builds.h"
#include "launcher/xex_loader.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher {

struct WrittenFile;

struct TableField {
  std::string name;
  uint32_t offset = 0;
  std::string type;
  uint32_t count = 1;
  bool hex = false;
};

struct TableSchema {
  std::string name;
  uint32_t size = 0;    // raw tables
  uint32_t count = 0;   // typed tables: rows of `stride` bytes
  uint32_t stride = 0;
  bool little_endian = false;
  std::vector<std::pair<std::string, uint32_t>> addresses;  // build id -> address
  std::vector<TableField> fields;

  bool typed() const { return !fields.empty(); }
  uint32_t Bytes() const { return typed() ? count * stride : size; }
  // 0 when the schema has no address for the build.
  uint32_t Address(std::string_view build) const;
};

// The schema text (TABLES.xml); false with `error` on a malformed table.
bool ParseTableSchema(const std::string& text, std::vector<TableSchema>& tables, std::string& error);

// Reads a TABLES.xml file. False with an empty `error` when there's no file.
bool ReadTableSchema(const std::filesystem::path& file, std::vector<TableSchema>& tables, std::string& error);

// A table's dumped file: `bytes` are its Bytes() bytes from the image.
std::string WriteTable(const TableSchema& table, std::string_view build, uint32_t address,
                       std::span<const uint8_t> bytes);

// A dumped file's values written over `bytes` (the table's bytes from the
// image). A field a row leaves out keeps the image's value. False with `error`
// when the file doesn't match the schema or a value doesn't read.
bool ReadTable(const TableSchema& table, const std::string& text, std::span<uint8_t> bytes, std::string& error);

// The image map's bytes at `address` (zeros past a section's stored bytes);
// false when they aren't all in one section.
bool ReadImageBytes(const ImageMap& map, uint32_t address, std::span<uint8_t> out);
bool WriteImageBytes(ImageMap& map, uint32_t address, std::span<const uint8_t> bytes);

// Uses the schema set by SetTableSchema (none: nothing is dumped), at the
// addresses it gives for `build` (an image in that build's layout).
bool DumpTables(const XexImage& image, std::string_view build, const std::string& folder,
                std::vector<WrittenFile>& out, std::string& error);

void SetTableSchema(std::vector<TableSchema> tables);

// Reads <game folder>\TABLES.xml (shipped with the engine) into the schema; no
// file means no tables. False with `error` on a malformed file.
bool LoadTableSchema(const std::filesystem::path& game_folder, std::string& error);

// Dumping again on an installed game (sbx --dump-tables): the tables from the
// installed image map (IMAGE/SBX.image) with the game folder's TABLES.xml,
// listed in install.xml. A table file that differs from what install.xml
// recorded (edited) is kept unless `overwrite_edited`.
struct TableRedump {
  std::vector<std::string> written;  // content paths
  std::vector<std::string> kept;     // edited, left as they are
};
bool RedumpTables(const std::filesystem::path& game_folder, const std::string& content, bool overwrite_edited,
                  TableRedump& result, std::string& error);

// The content paths of the tables TABLES.xml names that install.xml doesn't
// list (an install made before the schema had them).
std::vector<std::string> UndumpedTables(const std::filesystem::path& game_folder);

}  // namespace launcher
