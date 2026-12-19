// SBX PC's version and the data schemas this engine reads. The launcher reads
// them through --engine-info to refuse a game folder the engine can't run.
// set_build_number.py keeps kVersion in step with the window title.

#pragma once

namespace sbx {

inline constexpr char kName[] = "SBX PC";
inline constexpr char kVersion[] = "0.7.0";
// The content layout (ASSETS, PATCH_DATA, ADDON_DATA, the per-source names).
inline constexpr int kContentSchema = 1;
// The tables the launcher dumps from the executable (ASSETS/TABLES).
inline constexpr int kTableSchema = 1;

}  // namespace sbx
