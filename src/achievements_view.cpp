// thebigs2 - the achievements tab and the unlock pop-up (see achievements_view.h).

#include "achievements_view.h"

#include <algorithm>
#include <ctime>
#include <string_view>

#include <imgui.h>
#include <imgui_internal.h>

#include <rex/ui/ui_system.h>

#include "app_services.h"
#include "ui_theme.h"

namespace tb2 {
namespace {

namespace th = theme;
using rex::Achievement;

// "Dec 25, 2026" from a FILETIME (100 ns since 1601), "" when unknown.
std::string DateText(uint64_t filetime) {
  constexpr uint64_t kUnixEpoch = 116444736000000000ull;
  if (filetime <= kUnixEpoch) return {};
  const std::time_t seconds = std::time_t((filetime - kUnixEpoch) / 10000000ull);
  std::tm tm{};
#if defined(_WIN32)
  if (localtime_s(&tm, &seconds) != 0) return {};
#else
  if (!localtime_r(&seconds, &tm)) return {};
#endif
  char text[32];
  return std::strftime(text, sizeof(text), "%b %d, %Y", &tm) ? text : "";
}

const std::string& TextOf(const Achievement& a) {
  const std::string& text = a.GetDescription();
  return text.empty() ? a.description : text;
}

ImU32 Fade(ImU32 color, float opacity) {
  const ImU32 alpha = ImU32(float(color >> IM_COL32_A_SHIFT) * opacity + 0.5f);
  return (color & ~IM_COL32_A_MASK) | alpha << IM_COL32_A_SHIFT;
}

// The icon, or a gold-rimmed blank where the game has none.
void DrawIcon(ImDrawList* dl, ImTextureData* icon, ImVec2 min, float size, ImU32 tint) {
  const ImVec2 max(min.x + size, min.y + size);
  if (icon) {
    dl->AddImage(icon->GetTexRef(), min, max, ImVec2(0, 0), ImVec2(1, 1), tint);
  } else {
    dl->AddRectFilled(min, max, Fade(th::kNavy, float(tint >> IM_COL32_A_SHIFT) / 255.0f));
  }
}

// The largest size up to px at which the text is no wider than max_width.
float FitSize(th::Face face, float px, float max_width, std::string_view text) {
  const float width = th::TextSize(face, px, text).x;
  return width > max_width ? px * max_width / width : px;
}

void DrawToast(ImGuiIO& io, const Achievement& a, ImTextureData* icon, float opacity) {
  const float s = std::clamp(io.DisplaySize.y / 720.0f, 0.75f, 4.0f);
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  const float w = 470 * s, h = 104 * s, margin = 36 * s;
  const ImVec2 p1(io.DisplaySize.x - margin, io.DisplaySize.y - margin), p0(p1.x - w, p1.y - h);
  const float rim = 3 * s, size = 80 * s;
  dl->AddRectFilled(ImVec2(p0.x - rim, p0.y - rim), ImVec2(p1.x + rim, p1.y + rim),
                    Fade(th::kGold, opacity));
  dl->AddRectFilled(p0, p1, Fade(th::kNavy, opacity));
  DrawIcon(dl, icon, ImVec2(p0.x + 12 * s, p0.y + (h - size) * 0.5f), size,
           Fade(IM_COL32_WHITE, opacity));
  const float left = p0.x + size + 28 * s, text_w = p1.x - 16 * s - left;
  th::DrawLabel(dl, th::Face::kDisplay, 25 * s, ImVec2(left, p0.y + 17 * s),
                Fade(th::kGold, opacity), "ACHIEVEMENT UNLOCKED");
  const std::string score = std::to_string(a.gamerscore) + " G";
  const float score_w = th::TextSize(th::Face::kText, 28 * s, score).x;
  const float name_px = FitSize(th::Face::kText, 28 * s, text_w - score_w - 14 * s, a.label);
  th::DrawLabel(dl, th::Face::kText, name_px,
                ImVec2(left, p0.y + 51 * s + (28 * s - name_px) * 0.5f), Fade(th::kWhite, opacity),
                a.label);
  th::DrawLabel(dl, th::Face::kText, 28 * s, ImVec2(p1.x - 16 * s, p0.y + 51 * s),
                Fade(th::kSilverText, opacity), score, 1.0f);
}

}  // namespace

void AchievementsView::Draw(float s, float w, std::string* help) {
  rex::ui::IUISystem* ui = UI();
  if (focus_top_ && ui) list_ = ui->GetAchievements();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 top = ImGui::GetCursorScreenPos();
  if (list_.empty()) {
    th::DrawLabel(dl, th::Face::kText, 23 * s, ImVec2(top.x + 20 * s, top.y + 10 * s), th::kInk,
                  "The achievements are listed once the game is running.");
    ImGui::Dummy(ImVec2(w, 40 * s));
    return;
  }

  // Summary: how many, the score, and a bar.
  {
    size_t unlocked = 0;
    unsigned earned = 0, total = 0;
    for (const Achievement& a : list_) {
      total += a.gamerscore;
      if (a.unlocked) ++unlocked, earned += a.gamerscore;
    }
    th::DrawLabel(dl, th::Face::kDisplay, 25 * s, ImVec2(top.x + 12 * s, top.y), th::kInk,
                  std::to_string(unlocked) + " OF " + std::to_string(list_.size()) + " UNLOCKED");
    th::DrawLabel(dl, th::Face::kDisplay, 25 * s, ImVec2(top.x + w - 14 * s, top.y), th::kInk,
                  std::to_string(earned) + " / " + std::to_string(total) + " G", 1.0f);
    const ImVec2 b0(top.x + 12 * s, top.y + 32 * s), b1(top.x + w - 14 * s, top.y + 39 * s);
    dl->AddRectFilled(b0, b1, th::kNavy);
    dl->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * float(unlocked) / float(list_.size()), b1.y),
                      th::kGold);
    ImGui::Dummy(ImVec2(w, 46 * s));
  }

  const float row_h = 74 * s, row_gap = 3 * s, icon = 58 * s;
  ImGuiID focused_now = 0;
  for (size_t i = 0; i < list_.size(); ++i) {
    const Achievement& a = list_[i];
    ImGui::PushID(int(i));
    const ImVec2 r0 = ImGui::GetCursorScreenPos(), r1(r0.x + w, r0.y + row_h);
    const ImGuiID row_id = ImGui::GetID("##row");
    const bool selected = row_id == focused_row_;
    if (selected) th::DrawGoldBand(dl, r0, r1);
    else dl->AddRectFilled(r0, r1, a.unlocked ? IM_COL32(242, 186, 52, 70) : IM_COL32(0, 0, 0, 22));

    DrawIcon(dl, ui ? ui->GetAchievementIcon(a) : nullptr,
             ImVec2(r0.x + 9 * s, r0.y + (row_h - icon) * 0.5f), icon,
             a.unlocked ? IM_COL32_WHITE : IM_COL32(120, 120, 125, 170));

    // Score and state at the right.
    const float right = r1.x - 14 * s;
    th::DrawLabel(dl, th::Face::kDisplay, 25 * s, ImVec2(right, r0.y + 8 * s), th::kInk,
                  std::to_string(a.gamerscore) + " G", 1.0f);
    th::DrawLabel(dl, th::Face::kText, 18 * s, ImVec2(right, r0.y + 41 * s), th::kInk,
                  a.unlocked ? "UNLOCKED" : "LOCKED", 1.0f);

    // Name, and up to two lines of what it takes, after the band's dark start.
    const float left = r0.x + row_h * 1.25f, text_w = right - 90 * s - left;
    const ImU32 ink = a.unlocked || selected ? th::kInk : IM_COL32(62, 66, 76, 255);
    const std::string name = th::Upper(a.label);
    th::DrawLabel(dl, th::Face::kDisplay, FitSize(th::Face::kDisplay, 25 * s, text_w, name),
                  ImVec2(left, r0.y + 4 * s), ink, name);
    const ImVec4 clip(left, r0.y, left + text_w, r1.y);
    dl->AddText(th::Font(th::Face::kText, 18 * s), 18 * s, ImVec2(left, r0.y + 33 * s), ink,
                TextOf(a).c_str(), nullptr, text_w, &clip);

    if (focus_top_) {
      ImGui::SetKeyboardFocusHere();
      focus_top_ = false;
    }
    ImGui::InvisibleButton("##row", ImVec2(w, row_h), ImGuiButtonFlags_EnableNav);
    const bool focused = ImGui::IsItemFocused();
    if (focused) {
      focused_now = row_id;
      // The first row brings the summary above it back into view.
      if (row_id != focused_row_) i ? ImGui::SetScrollHereY(0.5f) : ImGui::SetScrollY(0);
    }
    if (focused || ImGui::IsItemHovered()) {
      *help = a.label + ": " + TextOf(a);
      if (a.unlocked) {
        const std::string date = DateText(a.unlock_time);
        *help += date.empty() ? " Unlocked." : " Unlocked " + date + ".";
      }
    }
    ImGui::SetCursorScreenPos(ImVec2(r0.x, r1.y + row_gap));
    ImGui::PopID();
  }
  ImGui::Dummy(ImVec2(w, 0));
  if (focused_now) focused_row_ = focused_now;
}

void InitAchievementToast(rex::ui::IUISystem& ui) {
  ui.SetAchievementToastRenderer(DrawToast);
}

}  // namespace tb2
