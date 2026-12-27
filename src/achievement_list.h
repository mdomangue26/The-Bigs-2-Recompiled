// thebigs2 - the achievement list without the Xbox LIVE ones.

#pragma once

namespace rex::kernel {
class TitleRuntime;
}

namespace tb2 {

// Drops the achievements that need Xbox LIVE and moves their score to others, so the list still
// adds up to 1000 G. Call after the title is loaded (its list is read then) and before it starts.
void AdjustAchievements(rex::kernel::TitleRuntime& title);

}  // namespace tb2
