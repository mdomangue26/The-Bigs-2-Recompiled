// thebigs2 - the game's player database (see player_db.h).

#include "player_db.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <system_error>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>

#include "app_services.h"

namespace tb2::players {
namespace {

namespace fs = std::filesystem;

constexpr uint32_t kRecordSize = 214;
constexpr uint32_t kHeaderSize = 7;
// Record offsets.
constexpr uint32_t kFirstName = 0x05, kLastName = 0x15, kNameSize = 16;
constexpr uint32_t kJersey = 0x04, kPosition = 0x25, kBats = 0x27, kThrows = 0x28;
constexpr uint32_t kPitchType = 0x2C, kAbility = 0x8B, kRating = 0x94, kPitchRating = 0x99;
// The game's player objects.
constexpr uint32_t kObjectVtable1 = 0x82023B70, kObjectVtable2 = 0x82023B68;
constexpr uint32_t kObjectSize = 216;
constexpr uint32_t kObjectPitchType = 56, kObjectAbility = 78, kObjectRatingBit = 800;

uint32_t BE16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t BE32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
uint32_t LE32(const uint8_t* p) {
  return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0];
}

std::vector<uint8_t> ReadFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

std::string FixedString(const uint8_t* p, size_t size) {
  std::string s(reinterpret_cast<const char*>(p), strnlen(reinterpret_cast<const char*>(p), size));
  std::erase(s, '^');  // the game's marks in team names
  while (!s.empty() && s.back() == ' ') s.pop_back();
  while (!s.empty() && s.front() == ' ') s.erase(s.begin());
  return s;
}

// Record offsets in players.bcd, or empty if it isn't one.
std::vector<uint32_t> FindRecords(const std::vector<uint8_t>& d) {
  if (d.size() < kHeaderSize + kRecordSize || d[0] != 2 || BE16(&d[1]) != kRecordSize) return {};
  const uint32_t count = BE32(&d[3]);
  std::vector<uint32_t> out;
  auto id_pair = [&](size_t t) {
    return t + 4 <= d.size() && d[t] == d[t + 2] && d[t + 1] == d[t + 3];
  };
  size_t s = kHeaderSize;
  while (s + kRecordSize <= d.size()) {
    if (std::any_of(d.begin() + s, d.begin() + s + kRecordSize, [](uint8_t b) { return b != 0; })) {
      out.push_back(uint32_t(s));
      s += kRecordSize;
      continue;
    }
    // A run of zeros: the next record starts at its id (whose high byte may be 0).
    size_t n = s;
    while (n < d.size() && !d[n]) ++n;
    if (n >= d.size()) break;
    const size_t t = id_pair(n - 1) ? n - 1 : n;
    if (!id_pair(t)) return {};
    s = t;
  }
  if (out.size() != count) return {};
  return out;
}

// globstr.bcs (little-endian): u32 count, u32 ids[count], u32 offsets[count]
// (from the file start) of NUL-terminated strings.
std::map<uint32_t, std::string> ReadStrings(const fs::path& path) {
  std::map<uint32_t, std::string> out;
  const std::vector<uint8_t> d = ReadFile(path);
  if (d.size() < 4) return out;
  const uint32_t count = LE32(d.data());
  if (d.size() < 4 + size_t(count) * 8) return out;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t id = LE32(&d[4 + i * 4]), at = LE32(&d[4 + (count + i) * 4]);
    if (at >= d.size()) continue;
    const char* s = reinterpret_cast<const char*>(&d[at]);
    out[id] = std::string(s, strnlen(s, d.size() - at));
  }
  return out;
}

// boost_N -> its description string id (data/datafile/boosts.txt).
std::map<int, uint32_t> ReadBoosts(const fs::path& path) {
  std::map<int, uint32_t> out;
  std::ifstream in(path, std::ios::binary);
  if (!in) return out;
  const std::string text(std::istreambuf_iterator<char>(in), {});
  static const std::regex block(R"(tBoostDescription\s+boost_(\d+)\s*\{([^}]*)\})");
  static const std::regex string_id(R"(mDescriptionStringID\s*=\s*(\d+))");
  for (auto it = std::sregex_iterator(text.begin(), text.end(), block); it != std::sregex_iterator();
       ++it) {
    const std::string body = (*it)[2];
    std::smatch m;
    if (std::regex_search(body, m, string_id)) out[std::stoi((*it)[1])] = uint32_t(std::stoul(m[1]));
  }
  return out;
}

// The 3-bit ratings in a game object, MSB first from bit `bit`.
void SetBits(uint8_t* object, uint32_t bit, uint32_t width, uint32_t value) {
  for (uint32_t i = 0; i < width; ++i, ++bit) {
    const uint8_t mask = uint8_t(0x80 >> (bit % 8));
    if (value >> (width - 1 - i) & 1) object[bit / 8] |= mask;
    else object[bit / 8] &= uint8_t(~mask);
  }
}

}  // namespace

