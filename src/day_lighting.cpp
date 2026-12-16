// thebigs2 - day lighting (day_lighting.h).
//
// The last step of the game's picture, before the HUD, is colour correction through two
// 32x32x32 lookup tables, one for the ballpark and one for the players. Each park has its own
// file, data/models/stadiums/<park>/ccc_<park>.tex, and ccc_<park>_n.tex for night games. The
// tables hold output colours, so changing every entry in place changes the finished picture the
// same way, wherever an entry sits (they are tiled). That is what takes the orange out of day
// games: the cast itself is baked into the parks' lighting.
//
// The file: +0 magic 0x01020304, +12 the number of tables (2), from +0x18 20 bytes per table
// {name, size, data, 4, 1} (offsets from the file's start), the names ("ccc_bos_stadium.bct",
// "ccc_bos_players.bct") at +0x40, then the data: the unpacked size and a zlib stream. The
// header is little endian on the disc, but the loader has swapped it to big endian by the time
// the tables are unpacked. Unpacked: a 48-byte header, then A R G B bytes.
//
// The ballpark's table is the same in most parks' day and night files, so the name decides. The
// names are only looked up for the first table; it is unpacked right before the second one and
// leaves that one's address. Applies when a park is loaded, so a change shows from the next match on.

#include "day_lighting.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string_view>

#include <rex/logging/log_category.h>

#include "game_settings.h"
#include "guest_memory.h"

namespace {

constexpr uint32_t kFirstTable = 0x68;  // where the first table's data starts in the file
constexpr uint32_t kNames = 0x40;
constexpr uint32_t kHeader = 48;
constexpr uint32_t kEntries = 32 * 32 * 32;
constexpr uint32_t kTableSize = kHeader + kEntries * 4;

uint32_t LoadBE32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// "ccc_bos_stadium.bct" -> a park in daylight? The parks without a day / night choice that are
// indoors or night scenes keep their look.
bool IsDayPark(std::string_view name) {
  constexpr std::string_view kStart = "ccc_", kEnd = "_stadium.bct";
  if (!name.starts_with(kStart) || !name.ends_with(kEnd) ||
      name.size() <= kStart.size() + kEnd.size())
    return false;
  const std::string_view park =
      name.substr(kStart.size(), name.size() - kStart.size() - kEnd.size());
  if (park.ends_with("_n")) return false;
  constexpr std::string_view kNotDaylight[] = {"emp", "las", "tmg", "tok", "ts", "tsc"};
  return std::find(std::begin(kNotDaylight), std::end(kNotDaylight), park) ==
         std::end(kNotDaylight);
}

struct Grade {
  float gain[3];   // white balance: the sun less red, the shadows bluer
  float gamma;     // below 1 = brighter midtones
  float less_yellow;  // how far colours with little blue (sunlit dirt, grass, stands) go to grey
};
// Tuned against day games in Safeco Field and Fenway Park. The players less, for their skin.
constexpr Grade kStadium = {{0.92f, 1.0f, 1.13f}, 0.77f, 0.62f};
constexpr Grade kPlayers = {{0.98f, 1.0f, 1.05f}, 0.88f, 0.15f};

void Apply(const Grade& grade, uint8_t* argb) {
  std::array<float, 256> curve;
  for (size_t i = 0; i < curve.size(); ++i) curve[i] = std::pow(float(i) / 255.0f, grade.gamma);
  for (uint32_t i = 0; i < kEntries; ++i, argb += 4) {
    float c[3];
    for (int k = 0; k < 3; ++k) c[k] = curve[argb[1 + k]] * grade.gain[k];
    const float luma = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    const float yellow = std::clamp((std::min(c[0], c[1]) - c[2]) / (luma + 0.001f), 0.0f, 1.0f);
    const float saturation = 1.0f - grade.less_yellow * yellow;
    for (int k = 0; k < 3; ++k) {
      const float v = std::clamp(luma + (c[k] - luma) * saturation, 0.0f, 1.0f);
      argb[1 + k] = uint8_t(v * 255.0f + 0.5f);
    }
  }
}

}  // namespace

namespace tb2 {

void RegradeDayLighting(uint8_t* base, uint32_t source, uint32_t source_size, uint32_t buffer) {
  // The players' table expected next, 0 = none.
  static std::atomic<uint32_t> players_table{0};
  if (!buffer || source < kFirstTable || source_size < 8 || source == buffer) return;
  if (LoadBE32(GuestPtr(base, source)) != kTableSize) return;
  // A 32x32x32 texture: other textures unpack to the same size.
  constexpr uint8_t kTexture[] = {5, 1, 1, 2, 4, 0, 0, 0x20, 0, 0x22, 1, 0x20};
  uint8_t* table = GuestPtr(base, buffer);
  if (std::memcmp(table, kTexture, sizeof(kTexture)) != 0) return;

  if (source == players_table.exchange(0)) {
    Apply(kPlayers, table + kHeader);
    return;
  }
  const uint8_t* file = GuestPtr(base, source - kFirstTable);
  if (LoadBE32(file) != 0x01020304 || LoadBE32(file + 12) != 2 ||
      LoadBE32(file + 0x20) != kFirstTable)
    return;
  const char* text = reinterpret_cast<const char*>(file + kNames);
  const std::string_view name(text, strnlen(text, kFirstTable - kNames));
  if (!IsDayPark(name) || Settings().day_lighting.Get() != "daylight") return;
  Apply(kStadium, table + kHeader);
  players_table = source - kFirstTable + LoadBE32(file + 0x34);
  REXLOG_INFO("[render] day lighting: {} regraded", name);
}

}  // namespace tb2
