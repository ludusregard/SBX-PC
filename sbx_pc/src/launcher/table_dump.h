// The tables: the game data in the executable's image (car tables, gauges,
// course and menu tables, text, constants, string and asset id lists). The
// schema, TABLES.xml in the game folder, ships with the engine and holds only
// where each table is and how it's laid out, never its values:
//
//   <Tables Schema="1" Endian="big">
//     <Table Name="CourseRecords" Size="684" Gameplay="true">    raw bytes
//       <Build Id="sbx" Address="825F2B94"/>
//     </Table>
//     <Table Name="CarTires" Count="61" Stride="24">              rows of fields
//       <Build Id="sbx" Address="82003ED8"/>
//       <Field Name="front_rim" Offset="0" Type="s32"/>
//       <Field Name="asset" Offset="8" Type="u32" Format="hex"/>
//       <Field Name="grip" Offset="12" Type="f32" Count="9"/>
//       <Field Name="label" Offset="48" Type="ascii" Size="16"/>   fixed-size text
//       <Field Name="model" Offset="64" Type="ptr"/>               an address
//     </Table>
//     <Table Name="CarNames" Kind="strings" Size="512" Encoding="ascii" Align="4">
//       <Build Id="sbx" Address="82001000"/>                       a block of strings
//     </Table>
//     <Table Name="PhysicsConstants" Kind="constants">            named scalars
//       <Build Id="sbx"/>
//       <Constant Name="gravity" Address="825F0A3C" Type="f32"/>
//       <Constant Name="axis" Address="825F0A40" Type="f32" Count="3"/>
//     </Table>
//   </Tables>
//
// Field and constant types: u8 s8 u16 s16 u32 s32 f32 u64 f64; ptr (a 32-bit
// address, see below); ascii and utf16 (text in Size bytes, NUL-padded; utf16
// is UTF-16, the table's byte order). Count repeats a numeric field. Endian (on
// Tables or a Table): big (the image's order, the default) or little.
// Format="hex" writes 0x... values.
//
// Kinds:
//   (none)     rows: Count rows of Stride bytes, each with the Fields; or raw:
//              Size bytes, no fields.
//   strings    Size bytes of NUL-terminated strings, one after another, each
//              starting at a multiple of Align (default 1; 2 for utf16).
//              Encoding: ascii (default) or utf16. Reading lays the strings
//              out again from the start, so a string can grow as long as all
//              of them still fit in Size; the rest is zeros.
//   constants  one value per Constant, each at its own Address (for the one
//              build the table's <Build> names). For the stray numbers code
//              reads, grouped by subsystem.
//
// The installer dumps each table from the image map into its own XML file
// (ASSETS/TABLES/SBX/<name>.xml):
//   rows       one <Row> per entry with a value per field (a field with a
//              Count: its values separated by spaces);
//   raw        <Bytes> lines (hex);
//   strings    one <String Value="..."/> per string, in order;
//   constants  one <Constant Name="..." Address="..." Value="..."/> each (the
//              address is for reading; the schema's is used).
// Numbers are decimal (floats as the shortest text that reads back to the same
// bits, NaNs as their bits in hex), or 0x hex. Text: ascii writes bytes
// outside 0x20-0x7E as \xNN, utf16 writes UTF-8 with \uXXXX for control
// characters and lone surrogates; a backslash is \\. A ptr is written as
// 0, a table reference or 0x hex: Name (the table's first byte), Name[N]
// (row N, or string N of a strings table) and either with +K bytes after it.
// The dump names every address inside a table it knows (not the generated
// Unnamed_ tables, see TableSchema::unnamed); reading resolves the
// references after laying out the strings tables, so a pointer to a string
// follows it when the strings move.
//
// Other builds: a table the other disc's executable has too carries that
// build's <Build> with where the table's bytes are in its image, and the
// corrections that make them SBX's (written by tools/xex_tables/itc_tables.py):
//
//     <Build Id="itc" Address="8200CD70" Deltas="2">   the table's bytes there (a
//                                             constants table: its lowest
//                                             constant's; each constant as far
//                                             from it as in SBX's); Deltas: how
//                                             many <Delta>s the corrections file has
//       <Move Offset="96" Size="200" Address="82004100"/>   these bytes are here
//       <Pointer Offset="12" Value="825F2B94"/>  a word holding an image address:
//                                             SBX's address
//       <IdShift Offset="20" Shift="1"/>      an archive id: the build's id is
//                                             SBX's plus Shift
//     </Build>
//
// Data that genuinely differs takes deltas, added last: SBX's value minus the
// build's. They're in a file beside TABLES.xml, named once at its top,
//
//     <Corrections Build="itc" File="itc_corrections/itc.xml"/>
//
// which holds a <Deltas Table="..."> per table (a <Build> may also hold its
// <Delta>s itself):
//
//     <Delta Offset="8" Stride="16" Type="f32" Values="-4613735 0 7*3"/>
//                       numbers of Type from Offset, Stride bytes apart (default:
//                       the type's size), each plus its value with wrap-around
//                       integer arithmetic (a float's bits); v*n is v n times
//     <Delta Offset="100" Bytes="fe0001"/>   bytes from Offset, each plus its
//                                             byte (mod 256): text and raw data
//
// Offsets are in the table's bytes (Bytes()). The dump from such a build's
// image map is SBX's files, byte for byte. A table with no <Build> for it, or
// whose deltas are missing (no corrections file), can't be made from that disc
// (DumpTables refuses).
//
// The engine reads the files back over the image before the game starts
// (src/system/tables.cpp), so an edited file changes the game. Only what the
// schema names is written back (a rows table's bytes between fields stay as
// they were); a field or constant a file leaves out keeps its value.
//
// Docs: a Doc attribute on a <Table>, <Field> or <Constant> says what it is,
// its units and who reads it. Only the tools read it (tools/derex/tables_doc.py
// writes docs/tables/ from it); the launcher and the engine ignore it.
//
// Gameplay="true" marks a table that changes how a race plays (car specs,
// physics, courses, race rules): the gameplay fingerprint hashes it
// (launcher/mods.h).
//
// Growable tables: Grow="extend" on a rows table (or a strings table with a
// Count, its stock strings) lets mod patches add rows (strings) past the stock
// ones. The stock rows stay where they are, untouched; the added ones go to an
// extension block outside the image (the engine's content arena,
// system/content_arena.h), in the Xbox layout and byte order, and the native
// readers reach both through their table's TableRef (game/table_refs.h): row n
// below Count is the stock row, from Count on the extension's row n - Count.
//
//   <Table Name="TachFaces" Count="72" Stride="16" Grow="extend">
//   <Table Name="CarTires" Count="61" Stride="24" Grow="extend" Split="45">
//   <Table Name="CarOpenings" Count="18" Stride="48" Grow="extend" Fallback="none">
//   <Table Name="CarModelNames" Kind="strings" Size="328" Count="45" Grow="extend">
//
// Split="n": rows n and up are a second part (CarTires' traffic cars) that
// doesn't grow; added rows continue the first part (the first added row is
// the first part's row n). Fallback: the row a reader gets for an index past
// the rows (logged once per call site), 0 by default; "none": such an index
// reads what follows the stock rows, as the original did (tables whose rows
// don't cover every stock id: BodyKits, AeroSets and CarOpenings have blocks
// 0-17, car 2's block is 18). Ptr values can name added rows (Name[N]).
//
// Engine tables: Source="engine" on a rows table (no <Build>) marks data SBX
// defines itself rather than the image (launcher/engine_tables.h): its stock
// bytes are in SBX's code, the same for every disc. The dump writes its file
// from them; a missing file reads as the stock rows; patches, Grow and Gameplay
// work as above. Its rows aren't in the image: the engine lays the table out
// whole in the content arena (its stock rows, then its added rows).
//
//   <Table Name="CourseRoutes" Source="engine" Count="23" Stride="184" Grow="extend">
//
// Key: a rows table may name one of its fields as its key (Key="field"); a
// patch row can then name its row by that field's stock value instead of its
// index. A Key that names no field is ignored.
//
// Keys: KEYS.xml beside TABLES.xml gives SBX's short labels for stock ids (car
// ids, model blocks, course table entries) and the tables whose rows go by
// them. The dump and patches show a labeled row's label as a comment after it
// (<!-- 7 Z33 -->):
//
//   <Keys Schema="1">
//     <Set Name="car">
//       <Key Id="7" Label="Z33"/>                  an id without one stays a number
//       <Rows Table="PageLayouts" Per="2"/>        row = First + id x Per + k
//     </Set>                                       (First 0, Per 1 by default)
//   </Keys>
//
// Patches: a mod's TABLES/<Name>.xml holds only what it changes, over the
// player's stock dump (sbx --diff-tables writes them from edited dumps):
//
//   <Table Name="CarTires" Mode="patch">
//     <Row Index="7" front_width="245" />          rows: by index, only the
//     <Row Key="..." rim="18" />                   changed fields; Key: by the
//                                                  key field's stock value
//     <Constant Name="gravity" Value="9.8" />      constants: by name
//     <String Index="3" Value="..." />             strings: by index; the stock
//                                                  count appends one
//     <Bytes Offset="64">00FF</Bytes>              raw: the bytes from Offset
//   </Table>
//
// A growable table's patch can add rows (a non-growable table's can't):
//
//     <Row Index="72" Add="true" From="7" curve="1" />   the next row; Add is optional
//     <Row Add="true" curve="2" />                       when Index is past the rows
//
// An added row is the next one (Index the table's rows so far, stock and
// added; without Index: appended). It starts as a copy of the row From names
// (stock or added before it; default the table's fallback row, else 0),
// bytes between fields included, and the patch sets the fields it gives. The
// merged file keeps From on the added row. An added row is edited like any
// other (Index); a growable strings table appends strings at the strings'
// count (past Count, in the extension block).
//
// Values are written as in a dumped file (an edited value as the modder wrote
// it). ApplyTablePatch makes the whole file from the stock one and a patch;
// what it gives is read like any dumped file. Strings can't be removed by a
// patch, nor rows. Mod packages' patches are applied one after
// another in load order, so a later one's value wins (launcher/table_patch.h,
// docs/modding.md).