bool Database::Load(const fs::path& game_root, std::string* error) {
  const fs::path dir = game_root / "data" / "database";
  path_ = dir / "players.bcd";
  saved_ = ReadFile(path_);
  const std::vector<uint32_t> records = FindRecords(saved_);
  if (records.empty()) {
    *error = saved_.empty() ? "Can't read " + path_.string() + "."
                            : path_.string() + " isn't a players file this editor knows.";
    // Nothing usable: leave no half-loaded database behind (players_ indexes
    // into saved_, so the two must go together).
    saved_.clear();
    original_.clear();
    players_.clear();
    teams_.clear();
    return false;
  }
  original_ = ReadFile(fs::path(path_).concat(".orig"));
  if (original_.size() != saved_.size() || FindRecords(original_) != records) original_ = saved_;

  players_.clear();
  std::map<uint32_t, int> by_id;
  for (uint32_t at : records) {
    Player p;
    p.id = uint16_t(BE16(&saved_[at]));
    p.first = FixedString(&saved_[at + kFirstName], kNameSize);
    p.last = FixedString(&saved_[at + kLastName], kNameSize);
    if (p.first.empty() && p.last.empty()) continue;  // the empty create-a-player slots
    p.offset = at;
    p.jersey = saved_[at + kJersey];
    p.position = saved_[at + kPosition];
    p.bats = saved_[at + kBats];
    p.throws = saved_[at + kThrows];
    by_id[p.id] = int(players_.size());
    players_.push_back(std::move(p));
  }

  // Teams: names from teams.bcd, players from rosters.bcd.
  teams_.clear();
  std::map<uint32_t, std::string> team_names;
  if (const auto t = ReadFile(dir / "teams.bcd"); t.size() >= 7) {
    const uint32_t size = BE16(&t[1]), count = BE32(&t[3]);
    for (uint32_t i = 0; i < count && size >= 0x48 && 7 + (i + 1) * size <= t.size(); ++i) {
      const uint8_t* r = &t[7 + i * size];
      const std::string city = FixedString(r + 8, 32), nick = FixedString(r + 0x28, 32);
      team_names[BE32(r)] = city.empty() ? nick : nick.empty() ? city : city + " " + nick;
    }
  }
  std::set<int> on_team;
  std::map<std::string, int> name_uses;
  if (const auto r = ReadFile(dir / "rosters.bcd"); r.size() >= 5) {
    constexpr uint32_t kRosterSize = 1304;
    const uint32_t count = BE16(&r[3]);
    for (uint32_t i = 0; i < count && 5 + (i + 1) * kRosterSize <= r.size(); ++i) {
      const uint8_t* rec = &r[5 + i * kRosterSize];
      const auto name = team_names.find(BE32(rec));
      if (name == team_names.end() || name->second.empty() || name->second.starts_with("Placeholder"))
        continue;
      Team team;
      team.name = name->second;
      for (uint32_t o = 4; o + 4 <= kRosterSize; o += 4) {
        const auto p = by_id.find(BE32(rec + o));
        if (p != by_id.end() &&
            std::find(team.players.begin(), team.players.end(), p->second) == team.players.end())
          team.players.push_back(p->second);
      }
      if (team.players.empty()) continue;
      if (int uses = ++name_uses[team.name]; uses > 1) team.name += " (" + std::to_string(uses) + ")";
      on_team.insert(team.players.begin(), team.players.end());
      teams_.push_back(std::move(team));
    }
  }
  Team others{"Other players", {}};
  for (int i = 0; i < int(players_.size()); ++i)
    if (!on_team.count(i)) others.players.push_back(i);
  if (!others.players.empty()) teams_.push_back(std::move(others));
  // A roster reads pitchers first, then by position, then by name.
  for (Team& team : teams_)
    std::stable_sort(team.players.begin(), team.players.end(), [this](int a, int b) {
      const Player &pa = players_[a], &pb = players_[b];
      return std::tie(pa.position, pa.last, pa.first) < std::tie(pb.position, pb.last, pb.first);
    });

  // Ability names: the game's own descriptions.
  ability_names_.assign(1, "None");
  const auto strings = ReadStrings(game_root / "data" / "frontend" / "globstr.bcs");
  const auto boosts = ReadBoosts(game_root / "data" / "datafile" / "boosts.txt");
  const int last = boosts.empty() ? 0 : boosts.rbegin()->first;
  for (int code = 1; code <= last; ++code) {
    const auto b = boosts.find(code);
    const auto s = b == boosts.end() ? strings.end() : strings.find(b->second);
    ability_names_.push_back(s != strings.end() ? s->second : "Ability " + std::to_string(code));
  }
  REXLOG_INFO("Player editor: {} players, {} teams, {} abilities from {}", players_.size(),
              teams_.size(), ability_names_.size() - 1, path_.string());
  return true;
}

