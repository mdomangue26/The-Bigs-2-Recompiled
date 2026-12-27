// thebigs2 - on-screen keyboard and message boxes (see prompt.h).

#include "prompt.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <rex/logging/log_category.h>
#include <rex/ui/ui_system.h>

#include "app_services.h"
#include "imgui_gamepad.h"
#include "ui_theme.h"

namespace tb2 {
namespace {

namespace th = theme;

int g_open = 0;

// The title's XamShowKeyboardUI flags that narrow what may be typed.
constexpr uint32_t kNumericOnly = 0x20, kLettersOnly = 0x40;

constexpr size_t kDefaultLength = 32;

class Prompt final : public Dialog {
 public:
  using Done = rex::MoveOnlyFunction<void(rex::ui::PromptResult)>;

  Prompt(rex::ui::PromptConfig config, Done done)
      : config_(std::move(config)), done_(std::move(done)) {
    ++g_open;
    if (config_.text_input) {
      // One less than the title's buffer: its last place is the terminator.
      limit_ = config_.max_length > 1 ? config_.max_length - 1 : kDefaultLength;
      for (char c : config_.default_text)
        if (text_.size() < limit_ && Allowed(c)) text_ += c;
      BuildKeys();
      shift_ = text_.empty() || text_.back() == ' ' ? Shift::kOnce : Shift::kOff;
    } else {
      buttons_ = config_.buttons;
      if (buttons_.empty()) buttons_.push_back("OK");
    }
    if (config_.title.empty()) config_.title = config_.text_input ? "Enter text" : "Message";
    REXLOG_INFO("Prompt: {} open, flags {:X}, up to {} characters",
                config_.text_input ? "keyboard" : "message", config_.keyboard_flags, limit_);
    SDL_AddEventWatch(&OnSDLEvent, this);
  }

  ~Prompt() override {  // a prompt left without an answer counts as canceled
    SDL_RemoveEventWatch(&OnSDLEvent, this);
    --g_open;
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    gamepads_.Feed(io);
    ReadEvents();
    s_ = std::clamp(io.DisplaySize.y / 720.0f, 0.75f, 4.0f);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##tb2_prompt", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(4, 8, 22, 205));
    if (config_.text_input) {
      DrawKeyboard(io, dl);
    } else {
      DrawMessage(io, dl);
    }
    ImGui::End();
  }

 private:
  enum class Shift { kOff, kOnce, kLock };
  enum class KeyKind { kChar, kShift, kDelete, kSpace, kDone, kCancel };
  struct Key {
    KeyKind kind;
    char c;
    float x, w;  // in key widths
    int row;
  };

  // --- Input ---------------------------------------------------------------

  static bool Pressed(ImGuiKey key, bool repeat = false) { return ImGui::IsKeyPressed(key, repeat); }

  // -1 / 0 / 1 per axis, repeating while held: D-pad, left stick, arrow keys.
  static int MoveX() {
    return int(Pressed(ImGuiKey_GamepadDpadRight, true) || Pressed(ImGuiKey_GamepadLStickRight, true) ||
               Pressed(ImGuiKey_RightArrow, true)) -
           int(Pressed(ImGuiKey_GamepadDpadLeft, true) || Pressed(ImGuiKey_GamepadLStickLeft, true) ||
               Pressed(ImGuiKey_LeftArrow, true));
  }
  static int MoveY() {
    return int(Pressed(ImGuiKey_GamepadDpadDown, true) || Pressed(ImGuiKey_GamepadLStickDown, true) ||
               Pressed(ImGuiKey_DownArrow, true)) -
           int(Pressed(ImGuiKey_GamepadDpadUp, true) || Pressed(ImGuiKey_GamepadLStickUp, true) ||
               Pressed(ImGuiKey_UpArrow, true));
  }