#pragma once

#include "launcher/image_map.h"
#include "launcher/known_builds.h"
#include "launcher/xex_loader.h"

#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher {

struct WrittenFile;

struct TableField {
  std::string name;
  uint32_t offset = 0;   // in the row; a constant: in the table's bytes (see Bytes())
  std::string type;
  uint32_t count = 1;
  bool hex = false;
  uint32_t size = 0;     // ascii and utf16: the text's bytes
  uint32_t address = 0;  // a constant's address

  bool text() const { return type == "ascii" || type == "utf16"; }
  uint32_t Bytes() const;
};

// Bytes of the image a table covers or writes.
struct TableSpan {
  uint32_t address = 0;
  uint32_t size = 0;
};

// Another build's place for a table's bytes and its corrections (see above).
struct TableMove {
  uint32_t offset = 0, size = 0, address = 0;
};
struct TableFix {
  enum class Kind : uint8_t { kPointer, kIdShift };
  Kind kind = Kind::kPointer;
  uint32_t offset = 0;
  int64_t value = 0;  // the pointer's address, or the id's shift
};
// Numbers of `size` bytes, `stride` apart from `offset`, each plus its value
// (wrapping); bytes are size 1.
struct TableDelta {
  uint32_t offset = 0, size = 1, stride = 1;
  std::vector<uint64_t> values;
};
struct TableBuild {
  std::string id;
  std::vector<TableMove> moves;
  std::vector<TableFix> fixes;
  std::vector<TableDelta> deltas;
  size_t expected_deltas = 0;  // the <Build>'s Deltas: in the corrections file
};