std::string Database::AbilityName(int code) const {
  if (code >= 0 && code < int(ability_names_.size())) return ability_names_[code];
  return "Ability " + std::to_string(code);
}

Stats Database::Read(const std::vector<uint8_t>& file, int player) const {
  const uint8_t* r = &file[players_[player].offset];
  Stats s;
  std::memcpy(s.rating.data(), r + kRating, kRatingCount);
  std::memcpy(s.pitch_type.data(), r + kPitchType, kPitchSlots);
  std::memcpy(s.pitch_rating.data(), r + kPitchRating, kPitchSlots);
  s.ability = r[kAbility];
  return s;
}

void Database::Write(std::vector<uint8_t>& file, int player, const Stats& s) const {
  uint8_t* r = &file[players_[player].offset];
  std::memcpy(r + kRating, s.rating.data(), kRatingCount);
  std::memcpy(r + kPitchType, s.pitch_type.data(), kPitchSlots);
  std::memcpy(r + kPitchRating, s.pitch_rating.data(), kPitchSlots);
  r[kAbility] = s.ability;
}

bool Database::Save(const std::vector<std::pair<int, Stats>>& changes, std::string* message) {
  std::vector<uint8_t> file = saved_;
  for (const auto& [player, stats] : changes) Write(file, player, stats);
  std::error_code ec;
  const fs::path backup = fs::path(path_).concat(".orig");
  if (!fs::exists(backup, ec)) fs::copy_file(path_, backup, ec);  // the game's own file, once
  const fs::path temp = fs::path(path_).concat(".new");
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    if (!out) {
      *message = "Couldn't write " + temp.string() + " (read-only folder?). Players not saved.";
      fs::remove(temp, ec);
      return false;
    }
  }
  fs::rename(temp, path_, ec);
  if (ec) {
    *message = "Couldn't replace " + path_.string() + ": " + ec.message() + ". Players not saved.";
    fs::remove(temp, ec);
    return false;
  }
  saved_ = std::move(file);
  const int live = ApplyToGame(changes);
  for (const auto& [player, stats] : changes)
    REXLOG_INFO("Player editor: saved {} (id {})", players_[player].Name(), players_[player].id);
  *message = "Players saved to " + path_.string() + ".";
  if (live < int(changes.size())) *message += " They apply after a restart.";
  return true;
}

int Database::ApplyToGame(const std::vector<std::pair<int, Stats>>& changes) {
  rex::kernel::TitleRuntime* title = Title();
  if (!title || changes.empty()) return 0;
  rex::kernel::GuestMemory& memory = title->GetGuestMemory();
  std::map<uint32_t, int> wanted;  // id -> index into changes
  for (int i = 0; i < int(changes.size()); ++i) wanted[players_[changes[i].first].id] = i;
  // The objects are found by their vtables and id (one pass over guest memory,
  // about 0.3 s; the overlap catches objects across a 64 KB step). Every copy
  // is updated.
  std::set<uint32_t> updated;
  int objects = 0;
  constexpr uint32_t kStep = 0x10000;
  for (uint64_t base = 0x10000; base < 0xFFFF0000ull; base += kStep) {
    auto span = memory.GetWritableSpan(uint32_t(base), kStep + kObjectSize);
    if (!span) span = memory.GetWritableSpan(uint32_t(base), kStep);
    if (!span) continue;
    uint8_t* p = reinterpret_cast<uint8_t*>(span->data());
    const size_t size = span->size();
    for (size_t i = 0; i < kStep && i + kObjectSize <= size; i += 4) {
      if (p[i] != 0x82 || BE32(p + i) != kObjectVtable1 || BE32(p + i + 4) != kObjectVtable2) continue;
      uint8_t* object = p + i;
      const uint32_t id = BE16(object + 8);
      if (BE16(object + 10) != id) continue;
      const auto it = wanted.find(id);
      if (it == wanted.end()) continue;
      const Stats& s = changes[it->second].second;
      std::memcpy(object + kObjectPitchType, s.pitch_type.data(), kPitchSlots);
      object[kObjectAbility] = s.ability;
      for (int k = 0; k < kRatingCount; ++k) SetBits(object, kObjectRatingBit + 3 * k, 3, s.rating[k]);
      for (int k = 0; k < kPitchSlots; ++k)
        SetBits(object, kObjectRatingBit + 3 * (kRatingCount + k), 3, s.pitch_rating[k]);
      updated.insert(id);
      ++objects;
    }
  }
  REXLOG_INFO("Player editor: {} of {} players updated in the running game ({} objects)",
              updated.size(), changes.size(), objects);
  return int(updated.size());
}

}  // namespace tb2::players