  // The real keyboard and the mouse, from SDL's events: asking once a frame what is down would miss
  // a quick tap at a low frame rate. Called by SDL, on any thread.
  static bool SDLCALL OnSDLEvent(void* self, SDL_Event* event) {
    auto& prompt = *static_cast<Prompt*>(self);
    if (event->type != SDL_EVENT_KEY_DOWN && event->type != SDL_EVENT_KEY_UP &&
        event->type != SDL_EVENT_MOUSE_BUTTON_DOWN)
      return true;
    std::lock_guard lock(prompt.events_mutex_);
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      if (event->button.button == SDL_BUTTON_LEFT) prompt.pending_click_ = true;
      return true;
    }
    const SDL_Scancode code = event->key.scancode;
    if (size_t(code) >= prompt.keys_down_.size()) return true;
    const bool down = event->type == SDL_EVENT_KEY_DOWN;
    // A key held since before the prompt opened only repeats: it doesn't count until released.
    const bool fresh = down && (!event->key.repeat || prompt.keys_down_[code]);
    prompt.keys_down_[code] = fresh;
    if (!fresh) return true;
    const SDL_Keymod mod = event->key.mod;
    if (code == SDL_SCANCODE_RETURN || code == SDL_SCANCODE_KP_ENTER) {
      if (!event->key.repeat) prompt.pending_ += '\n';
    } else if (code == SDL_SCANCODE_BACKSPACE) {
      prompt.pending_ += '\b';
    } else if (!(mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
      const SDL_Keycode key = SDL_GetKeyFromScancode(code, mod, false);
      if (key >= 0x20 && key < 0x7F) prompt.pending_ += char(key);
    }
    return true;
  }

  // What came in since the last frame, in order. Typing stops at Enter.
  void ReadEvents() {
    std::string typed;
    {
      std::lock_guard lock(events_mutex_);
      typed.swap(pending_);
      click_ = std::exchange(pending_click_, false);
    }
    const size_t enter = typed.find('\n');
    enter_ = enter != std::string::npos;
    typed_ = typed.substr(0, enter);
  }

  void Finish(rex::ui::PromptResult result) {
    if (IsClosed()) return;
    REXLOG_INFO("Prompt: {}", result.canceled ? "canceled" : "answered");
    done_(std::move(result));
    Close();
  }

  // --- Keyboard --------------------------------------------------------------

  bool Allowed(char c) const {
    const auto u = static_cast<unsigned char>(c);
    if (std::isdigit(u)) return !(config_.keyboard_flags & kLettersOnly);
    if (config_.keyboard_flags & kNumericOnly) return false;
    return std::isalpha(u) || (c == ' ' && HasSpace());
  }

  void BuildKeys() {
    int row = 0;
    if (!(config_.keyboard_flags & kLettersOnly)) {
      for (int i = 0; i < 10; ++i) keys_.push_back({KeyKind::kChar, "1234567890"[i], float(i), 1, row});
      ++row;
    }
    if (config_.keyboard_flags & kNumericOnly) {
      keys_.push_back({KeyKind::kCancel, 0, 0, 3.5f, row});
      keys_.push_back({KeyKind::kDelete, 0, 3.5f, 3, row});
      keys_.push_back({KeyKind::kDone, 0, 6.5f, 3.5f, row});
    } else {
      first_letter_ = int(keys_.size());
      for (int i = 0; i < 10; ++i) keys_.push_back({KeyKind::kChar, "QWERTYUIOP"[i], float(i), 1, row});
      ++row;
      for (int i = 0; i < 9; ++i) keys_.push_back({KeyKind::kChar, "ASDFGHJKL"[i], i + 0.5f, 1, row});
      ++row;
      keys_.push_back({KeyKind::kShift, 0, 0, 1.5f, row});
      for (int i = 0; i < 7; ++i) keys_.push_back({KeyKind::kChar, "ZXCVBNM"[i], i + 1.5f, 1, row});
      keys_.push_back({KeyKind::kDelete, 0, 8.5f, 1.5f, row});
      ++row;
      if (HasSpace()) {
        keys_.push_back({KeyKind::kCancel, 0, 0, 2.5f, row});
        keys_.push_back({KeyKind::kSpace, 0, 2.5f, 5, row});
        keys_.push_back({KeyKind::kDone, 0, 7.5f, 2.5f, row});
      } else {
        keys_.push_back({KeyKind::kCancel, 0, 0, 5, row});
        keys_.push_back({KeyKind::kDone, 0, 5, 5, row});
      }
    }
    rows_ = row + 1;
    selected_ = first_letter_;
  }