struct TableSchema {
  std::string name;
  std::string kind;     // "" (rows, or raw without fields), "strings", "constants"
  uint32_t size = 0;    // raw and strings tables
  uint32_t count = 0;   // rows tables: rows of `stride` bytes
  uint32_t stride = 0;
  bool little_endian = false;
  std::string encoding;  // strings tables: ascii or utf16
  uint32_t align = 1;    // strings tables
  std::vector<std::pair<std::string, uint32_t>> addresses;  // build id -> address
  std::vector<TableBuild> builds;  // the other builds' moves and corrections
  std::vector<TableField> fields;  // a constants table's constants, in order
  std::string key;                 // rows tables: the key field (Key), or empty
  bool gameplay = false;           // hashed into the gameplay fingerprint (Gameplay)
  bool engine = false;             // Source="engine": SBX's data, not the image's
  // Growable tables (Grow="extend", above). A strings table's `count` is its
  // stock strings (Count, needed with Grow).
  bool grow = false;
  uint32_t split = 0;              // Split: the second part's first row (0: none)
  uint32_t fallback = 0;           // Fallback: the row past the rows reads
  bool fallback_past = false;      // Fallback="none": what follows the rows instead

  bool constants() const { return kind == "constants"; }
  bool strings() const { return kind == "strings"; }
  // One of the raw tables tools/derex/image_remainder.py generates for the image
  // bytes no other table names (Unnamed_<address>): never a ptr reference's target.
  bool unnamed() const { return name.rfind("Unnamed_", 0) == 0; }
  bool typed() const { return !fields.empty(); }  // rows or constants
  // The table's bytes as ReadTable and WriteTable see them: a rows table's
  // rows, a raw or strings table's Size; a constants table's constants one
  // after another (each field's offset).
  uint32_t Bytes() const;
  // 0 when the schema has no address for the build. A constants table: its
  // lowest constant's address.
  uint32_t Address(std::string_view build) const;
  const TableBuild* Build(std::string_view build) const;  // null: no corrections
  // Where the table is in the image: one span, or a span per constant.
  std::vector<TableSpan> Spans(std::string_view build) const;
  // The bytes reading a file writes: a rows table's fields, row by row; the
  // whole span otherwise.
  std::vector<TableSpan> WrittenSpans(std::string_view build) const;
};

