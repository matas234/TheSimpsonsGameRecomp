#pragma once

#include <cstdint>
#include <string_view>

namespace rex::kernel::xboxkrnl {

// Counts the game's file opens, reads and writes. While a level loads or
// streams it keeps changing; tests wait for it to stay still before they capture.
uint64_t FileActivityCount();

// Returns whether a file's activity counts (a game can leave out its music
// streams, which never stop). Null counts everything.
using FileActivityFilter = bool (*)(std::string_view path);
void SetFileActivityFilter(FileActivityFilter counts);

}  // namespace rex::kernel::xboxkrnl