  void Type(char c) {
    if (!Allowed(c) || text_.size() >= limit_) return;
    text_ += c;
    if (shift_ != Shift::kLock) shift_ = c == ' ' ? Shift::kOnce : Shift::kOff;
  }

  void Delete() {
    if (text_.empty()) return;
    text_.pop_back();
    if (shift_ != Shift::kLock)
      shift_ = text_.empty() || text_.back() == ' ' ? Shift::kOnce : Shift::kOff;
  }

  void NextShift() {
    shift_ = shift_ == Shift::kOff ? Shift::kOnce : shift_ == Shift::kOnce ? Shift::kLock : Shift::kOff;
  }

  // A name needs at least one visible character.
  bool CanFinish() const { return text_.find_first_not_of(' ') != std::string::npos; }

  void Accept() {
    if (!CanFinish()) return;
    Finish({.canceled = false, .button = 0, .text = text_});
  }

  void Press(const Key& key) {
    switch (key.kind) {
      case KeyKind::kChar:
        Type(shift_ == Shift::kOff ? char(std::tolower(static_cast<unsigned char>(key.c))) : key.c);
        break;
      case KeyKind::kShift: NextShift(); break;
      case KeyKind::kDelete: Delete(); break;
      case KeyKind::kSpace: Type(' '); break;
      case KeyKind::kDone: Accept(); break;
      case KeyKind::kCancel: Finish({}); break;
    }
  }

  // Left / right stay on the row and wrap; up / down go to the key nearest above or below and wrap.
  void MoveSelection(int dx, int dy) {
    const Key& from = keys_[selected_];
    if (dx) {
      const int n = int(keys_.size());
      int first = selected_, last = selected_;
      while (first > 0 && keys_[first - 1].row == from.row) --first;
      while (last + 1 < n && keys_[last + 1].row == from.row) ++last;
      selected_ = selected_ + dx < first ? last : selected_ + dx > last ? first : selected_ + dx;
      column_ = keys_[selected_].x + keys_[selected_].w * 0.5f;
    } else if (dy) {
      // The column stays the one last picked, so crossing a wide key comes back to it.
      const float column = column_ < 0 ? from.x + from.w * 0.5f : column_;
      const int row = (from.row + dy + rows_) % rows_;
      float best = 1e9f;
      for (int i = 0; i < int(keys_.size()); ++i) {
        if (keys_[i].row != row) continue;
        const float left = keys_[i].x, right = left + keys_[i].w;
        const float d = column < left ? left - column : column > right ? column - right : 0.0f;
        if (d < best) best = d, selected_ = i;
      }
      column_ = column;
    }
  }