// The tables' places for ptr values: names an address for the dump, and
// resolves a reference when reading. A strings table needs its strings'
// offsets (StringOffsets) from what is being read.
class TableLinks {
 public:
  void Add(const TableSchema& table, uint32_t address, std::vector<uint32_t> string_offsets = {});
  // A growable table's extension block (after Add): `added` rows from
  // `address`; a strings table's: its added strings at `string_offsets` in
  // the block, `added` the block's bytes.
  void AddExtension(const TableSchema& table, uint32_t address, uint32_t added,
                    std::vector<uint32_t> string_offsets = {});
  // "0", "0x...", "Name", "Name[N]", either with "+K". N may be an added row.
  bool Resolve(const std::string& text, uint32_t& address) const;
  // A reference to `address` when it's inside a table, else 0x hex (0: "0").
  std::string Name(uint32_t address) const;

 private:
  struct Place {
    const TableSchema* table;
    uint32_t address;
    uint32_t size;
    std::vector<uint32_t> strings;
    // The extension block: its address and size, rows (or strings' offsets).
    uint32_t extension = 0, extension_size = 0, added = 0;
    std::vector<uint32_t> added_strings;
  };
  std::vector<Place> places_;
};

// A strings table's strings' offsets: from its bytes in the image (the dump)
// or from its file (as ReadTable lays them out). False with `error` when the
// bytes or the file don't fit the table. A growable strings table's file: its
// stock strings (Count) only.
bool StringOffsets(const TableSchema& table, std::span<const uint8_t> bytes, std::vector<uint32_t>& offsets,
                   std::string& error);
bool StringOffsets(const TableSchema& table, const std::string& text, std::vector<uint32_t>& offsets,
                   std::string& error);

// How many rows (strings) a growable table's file adds past the stock ones (0
// for any other table).
uint32_t AddedRows(const TableSchema& table, const std::string& text);

// The extension block of a growable table's file: its added rows one after
// another (each from a copy of its From row, from `stock`, the table's bytes as
// read, or an added row before it, then its fields), or its added strings laid
// out from 0 (`string_offsets`). False with `error` when a row doesn't read.
bool ReadTableExtension(const TableSchema& table, const std::string& text, std::span<const uint8_t> stock,
                        std::vector<uint8_t>& bytes, std::vector<uint32_t>& string_offsets, std::string& error,
                        const TableLinks* links = nullptr);

