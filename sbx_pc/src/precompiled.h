// The precompiled header (CMakeLists.txt, SBX_PCH): standard headers most
// sources include, directly or through base/log.h, base/settings.h and the
// SDK headers under guest.h. Standard headers only, so it changes nothing a
// source sees (no platform or SDK headers, no macros of ours). check.py
// builds without it (each source includes what it uses), or with it
// (--pch).

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