  void DrawKeyboard(ImGuiIO& io, ImDrawList* dl) {
    const float s = s_;
    if (const int dx = MoveX()) MoveSelection(dx, 0);
    else if (const int dy = MoveY()) MoveSelection(0, dy);
    for (char c : typed_) c == '\b' ? Delete() : Type(c);
    if (Pressed(ImGuiKey_GamepadFaceLeft, true)) Delete();
    if (Pressed(ImGuiKey_GamepadFaceUp, true)) Type(' ');
    if (Pressed(ImGuiKey_GamepadL1) && HasLetters()) NextShift();
    const Key* press = Pressed(ImGuiKey_GamepadFaceDown) ? &keys_[selected_] : nullptr;

    // Layout (720p units times s).
    const float key_w = 84 * s, key_h = 62 * s, gap = 6 * s, pad = 20 * s;
    const float width = key_w * 10 + pad * 2, x0 = (io.DisplaySize.x - width) * 0.5f, x1 = x0 + width;
    ImFont* body_font = th::Font(th::Face::kText, 24 * s);
    const float body_h =
        config_.body.empty()
            ? 0.0f
            : body_font->CalcTextSizeA(24 * s, FLT_MAX, width - pad * 2, config_.body.c_str()).y + 10 * s;
    const float title_h = 60 * s, field_h = 68 * s, footer_h = 44 * s;
    const float panel_h = pad + body_h + field_h + 14 * s + key_h * float(rows_) + pad - gap;
    const float top = std::max(8 * s, (io.DisplaySize.y - title_h - 10 * s - panel_h - 8 * s - footer_h) * 0.5f);

    DrawTitle(dl, x0, x1, top, title_h);
    const float py = top + title_h + 10 * s;
    th::DrawSilverPanel(dl, ImVec2(x0, py), ImVec2(x1, py + panel_h), s);
    float y = py + pad;
    if (body_h > 0) {
      dl->AddText(body_font, 24 * s, ImVec2(x0 + pad, y), th::kInk, config_.body.c_str(), nullptr,
                  width - pad * 2);
      y += body_h;
    }

    // What is typed so far, with a cursor, and how much fits.
    {
      const ImVec2 f0(x0 + pad, y), f1(x1 - pad, y + field_h);
      dl->AddRectFilled(f0, f1, IM_COL32(250, 251, 253, 255), 4 * s);
      dl->AddRect(f0, f1, th::kNavy, 4 * s, 0, std::max(1.0f, 2 * s));
      const std::string count = std::to_string(text_.size()) + " / " + std::to_string(limit_);
      const float count_w = th::TextSize(th::Face::kText, 22 * s, count).x;
      const float px = 44 * s, room = f1.x - f0.x - count_w - 44 * s;
      // The end of a long text stays in view.
      std::string_view shown = text_;
      while (!shown.empty() && th::TextSize(th::Face::kText, px, shown).x > room) shown.remove_prefix(1);
      const ImVec2 size = th::TextSize(th::Face::kText, px, "Ag");
      const float ty = (f0.y + f1.y - size.y) * 0.5f;
      th::DrawLabel(dl, th::Face::kText, px, ImVec2(f0.x + 14 * s, ty), th::kInk, shown);
      if (std::fmod(ImGui::GetTime(), 1.0) < 0.6) {
        const float cx =
            f0.x + 16 * s + (shown.empty() ? 0.0f : th::TextSize(th::Face::kText, px, shown).x);
        dl->AddRectFilled(ImVec2(cx, f0.y + 12 * s), ImVec2(cx + 3 * s, f1.y - 12 * s), th::kInk);
      }
      th::DrawLabel(dl, th::Face::kText, 22 * s,
                    ImVec2(f1.x - 14 * s, (f0.y + f1.y - th::TextSize(th::Face::kText, 22 * s, count).y) * 0.5f),
                    text_.size() >= limit_ ? IM_COL32(176, 40, 30, 255) : IM_COL32(96, 102, 116, 255),
                    count, 1.0f);
      y = f1.y + 14 * s;
    }

    // The keys.
    for (int i = 0; i < int(keys_.size()); ++i) {
      const Key& key = keys_[i];
      const ImVec2 k0(x0 + pad + key.x * key_w + gap * 0.5f, y + key.row * key_h);
      const ImVec2 k1(k0.x + key.w * key_w - gap, k0.y + key_h - gap);
      const bool hover = ImGui::IsMouseHoveringRect(k0, k1);
      if (hover && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) selected_ = i, column_ = -1;
      if (hover && click_) press = &key;
      const bool selected = i == selected_;
      const bool lit = key.kind == KeyKind::kShift && shift_ != Shift::kOff;
      const bool off = key.kind == KeyKind::kDone && !CanFinish();
      if (selected) {
        dl->AddRectFilled(k0, k1, th::kGold, 5 * s);
        dl->AddRect(k0, k1, th::kNavy, 5 * s, 0, 3 * s);
      } else {
        dl->AddRectFilled(k0, k1, lit ? IM_COL32(70, 84, 122, 255) : IM_COL32(16, 25, 54, 255), 5 * s);
      }
      std::string label;
      switch (key.kind) {
        case KeyKind::kChar:
          label = shift_ == Shift::kOff ? char(std::tolower(static_cast<unsigned char>(key.c))) : key.c;
          break;
        case KeyKind::kShift: label = shift_ == Shift::kLock ? "CAPS" : "SHIFT"; break;
        case KeyKind::kDelete: label = "DELETE"; break;
        case KeyKind::kSpace: label = "SPACE"; break;
        case KeyKind::kDone: label = "DONE"; break;
        case KeyKind::kCancel: label = "CANCEL"; break;
      }
      const bool letter = key.kind == KeyKind::kChar;
      const th::Face face = letter ? th::Face::kText : th::Face::kDisplay;
      const float px = letter ? 38 * s : 27 * s;
      ImU32 color = selected ? th::kInk : th::kWhite;
      if (off) color = selected ? IM_COL32(24, 26, 32, 120) : IM_COL32(245, 246, 248, 90);
      th::DrawLabel(dl, face, px,
                    ImVec2((k0.x + k1.x) * 0.5f, (k0.y + k1.y - th::TextSize(face, px, label).y) * 0.5f),
                    color, label, 0.5f);
    }

    const float fy = py + panel_h + 8 * s;
    if (HasSpace()) {
      DrawFooter(dl, x0, x1, fy, footer_h,
                 {{"A", "TYPE"}, {"X", "DELETE"}, {"Y", "SPACE"}, {"LB", "SHIFT"}, {"START", "DONE"}, {"B", "CANCEL"}});
    } else if (HasLetters()) {
      DrawFooter(dl, x0, x1, fy, footer_h,
                 {{"A", "TYPE"}, {"X", "DELETE"}, {"LB", "SHIFT"}, {"START", "DONE"}, {"B", "CANCEL"}});
    } else {
      DrawFooter(dl, x0, x1, fy, footer_h,
                 {{"A", "TYPE"}, {"X", "DELETE"}, {"START", "DONE"}, {"B", "CANCEL"}});
    }

    if (Pressed(ImGuiKey_GamepadFaceRight) || Pressed(ImGuiKey_Escape)) {
      Finish({});
    } else if (Pressed(ImGuiKey_GamepadStart) || enter_) {
      Accept();
    } else if (press) {
      Press(*press);
    }
  }

