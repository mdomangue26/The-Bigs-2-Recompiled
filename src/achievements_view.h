// thebigs2 - achievements in the game's look: the settings menu's "Achievements" tab (all of them,
// with what is unlocked) and the pop-up when one unlocks. The SDK keeps the list and the unlocks.

#pragma once

#include <string>
#include <vector>

#include <rex/title.h>

namespace rex::ui {
class IUISystem;
}

namespace tb2 {

class AchievementsView {
 public:
  // Draws the list into the current ImGui window (the menu's row area, `width` wide, scale 1 at
  // 720p). *help gets the focused achievement's text.
  void Draw(float scale, float width, std::string* help);

  // Reads the list again and focuses its first row (when the tab is picked).
  void FocusTop() { focus_top_ = true; }

 private:
  std::vector<rex::Achievement> list_;
  bool focus_top_ = true;
  unsigned focused_row_ = 0;  // last frame's focused row (ImGuiID)
};

// From the app's OnInit: draws the unlock pop-up ourselves, sized to the screen (the SDK's is a
// fixed 320x70 pixels, tiny on a 4K television).
void InitAchievementToast(rex::ui::IUISystem& ui);

}  // namespace tb2
