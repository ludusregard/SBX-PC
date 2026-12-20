// The car lists past their room (see car_entry_lists.h).

#include "game/car_entry_lists.h"

#include "base/log.h"

#include <map>
#include <mutex>
#include <vector>

namespace game::car_entry_lists {

namespace {

std::mutex g_mutex;
std::map<uint32_t, std::vector<uint32_t>> g_extensions;  // by list address: entries from `room` on

guest::u32_be* Count(uint32_t list, uint32_t room) { return guest::At<guest::u32_be>(list + 4 * room); }

}  // namespace

uint32_t Entry(uint32_t list, uint32_t room, uint32_t index) {
  if (index < room || int32_t(index) < 0) {
    return *guest::Element<guest::u32_be>(list, index);  // the table (before it too, as the original reads)
  }
  std::lock_guard lock(g_mutex);
  const auto found = g_extensions.find(list);
  if (found == g_extensions.end() || index - room >= found->second.size()) {
    return 0;
  }
  return found->second[index - room];
}

void Append(uint32_t list, uint32_t room, uint32_t entry) {
  guest::u32_be* count = Count(list, room);
  const uint32_t n = *count;
  *count = n + 1;
  if (n < room) {
    *guest::Element<guest::u32_be>(list, n) = entry;
    return;
  }
  std::lock_guard lock(g_mutex);
  std::vector<uint32_t>& extension = g_extensions[list];
  extension.resize(n - room);
  extension.push_back(entry);
  if (n == room) {
    SBX_LOG_INFO("cars: a car list at {:08X} is past its {} entries; the rest go in its extension", list, room);
  }
}

uint32_t Pop(uint32_t list, uint32_t room) {
  guest::u32_be* count = Count(list, room);
  const uint32_t n = uint32_t(*count) - 1;
  *count = n;
  if (n < room) {
    return *guest::Element<guest::u32_be>(list, n);
  }
  std::lock_guard lock(g_mutex);
  std::vector<uint32_t>& extension = g_extensions[list];
  const uint32_t entry = n - room < extension.size() ? extension[n - room] : 0;
  extension.resize(n - room);
  return entry;
}

}  // namespace game::car_entry_lists
