// thebigs2 - the settings menu's "Edit Player" tab (see player_editor.h).

#include "player_editor.h"

#include <algorithm>
#include <string_view>
#include <tuple>

#include <imgui.h>

#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>

#include "app_services.h"
#include "settings.h"
#include "ui_theme.h"

namespace tb2 {
namespace {

namespace th = theme;
using players::Stats;

constexpr const char* kApplies =
    " Saved changes apply from the next game (a game in progress keeps the old ones).";

// What one row of the tab reported this frame.
struct RowEvent {
  bool pressed = false;  // A / Enter / click
  int step = 0;          // left / right on a choice row (or a click on its arrows)
  bool focused = false;
  ImVec2 min, max;
};

// The value of a rating row: stars, or LEGENDARY as on the game's at-bat card.
void DrawRating(ImDrawList* dl, float right_x, float center_y, int value, float s) {
  if (value >= players::kMaxRating) {
    const char* text = "LEGENDARY";
    const ImVec2 size = th::TextSize(th::Face::kDisplay, 22 * s, text);
    const ImVec2 min(right_x - size.x - 12 * s, center_y - size.y * 0.5f - 2 * s);
    dl->AddRectFilled(min, ImVec2(right_x, center_y + size.y * 0.5f + 2 * s), th::kNavy, 3 * s);
    th::DrawLabel(dl, th::Face::kDisplay, 22 * s, ImVec2(min.x + 6 * s, min.y + 2 * s), th::kGold, text);
  } else if (value > 0) {
    th::DrawStars(dl, right_x, center_y, value, 22 * s, th::kInk);
  } else {
    th::DrawLabel(dl, th::Face::kText, 25 * s,
                  ImVec2(right_x, center_y - th::TextSize(th::Face::kText, 25 * s, "-").y * 0.5f), th::kInk,
                  "-", 1.0f);
  }
}

// Text at the right of a row, smaller if it doesn't fit in max_width.
void DrawValue(ImDrawList* dl, float right_x, float center_y, std::string_view text, float px,
               float max_width) {
  ImVec2 size = th::TextSize(th::Face::kText, px, text);
  if (size.x > max_width) {
    px *= max_width / size.x;
    size = th::TextSize(th::Face::kText, px, text);
  }
  th::DrawLabel(dl, th::Face::kText, px, ImVec2(right_x, center_y - size.y * 0.5f), th::kInk, text, 1.0f);
}

std::string ListName(const players::Player& p, bool last_first) {
  if (!last_first || p.first.empty()) return th::Upper(p.Name());
  return th::Upper(p.last + ", " + p.first);
}

}  // namespace

players::Stats PlayerEditor::Current(int player) const {
  const auto it = pending_.find(player);
  return it != pending_.end() ? it->second : db_.Saved(player);
}

void PlayerEditor::Set(int player, const Stats& stats) {
  if (stats == db_.Saved(player)) pending_.erase(player);
  else pending_[player] = stats;
}

bool PlayerEditor::Save(std::string* message) {
  if (pending_.empty()) return true;
  const std::vector<std::pair<int, Stats>> changes(pending_.begin(), pending_.end());
  if (!db_.Save(changes, message)) return false;
  pending_.clear();
  return true;
}

bool PlayerEditor::Back() {
  if (player_ < 0) return false;
  focus_key_ = "p" + std::to_string(player_);
  player_ = -1;
  return true;
}

void PlayerEditor::Draw(float s, float w, std::string* help) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (!tried_load_) {
    tried_load_ = true;
    rex::kernel::TitleRuntime* title = Title();
    if (!title) {
      load_error_ = "The game isn't running yet.";
    } else if (db_.Load(title->GetTitlePaths().game_root.Get(), &load_error_)) {
      for (int i = 0; i < int(db_.players().size()); ++i) alphabetical_.push_back(i);
      std::sort(alphabetical_.begin(), alphabetical_.end(), [this](int a, int b) {
        const players::Player &pa = db_.players()[a], &pb = db_.players()[b];
        return std::tie(pa.last, pa.first) < std::tie(pb.last, pb.first);
      });
      focus_key_ = "show";
    }
  }
  if (!db_.loaded()) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImFont* font = th::Font(th::Face::kText, 23 * s);
    dl->AddText(font, 23 * s, ImVec2(at.x + 20 * s, at.y + 10 * s), th::kInk,
                ("The player list couldn't be loaded. " + load_error_).c_str(), nullptr, w - 40 * s);
    return;
  }

  const float row_h = 38 * s, row_gap = 3 * s, label_px = 25 * s, value_px = 25 * s;
  const float value_right = w - 34 * s, value_left = w * 0.50f;
  ImGuiID focused_now = 0;

  // One row: label (with an optional pad glyph and a CHANGED / EDITED tag),
  // the value drawn by draw_value(center_y), arrows on choice rows.
  auto row = [&](const std::string& key, std::string_view label, const char* glyph, bool choice,
                 const char* tag, auto&& draw_value) {
    RowEvent e;
    ImGui::PushID(key.c_str());
    e.min = ImGui::GetCursorScreenPos();
    e.max = ImVec2(e.min.x + w, e.min.y + row_h);
    const ImGuiID row_id = ImGui::GetID("##row");
    const bool selected = row_id == focused_row_;
    if (selected) th::DrawGoldBand(dl, e.min, e.max);
    else if (ImGui::IsMouseHoveringRect(e.min, e.max)) dl->AddRectFilled(e.min, e.max, IM_COL32(0, 0, 0, 28));
    const float cy = (e.min.y + e.max.y) * 0.5f;
    if (selected) th::DrawBaseballCursor(dl, ImVec2(e.min.x + row_h * 0.32f, cy), row_h, s);
    float label_x = e.min.x + row_h * 1.25f;
    if (glyph) {
      const float gr = row_h * 0.36f, gw = th::PadButtonWidth(glyph, gr);
      th::DrawPadButton(dl, ImVec2(label_x + gw * 0.5f, cy), gr, glyph);
      label_x += gw + 10 * s;
    }
    const std::string upper = th::Upper(label);
    const ImVec2 label_size = th::TextSize(th::Face::kDisplay, label_px, upper);
    th::DrawLabel(dl, th::Face::kDisplay, label_px, ImVec2(label_x, cy - label_size.y * 0.5f), th::kInk, upper);
    if (tag) {
      const float lx = label_x + label_size.x + 10 * s;
      const ImVec2 ts = th::TextSize(th::Face::kText, 16 * s, tag);
      const float ty = cy - ts.y * 0.5f - 1 * s;
      dl->AddRectFilled(ImVec2(lx, ty - 1 * s), ImVec2(lx + ts.x + 10 * s, ty + ts.y + 1 * s), th::kNavy, 3 * s);
      th::DrawLabel(dl, th::Face::kText, 16 * s, ImVec2(lx + 5 * s, ty), th::kGold, tag);
    }
    if (focus_key_ == key) {
      ImGui::SetKeyboardFocusHere();
      focus_key_.clear();
    }
    e.pressed = ImGui::InvisibleButton("##row", ImVec2(w, row_h), ImGuiButtonFlags_EnableNav);
    e.focused = ImGui::IsItemFocused();
    if (choice) {
      if (e.pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        e.step = ImGui::GetIO().MousePos.x < e.min.x + value_left + 10 * s ? -1 : 1;
        e.pressed = false;
      }
      if (e.focused) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft))
          e.step = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight))
          e.step = 1;
      }
      const ImU32 arrow = selected ? th::kInk : IM_COL32(24, 26, 32, 90);
      const float ah = 7 * s, lx = e.min.x + value_left, rx = e.min.x + value_right + 14 * s;
      dl->AddTriangleFilled(ImVec2(lx, cy - ah), ImVec2(lx, cy + ah), ImVec2(lx - ah * 1.2f, cy), arrow);
      dl->AddTriangleFilled(ImVec2(rx, cy - ah), ImVec2(rx, cy + ah), ImVec2(rx + ah * 1.2f, cy), arrow);
    }
    draw_value(cy);
    if (e.focused) {
      focused_now = row_id;
      if (row_id != focused_row_) ImGui::SetScrollHereY(0.5f);
    }
    ImGui::SetCursorScreenPos(ImVec2(e.min.x, e.max.y + row_gap));
    ImGui::PopID();
    return e;
  };
  // Values are drawn right-aligned at value_r, at most value_w wide.
  const float value_r = ImGui::GetCursorScreenPos().x + value_right;
  const float value_w = value_right - value_left - 24 * s;

  if (player_ < 0) {
    // The list.
    const auto& teams = db_.teams();
    team_ = std::clamp(team_, 0, std::max(0, int(teams.size()) - 1));
    const bool can_by_team = !teams.empty();
    if (!can_by_team) by_team_ = false;
    RowEvent e = row("show", "Show", nullptr, true, nullptr, [&](float cy) {
      DrawValue(dl, value_r, cy, by_team_ ? "By team" : "All players A-Z", value_px, value_w);
    });
    if ((e.step || e.pressed) && can_by_team) by_team_ = !by_team_;
    if (e.focused) *help = "List the players team by team, or all of them A to Z.";
    if (by_team_) {
      e = row("team", "Team", nullptr, true, nullptr, [&](float cy) {
        DrawValue(dl, value_r, cy, teams[team_].name, value_px, value_w);
      });
      const int n = int(teams.size());
      if (e.step) team_ = (team_ + n + e.step) % n;
      if (e.pressed) team_ = (team_ + 1) % n;
      if (e.focused) *help = "Left / right picks the team.";
    }
    const std::vector<int>& list = by_team_ ? teams[team_].players : alphabetical_;
    for (int index : list) {
      const players::Player& p = db_.players()[index];
      const char* tag = pending_.count(index) ? "CHANGED"
                        : db_.Saved(index) != db_.Original(index) ? "EDITED"
                                                                  : nullptr;
      e = row("p" + std::to_string(index), ListName(p, !by_team_), nullptr, false, tag, [&](float cy) {
        DrawValue(dl, value_r, cy, std::string(p.Position()) + "    #" + std::to_string(p.jersey), value_px,
                  value_w);
      });
      if (e.pressed) {
        player_ = index;
        focus_key_ = "rating0";
      }
      if (e.focused || ImGui::IsMouseHoveringRect(e.min, e.max))
        *help = "A: edit " + p.Name() +
                "'s ratings, pitches and special ability. Changes are saved to players.bcd in the game "
                "folder" +
                (OnlineAvailable() ? " (online, both players need the same file)." : ".");
    }
  } else {
    // A player.
    const players::Player& p = db_.players()[player_];
    Stats st = Current(player_);
    const Stats saved = db_.Saved(player_), original = db_.Original(player_);
    {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const std::string name = th::Upper(p.Name());
      const ImVec2 ns = th::TextSize(th::Face::kDisplay, 34 * s, name);
      th::DrawLabel(dl, th::Face::kDisplay, 34 * s, ImVec2(at.x + 16 * s, at.y), th::kInk, name);
      static const char* const kHands[] = {"L", "R", "S"};
      const std::string info = "#" + std::to_string(p.jersey) + "    " + p.Position() + "    BATS " +
                               (p.bats < 3 ? kHands[p.bats] : "?") + " / THROWS " +
                               (p.throws < 3 ? kHands[p.throws] : "?");
      th::DrawLabel(dl, th::Face::kText, 21 * s, ImVec2(at.x + 28 * s + ns.x, at.y + (ns.y - 21 * s) * 0.5f + 2 * s),
                    IM_COL32(60, 64, 74, 255), info);
      ImGui::Dummy(ImVec2(w, ns.y + 6 * s));
    }
    static const char* const kRatingHelp[players::kRatingCount] = {
        "Power: how hard and far the ball is hit.", "Contact: the size of the batter's wheelhouse.",
        "Arm: throwing strength in the field.", "Glove: fielding.", "Speed: running."};
    for (int k = 0; k < players::kRatingCount; ++k) {
      const RowEvent e = row("rating" + std::to_string(k), players::kRatingNames[k], nullptr, true,
                             st.rating[k] != saved.rating[k] ? "CHANGED" : nullptr,
                             [&](float cy) { DrawRating(dl, value_r, cy, st.rating[k], s); });
      if (e.step || e.pressed)
        st.rating[k] = uint8_t(std::clamp(int(st.rating[k]) + (e.pressed ? 1 : e.step), 1, players::kMaxRating));
      if (e.focused)
        *help = std::string(kRatingHelp[k]) + " 1 to 5 stars, 6 is legendary." + kApplies;
    }
    {
      const int n = std::max(1, db_.ability_count());
      const RowEvent e = row("ability", "Special ability", nullptr, true,
                             st.ability != saved.ability ? "CHANGED" : nullptr, [&](float cy) {
                               DrawValue(dl, value_r, cy, db_.AbilityName(st.ability), value_px, value_w);
                             });
      if (e.step || e.pressed) st.ability = uint8_t((st.ability + n + (e.pressed ? 1 : e.step)) % n);
      if (e.focused)
        *help = "Special ability (shown on the at-bat card): " + db_.AbilityName(st.ability) +
                ". Left / right goes through all " + std::to_string(n - 1) + "." + kApplies;
    }
    static const char* const kPitchGlyphs[players::kPitchSlots] = {"A", "B", "X", "Y"};
    for (int k = 0; k < players::kPitchSlots; ++k) {
      const std::string label = "Pitch " + std::to_string(k + 1);
      RowEvent e = row("pitch" + std::to_string(k), label, kPitchGlyphs[k], true,
                       st.pitch_type[k] != saved.pitch_type[k] ? "CHANGED" : nullptr, [&](float cy) {
                         const int t = st.pitch_type[k];
                         DrawValue(dl, value_r, cy,
                                   t < players::kPitchTypeCount ? players::kPitchNames[t]
                                                                : "Pitch " + std::to_string(t),
                                   value_px, value_w);
                       });
      if (e.step || e.pressed) {
        const int n = players::kPitchTypeCount;
        st.pitch_type[k] = uint8_t((st.pitch_type[k] % n + n + (e.pressed ? 1 : e.step)) % n);
        if (!st.pitch_type[k]) st.pitch_rating[k] = 0;  // no pitch, no rating
        else if (!st.pitch_rating[k]) st.pitch_rating[k] = 3;
      }
      if (e.focused)
        *help = "The pitch on the " + std::string(kPitchGlyphs[k]) +
                " button when this player pitches. None leaves the slot empty." + kApplies;
      if (!st.pitch_type[k]) continue;
      e = row("pitchrating" + std::to_string(k), label + " rating", nullptr, true,
              st.pitch_rating[k] != saved.pitch_rating[k] ? "CHANGED" : nullptr,
              [&](float cy) { DrawRating(dl, value_r, cy, st.pitch_rating[k], s); });
      if (e.step || e.pressed)
        st.pitch_rating[k] =
            uint8_t(std::clamp(int(st.pitch_rating[k]) + (e.pressed ? 1 : e.step), 1, players::kMaxRating));
      if (e.focused) *help = "How good this pitch is: 1 to 5 stars, 6 is legendary." + std::string(kApplies);
    }
    if (st != original) {
      const RowEvent e = row("restore", "Restore original stats", nullptr, false, nullptr, [](float) {});
      if (e.pressed) {
        st = original;
        focus_key_ = "rating0";
      }
      if (e.focused) *help = "A: back to the game's own ratings, pitches and ability for this player.";
    }
    if (st != Current(player_)) Set(player_, st);
  }
  ImGui::Dummy(ImVec2(w, 0));
  if (focused_now) focused_row_ = focused_now;
}

}  // namespace tb2