  // The game turns down a letters-only name with a space in it.
  bool HasSpace() const { return !(config_.keyboard_flags & (kNumericOnly | kLettersOnly)); }
  bool HasLetters() const { return !(config_.keyboard_flags & kNumericOnly); }

  // --- Message box -------------------------------------------------------------

  void DrawMessage(ImGuiIO& io, ImDrawList* dl) {
    const float s = s_;
    const int count = int(buttons_.size());
    if (const int dy = MoveY()) selected_ = (selected_ + dy + count) % count;
    int choice = Pressed(ImGuiKey_GamepadFaceDown) || Pressed(ImGuiKey_GamepadStart) || enter_ ? selected_ : -1;
    // With one button, back closes it too. With more, closing without an answer would count as the
    // title's default one, so it has to be picked.
    if (count == 1 && (Pressed(ImGuiKey_GamepadFaceRight) || Pressed(ImGuiKey_Escape))) choice = 0;

    const float width = std::min(780 * s, io.DisplaySize.x * 0.94f), pad = 22 * s, row_h = 50 * s;
    const float x0 = (io.DisplaySize.x - width) * 0.5f, x1 = x0 + width;
    ImFont* font = th::Font(th::Face::kText, 27 * s);
    const float body_h =
        config_.body.empty()
            ? 0.0f
            : font->CalcTextSizeA(27 * s, FLT_MAX, width - pad * 2, config_.body.c_str()).y + 18 * s;
    const float title_h = 60 * s, footer_h = 44 * s;
    const float panel_h = pad * 2 + body_h + row_h * float(count);
    const float top = std::max(8 * s, (io.DisplaySize.y - title_h - 10 * s - panel_h - 8 * s - footer_h) * 0.5f);
    DrawTitle(dl, x0, x1, top, title_h);
    const float py = top + title_h + 10 * s;
    th::DrawSilverPanel(dl, ImVec2(x0, py), ImVec2(x1, py + panel_h), s);
    if (body_h > 0)
      dl->AddText(font, 27 * s, ImVec2(x0 + pad, py + pad), th::kInk, config_.body.c_str(), nullptr,
                  width - pad * 2);
    for (int i = 0; i < count; ++i) {
      const ImVec2 r0(x0 + pad, py + pad + body_h + row_h * float(i)), r1(x1 - pad, r0.y + row_h - 5 * s);
      const bool hover = ImGui::IsMouseHoveringRect(r0, r1);
      if (hover && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) selected_ = i;
      if (hover && click_) choice = i;
      if (i == selected_) {
        th::DrawGoldBand(dl, r0, r1);
        th::DrawBaseballCursor(dl, ImVec2(r0.x + 20 * s, (r0.y + r1.y) * 0.5f), r1.y - r0.y, s);
      }
      const std::string label = th::Upper(buttons_[i]);
      const float px = 30 * s;
      th::DrawLabel(dl, th::Face::kDisplay, px,
                    ImVec2(r0.x + 56 * s, (r0.y + r1.y - th::TextSize(th::Face::kDisplay, px, label).y) * 0.5f),
                    th::kInk, label);
    }
    DrawFooter(dl, x0, x1, py + panel_h + 8 * s, footer_h, {{"A", "SELECT"}});
    if (choice >= 0) Finish({.canceled = false, .button = uint32_t(choice), .text = {}});
  }

