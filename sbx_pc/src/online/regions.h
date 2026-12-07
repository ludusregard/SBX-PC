// The gamercard region codes (XPROFILE_GAMERCARD_REGION) the game's
// region-to-flag switch knows (sub_8225D9E0); any other code shows no flag.
// The online_region list in F4.

#pragma once

#include <array>
#include <cstdint>

namespace sbx::online {

struct Region {
  int32_t code;      // gamercard region
  int32_t flag;      // flag index from sub_8225D9E0, 0 none
  const char* name;
};

inline constexpr std::array<Region, 26> kRegions = {{
    {0, 0, "None"},
    {5, 7, "Austria"},
    {6, 6, "Australia"},
    {8, 8, "Belgium"},
    {16, 9, "Canada"},
    {18, 23, "Switzerland"},
    {20, 25, "China"},
    {24, 13, "Germany"},
    {25, 10, "Denmark"},
    {31, 21, "Spain"},
    {32, 11, "Finland"},
    {34, 12, "France"},
    {35, 14, "United Kingdom"},
    {39, 3, "Hong Kong"},
    {44, 15, "Ireland"},
    {50, 16, "Italy"},
    {53, 1, "Japan"},
    {56, 2, "Korea"},
    {71, 17, "Mexico"},
    {74, 18, "Netherlands"},
    {75, 20, "Norway"},
    {76, 19, "New Zealand"},
    {90, 22, "Sweden"},
    {91, 4, "Singapore"},
    {101, 5, "Taiwan"},
    {103, 24, "United States"},
}};

}  // namespace sbx::online
