// thebigs2 - the settings menu's "Edit Player" tab: players by team or
// all A to Z; a player's ratings (power, contact, arm, glove, speed), special
// ability and four pitches with their ratings. Save writes players.bcd in the
// game folder and updates the running game (player_db.h).

#pragma once

#include <map>
#include <string>
#include <vector>

#include "player_db.h"

namespace tb2 {

class PlayerEditor {
 public:
  // Draws the tab's rows into the current ImGui window (the menu's row area,
  // `width` wide, scale 1 at 720p). *help gets what the focused row does.
  void Draw(float scale, float width, std::string* help);

  bool Changed() const { return !pending_.empty(); }
  // Saves the changed players; *message says how it went.
  bool Save(std::string* message);
  // B / Escape: from a player back to the list (true), or nothing to do in
  // the list (false: the menu closes).
  bool Back();
  bool editing() const { return player_ >= 0; }
  // Focuses the first row (when the tab is picked).
  void FocusTop() { focus_key_ = player_ >= 0 ? "rating0" : "show"; }

 private:
  players::Stats Current(int player) const;
  void Set(int player, const players::Stats& stats);

  players::Database db_;
  bool tried_load_ = false;
  std::string load_error_;
  std::vector<int> alphabetical_;           // player indices by last, first name
  std::map<int, players::Stats> pending_;   // unsaved edits
  bool by_team_ = true;
  int team_ = 0;
  int player_ = -1;          // the player being edited, -1: the list
  std::string focus_key_;    // a row to focus in the next frame
  unsigned focused_row_ = 0; // last frame's focused row (ImGuiID)
};

}  // namespace tb2