  // --- Shared drawing ------------------------------------------------------------

  void DrawTitle(ImDrawList* dl, float x0, float x1, float top, float h) const {
    const float s = s_;
    const std::string title = th::Upper(config_.title);
    float px = 46 * s;
    const float room = x1 - x0 - 70 * s, w = th::TextSize(th::Face::kDisplay, px, title).x;
    if (w > room) px *= room / w;
    const float shown = std::min(w, room);
    th::DrawTitleBand(dl, ImVec2(x0 - 14 * s, top), ImVec2(std::max(x0 + 400 * s, x0 + shown + 70 * s), top + h), s);
    th::DrawLabel(dl, th::Face::kDisplay, px,
                  ImVec2(x0 + 28 * s, top + (h - th::TextSize(th::Face::kDisplay, px, title).y) * 0.5f),
                  th::kGold, title);
  }

  struct Hint {
    const char* button;
    const char* label;
  };
  void DrawFooter(ImDrawList* dl, float x0, float x1, float y, float h, const std::vector<Hint>& hints) const {
    const float s = s_, r = 14 * s, px = 24 * s;
    dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), IM_COL32(6, 8, 14, 225));
    float total = 0;
    for (const Hint& hint : hints)
      total += th::PadButtonWidth(hint.button, r) + 8 * s + th::TextSize(th::Face::kDisplay, px, hint.label).x;
    const float gap = std::min(30 * s, (x1 - x0 - 30 * s - total) / float(std::max<size_t>(1, hints.size())));
    float x = x1 - 16 * s - total - gap * float(hints.size() - 1);
    const float cy = y + h * 0.5f;
    for (const Hint& hint : hints) {
      const float bw = th::PadButtonWidth(hint.button, r);
      th::DrawPadButton(dl, ImVec2(x + bw * 0.5f, cy), r, hint.button);
      x += bw + 8 * s;
      const ImVec2 size = th::TextSize(th::Face::kDisplay, px, hint.label);
      th::DrawLabel(dl, th::Face::kDisplay, px, ImVec2(x, cy - size.y * 0.5f), th::kWhite, hint.label);
      x += size.x + gap;
    }
  }

  rex::ui::PromptConfig config_;
  Done done_;
  ImGuiGamepads gamepads_;
  float s_ = 1;

  std::string text_;
  size_t limit_ = 0;
  Shift shift_ = Shift::kOff;
  std::vector<Key> keys_;
  int rows_ = 0;
  int first_letter_ = 0;
  float column_ = -1;  // where up / down aim, in key widths

  std::vector<std::string> buttons_;
  int selected_ = 0;  // a key or a button

  std::mutex events_mutex_;  // guards the next three
  std::array<bool, SDL_SCANCODE_COUNT> keys_down_{};
  std::string pending_;
  bool pending_click_ = false;
  std::string typed_;  // this frame's
  bool enter_ = false;
  bool click_ = false;
};

}  // namespace

void InstallPrompts(rex::ui::IUISystem& ui) {
  ui.SetPromptFactory([](rex::ui::PromptConfig config, Prompt::Done done) {
    return std::unique_ptr<rex::ui::IDialog>(new Prompt(std::move(config), std::move(done)));
  });
}

bool PromptOpen() { return g_open > 0; }

}  // namespace tb2
