// thebigs2 - the achievement list without the Xbox LIVE ones (see achievement_list.h).

#include "achievement_list.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/xam/achievement_manager.h>

namespace tb2 {
namespace {

// Ranked Xbox LIVE matches: "10 Times the Fun" (20 G) and "Cross-Continental Success" (10 G). The
// servers are gone, so nobody can earn them. An unlock call for a missing ID is ignored.
constexpr uint32_t kRemoved[] = {17, 19};

// Their 30 G, 5 each to six of the 10 G achievements.
struct Score {
  uint32_t id;
  uint32_t gamerscore;
};
constexpr Score kScores[] = {
    {34, 15},  // Take that Blimp Down
    {35, 15},  // Slay the Giant Brute
    {36, 15},  // Apocalyptic Success
    {37, 15},  // Happy New Years
    {38, 15},  // Can't Intimidate Me!
    {44, 15},  // Against the Odds
};

}  // namespace

void AdjustAchievements(rex::kernel::TitleRuntime& title) {
  rex::xam::IAchievementManager& manager = title.GetAchievementManager();
  std::vector<rex::Achievement> list = manager.ListAchievements();
  std::erase_if(list, [](const rex::Achievement& a) {
    return std::ranges::find(kRemoved, a.id) != std::end(kRemoved);
  });
  uint32_t total = 0;
  for (rex::Achievement& a : list) {
    const auto score = std::ranges::find(kScores, a.id, &Score::id);
    if (score != std::end(kScores)) a.gamerscore = score->gamerscore;
    total += a.gamerscore;
  }
  REXLOG_INFO("Achievements: {} without the Xbox LIVE ones, {} G", list.size(), total);
  manager.ReplaceAchievements(std::move(list));
}

}  // namespace tb2