// Whether `text` reads as a value of the field `f` (null: a string of a strings
// table) in a file. A ptr's references are only checked for their form and
// that `schema` has the table they name.
bool CheckTableValue(const TableSchema& table, const TableField* f, const std::string& text,
                     const std::vector<TableSchema>& schema, std::string& error);

// The schema text (TABLES.xml); false with `error` on a malformed table.
// `folder`: where its corrections files are (empty: none are read). A build
// whose deltas aren't there (no file) is left out, so the table can't be made
// from that disc; a file that doesn't match the schema is an error.
bool ParseTableSchema(const std::string& text, std::vector<TableSchema>& tables, std::string& error,
                      const std::filesystem::path& folder = {});

// Reads a TABLES.xml file and its corrections files. False with an empty
// `error` when there's no file.
bool ReadTableSchema(const std::filesystem::path& file, std::vector<TableSchema>& tables, std::string& error);

struct TableKeys;

// A table's dumped file: `bytes` are its Bytes() bytes from the image. ptr
// values are named with `links` (none: 0x hex); a row `keys` labels gets its
// label as a comment.
std::string WriteTable(const TableSchema& table, std::string_view build, uint32_t address,
                       std::span<const uint8_t> bytes, const TableLinks* links = nullptr,
                       const TableKeys* keys = nullptr);

// A dumped file's values written over `bytes` (the table's bytes from the
// image). A field a row leaves out keeps the image's value. False with `error`
// when the file doesn't match the schema or a value doesn't read. A reference
// in a ptr value needs `links`.
bool ReadTable(const TableSchema& table, const std::string& text, std::span<uint8_t> bytes, std::string& error,
               const TableLinks* links = nullptr);

// An engine table's stock bytes (Bytes()). False with `error` when SBX doesn't
// define it or its rows aren't the schema's.
bool EngineTableBytes(const TableSchema& table, std::vector<uint8_t>& bytes, std::string& error);

// The image map's bytes at `address` (zeros past a section's stored bytes);
// false when they aren't all in one section.
bool ReadImageBytes(const ImageMap& map, uint32_t address, std::span<uint8_t> out);
bool WriteImageBytes(ImageMap& map, uint32_t address, std::span<const uint8_t> bytes);

// The table's bytes (Bytes()) gathered from its spans in the map, or written
// back to them. An engine table: its stock bytes (reading; writing fails).
bool ReadTableBytes(const TableSchema& table, std::string_view build, const ImageMap& map,
                    std::vector<uint8_t>& bytes);
bool WriteTableBytes(const TableSchema& table, std::string_view build, ImageMap& map,
                     std::span<const uint8_t> bytes);

// SBX's bytes of the table (Bytes()) from an image map in `build`'s layout:
// for SBX's own, its bytes; for another build, its bytes at that build's
// places with the corrections and deltas. False with `error` when the build has no
// counterpart for the table or its bytes aren't in the map.
bool BuildTableBytes(const TableSchema& table, std::string_view build, const ImageMap& map,
                     std::vector<uint8_t>& bytes, std::string& error);

// Links for the dump: every table of the build, strings tables' offsets from
// the map. False with `error` when a strings table doesn't read.
bool LinksFromImage(const std::vector<TableSchema>& schema, std::string_view build, const ImageMap& map,
                    TableLinks& links, std::string& error);

// Each table's file over the map (`texts`: a file's text per table, empty for
// a table with no file). The links come from the files (strings tables laid
// out as written). `changed` gets the bytes each table changed. Per table: an
// error message, or empty when it was read (or had no file).
struct TableLoad {
  std::string error;
  bool loaded = false;
  size_t changed = 0;
};
// Where the growable tables' added rows go: a guest range outside the image
// (the engine's content arena), filled from `address` in schema order, each
// block on 16 bytes. `blocks` gets each table's.
struct TableExtension {
  std::string table;
  uint32_t address = 0;  // the block's guest address
  uint32_t added = 0;    // rows (strings) past the stock ones
  uint32_t stock = 0;    // an engine table's block: its stock rows, before the added ones
  std::vector<uint8_t> bytes;
};
struct TableExtensionArea {
  uint32_t address = 0;
  uint32_t size = 0;
  std::vector<TableExtension> blocks;
};
// Without an area a file with added rows is an error (its table isn't loaded).
// Engine tables are blocks in the area too, read from their file (or their
// stock rows when it has none); without an area they aren't loaded.
std::vector<TableLoad> LoadTables(const std::vector<TableSchema>& schema, std::string_view build,
                                  const std::vector<std::string>& texts, ImageMap& map,
                                  TableExtensionArea* extensions = nullptr);

