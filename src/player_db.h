// thebigs2 - the game's player database (data/database/players.bcd) for the
// settings menu's "Edit Player" tab (player_editor.cpp).
//
// players.bcd (big-endian): u8 version 2, u16 record size 214, u32 record
// count, then the 214-byte records; some are separated by runs of zero bytes,
// so they are found by scanning. Record fields:
//   +0x00 u16 id (twice), +0x04 jersey, +0x05 first name[16], +0x15 last
//   name[16], +0x25 position (0 P, 1 C, 2 1B, 3 2B, 4 3B, 5 SS, 6 LF, 7 CF,
//   8 RF), +0x27 bats (0 L, 1 R, 2 S), +0x28 throws, +0x2C..2F pitch types
//   (kPitchNames), +0x8B special ability (N = boost_N of
//   data/datafile/boosts.txt, 0 none), +0x94..98 power, contact, arm, glove,
//   speed, +0x99..9C the four pitch ratings (ratings 1-6, 6 = legendary).
// The game reads the file once at startup into its own player objects
// (216 bytes, vtables 0x82023B70 / 0x82023B68, then the id twice): pitch
// types at +56, ability at +78, and the nine ratings as 3-bit fields from bit
// 800 (MSB first). Save writes the file and those objects, so edits apply
// without a restart.
//
// teams.bcd: u8, u16 record size (476), u32 count, records: u32 id, u32,
// city[32], nickname[32] ('^' marks). rosters.bcd: u8, u16, u16 count, then
// 1304-byte records: u32 team id, u32 player ids (roster and lineups).

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tb2::players {

inline constexpr int kRatingCount = 5;  // power, contact, arm, glove, speed
inline constexpr int kPitchSlots = 4;
inline constexpr int kMaxRating = 6;
inline constexpr const char* kRatingNames[kRatingCount] = {"Power", "Contact", "Arm", "Glove",
                                                           "Speed"};
inline constexpr const char* kPitchNames[] = {
    "None",   "Fastball", "Curveball", "Changeup", "Slider",   "Sinker",   "Knuckleball",
    "2-Seam", "Cutter",   "Splitter",  "Gyroball", "Fuego",    "Screwball"};
inline constexpr int kPitchTypeCount = int(std::size(kPitchNames));
inline constexpr const char* kPositionNames[] = {"P", "C", "1B", "2B", "3B", "SS", "LF", "CF", "RF"};

// What the editor changes of a player.
struct Stats {
  std::array<uint8_t, kRatingCount> rating{};
  std::array<uint8_t, kPitchSlots> pitch_type{};
  std::array<uint8_t, kPitchSlots> pitch_rating{};
  uint8_t ability = 0;
  bool operator==(const Stats&) const = default;
};

struct Player {
  uint16_t id = 0;
  std::string first, last;
  uint32_t offset = 0;  // of its record in players.bcd
  uint8_t jersey = 0, position = 0, bats = 0, throws = 0;
  std::string Name() const { return first.empty() ? last : first + " " + last; }
  const char* Position() const {
    return position < std::size(kPositionNames) ? kPositionNames[position] : "?";
  }
};

struct Team {
  std::string name;
  std::vector<int> players;  // indices into Database::players(), roster order
};

class Database {
 public:
  // Reads the game's files under game_root. False (and *error) if players.bcd
  // can't be used; teams and ability names are optional.
  bool Load(const std::filesystem::path& game_root, std::string* error);
  bool loaded() const { return !players_.empty(); }

  const std::vector<Player>& players() const { return players_; }
  // The teams with a roster, then "Other players" (on none).
  const std::vector<Team>& teams() const { return teams_; }
  // Description of an ability code (the game's text), "None" for 0.
  std::string AbilityName(int code) const;
  int ability_count() const { return int(ability_names_.size()); }

  Stats Saved(int player) const { return Read(saved_, player); }
  Stats Original(int player) const { return Read(original_, player); }

  // Writes the changed players into players.bcd (the first time keeping the
  // game's file as players.bcd.orig) and into the running game. Returns a
  // message for the menu; false if the file couldn't be written.
  bool Save(const std::vector<std::pair<int, Stats>>& changes, std::string* message);

 private:
  Stats Read(const std::vector<uint8_t>& file, int player) const;
  void Write(std::vector<uint8_t>& file, int player, const Stats& stats) const;
  // Patches the game's player objects; the number updated.
  int ApplyToGame(const std::vector<std::pair<int, Stats>>& changes);

  std::filesystem::path path_;
  std::vector<uint8_t> saved_;     // players.bcd as on disk
  std::vector<uint8_t> original_;  // the game's own (players.bcd.orig, or as loaded)
  std::vector<Player> players_;
  std::vector<Team> teams_;
  std::vector<std::string> ability_names_;  // [code]
};

}  // namespace tb2::players