// Uses the schema set by SetTableSchema (none: nothing is dumped), at the
// addresses it gives for `build` (an image map in that build's layout). The
// files are always SBX's (BuildTableBytes); false with `error` naming the
// tables `build` can't give.
bool DumpTables(const ImageMap& map, std::string_view build, const std::string& folder,
                std::vector<WrittenFile>& out, std::string& error);

// The same, skipping the tables `build` can't give (TablesMissingFrom): for
// the tools and the golden test.
bool DumpAvailableTables(const ImageMap& map, std::string_view build, const std::string& folder,
                         std::vector<WrittenFile>& out, std::string& error);

void SetTableSchema(std::vector<TableSchema> tables);

// Reads <game folder>\TABLES.xml (shipped with the engine) into the schema; no
// file means no tables. False with `error` on a malformed file.
bool LoadTableSchema(const std::filesystem::path& game_folder, std::string& error);

// KEYS.xml (see above): labels for stock ids and the tables whose rows go by
// them.
struct TableKeys {
  struct Rows {
    std::string table;
    uint32_t first = 0, per = 1;
  };
  struct Set {
    std::string name;
    std::map<uint32_t, std::string> labels;
    std::vector<Rows> rows;
  };
  std::vector<Set> sets;

  // A table row's label: "Z33", "RX7 (1)" for the second row of an id with
  // two; empty when it has none.
  std::string RowLabel(std::string_view table, uint32_t row) const;
};
bool ParseTableKeys(const std::string& text, TableKeys& keys, std::string& error);
// False with an empty `error` when there's no file.
bool ReadTableKeys(const std::filesystem::path& file, TableKeys& keys, std::string& error);
// The labels DumpTables writes (LoadTableSchema reads them from the game folder).
void SetTableKeys(TableKeys keys);

// Patches (see above). DiffTable: the patch that turns `stock` (a dumped file)
// into `edited` (the same table's file as a modder edited it; a field or
// constant it leaves out is unchanged), or an empty `patch` when nothing
// changed. False with `error` when `edited` doesn't match the schema or a
// value doesn't read.
bool DiffTable(const TableSchema& table, const std::string& stock, const std::string& edited, std::string& patch,
               std::string& error, const TableKeys* keys = nullptr);
// The whole file: `stock` with the patch's values. False with `error` when
// the patch doesn't fit the table (a row or field it doesn't have, a key no
// stock row has, a string past the end).
bool ApplyTablePatch(const TableSchema& table, const std::string& stock, const std::string& patch,
                     std::string& out, std::string& error, const TableKeys* keys = nullptr);

// sbx --diff-tables <edited folder> --out <folder>: each table file in the
// edited folder compared with the install's stock dump (made again from the
// installed image map, so edits to ASSETS/TABLES/SBX don't count), and the
// patch written to <out>/<Name>.xml for each one that changed. Files that
// aren't a table's are skipped.
struct TableDiffResult {
  std::vector<std::string> written;    // table names
  std::vector<std::string> unchanged;
  std::vector<std::string> skipped;    // file names
};
bool DiffTables(const std::filesystem::path& game_folder, const std::string& content,
                const std::filesystem::path& edited, const std::filesystem::path& out, TableDiffResult& result,
                std::string& error);

// The tables a build's image map can't give (no <Build> for it).
std::vector<std::string> TablesMissingFrom(std::string_view build);

// Dumping again on an installed game (sbx --dump-tables): the tables from the
// installed image map (IMAGE/SBX.image, else the other disc's IMAGE/<PREFIX>.image
// through its builds) with the game folder's TABLES.xml,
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
