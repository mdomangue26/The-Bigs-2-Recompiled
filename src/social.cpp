// thebigs2 - SERVER OPENJAM inside the game: friends, requests, invitations, blocking,
// private messages, chat rooms and voice (see social.h). The window is drawn over the game
// only when the player opens it (F8, or Back+X on a controller); the game's menus stay as
// they are. The network is openjam.cpp. Ported from the OpenJam NBA JAM friends window.

#include "social.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <rex/hid/input_system.h>
#include <rex/logging/log_category.h>
#include <rex/ui/ui_system.h>

#include "app_services.h"
#include "game_font.h"
#include "online.h"
#include "openjam.h"
#include "ui_theme.h"
#include "voice.h"

namespace tb2 {
namespace {

namespace net = openjam;
std::mutex g_notice_mutex;
std::string g_notice;  // SocialNotice, until the window picks it up
using Snapshot = openjam::Status;
using openjam::Friend;

std::filesystem::path g_dir;      // where muted.txt and openjam_voz.ini live
openjam::Account g_account;       // refreshed every frame

const openjam::Account& Cfg() { return g_account; }

ImFont* DisplayFont() { return theme::Font(theme::Face::kDisplay, 26); }
ImFont* TextFont() { return theme::Font(theme::Face::kText, 21); }

std::string Trim(std::string s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

// Controllers as XInput-style bits, read from SDL: the game's own pad is neutral while the
// window is open.
class Pads {
 public:
  uint16_t Buttons() {
    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return 0;
    std::erase_if(pads_, [](SDL_Gamepad* pad) {
      if (SDL_GamepadConnected(pad)) return false;
      SDL_CloseGamepad(pad);
      return true;
    });
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
      for (int i = 0; i < count; ++i) {
        if (std::none_of(pads_.begin(), pads_.end(),
                         [id = ids[i]](SDL_Gamepad* pad) { return SDL_GetGamepadID(pad) == id; })) {
          if (SDL_Gamepad* pad = SDL_OpenGamepad(ids[i])) pads_.push_back(pad);
        }
      }
      SDL_free(ids);
    }
    static constexpr std::pair<SDL_GamepadButton, uint16_t> kMap[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001},      {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004},    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008},
        {SDL_GAMEPAD_BUTTON_START, 0x0010},        {SDL_GAMEPAD_BUTTON_BACK, 0x0020},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},  {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200}, {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000},
        {SDL_GAMEPAD_BUTTON_EAST, 0x2000},         {SDL_GAMEPAD_BUTTON_WEST, 0x4000},
        {SDL_GAMEPAD_BUTTON_NORTH, 0x8000}};
    uint16_t bits = 0;
    for (SDL_Gamepad* pad : pads_) {
      for (const auto& [button, bit] : kMap) {
        if (SDL_GetGamepadButton(pad, button)) bits |= bit;
      }
      const int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
      const int y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
      if (y < -20000) bits |= 0x0001;
      if (y > 20000) bits |= 0x0002;
      if (x < -20000) bits |= 0x0004;
      if (x > 20000) bits |= 0x0008;
    }
    return bits;
  }

 private:
  std::vector<SDL_Gamepad*> pads_;
};

constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeftPad = 0x0004, kRightPad = 0x0008, kBack = 0x0020, kRB = 0x0200, kStart = 0x0010, kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000, kLB = 0x0100;

// Mockup colors: black and green (kBlue ended up as the light green of the labels).
const ImU32 kOrange = IM_COL32(224, 164, 58, 255);
const ImU32 kBlue = IM_COL32(127, 207, 147, 255);
const ImU32 kAccent = IM_COL32(242, 186, 52, 255);
const ImU32 kAccentText = IM_COL32(252, 214, 96, 255);
const ImU32 kPrimary = IM_COL32(120, 90, 20, 255);
const ImU32 kBad = IM_COL32(240, 149, 149, 255);
const ImU32 kPlate = IM_COL32(9, 16, 38, 250);
const ImU32 kDim = IM_COL32(0, 0, 0, 140);
const ImU32 kRowIdle = IM_COL32(20, 30, 60, 255);
const ImU32 kRowChosen = IM_COL32(58, 48, 30, 255);
const ImU32 kEdge = IM_COL32(72, 84, 120, 255);
const ImU32 kLine = IM_COL32(40, 52, 88, 255);
const ImU32 kFree = IM_COL32(96, 96, 96, 255);
const ImU32 kName = IM_COL32(232, 232, 232, 255);
const ImU32 kQuiet = IM_COL32(154, 154, 154, 255);
const ImU32 kOnline = IM_COL32(95, 208, 122, 255);

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Muted players (this computer only): one name per line in muted.txt in the settings folder.
std::set<std::string>& Muted() {
  static std::set<std::string> muted = [] {
    std::set<std::string> names;
    std::ifstream in(g_dir / "muted.txt");
    for (std::string line; std::getline(in, line);) {
      line = Trim(line);
      if (!line.empty()) names.insert(Lower(line));
    }
    return names;
  }();
  return muted;
}

bool IsMuted(const std::string& name) { return Muted().count(Lower(name)) != 0; }

void SaveMuted() {
  std::ofstream out(g_dir / "muted.txt", std::ios::trunc);
  for (const auto& n : Muted()) out << n << "\n";
}

std::string MutedMark(const std::string& name) { return IsMuted(name) ? " (muted)" : ""; }

bool IsMe(const std::string& name) { return Lower(name) == Lower(Cfg().user); }

// Panel tabs.
constexpr int kTabRoom = 0, kTabFriends = 1, kTabRecent = 2;

enum class Kind {
  kInvite, kRequest, kMate, kFriend, kRecent, kBlocked, kAdd,
  kRoomInvite, kMember, kChat, kAccess, kLeave
};

struct Row {
  Kind kind;
  std::string who;
  std::string label;
  std::string tag;
  ImU32 tag_color;
  bool online = false;   // friends: online
  bool in_room = false;  // friends: has a room you can join
};

std::string FriendTag(const Friend& f) {
  if (!f.online) return "OFFLINE";
  if (f.state == "partida") return "IN MATCH";
  if (f.state == "buscando") return "SEARCHING";
  if (f.state == "sala" || f.in_room) return "IN ROOM";
  return "ONLINE";
}

std::vector<Row> Rows(const Snapshot& s, int tab) {
  std::vector<Row> rows;
  if (!s.loaded) return rows;
  if (tab == kTabRoom) {
    for (const auto& n : s.room_invites) {
      rows.push_back({Kind::kRoomInvite, n, n + " invites you to their room", "INVITE", kOrange});
    }
    if (s.in_room) {
      for (const auto& m : s.members) {
        const std::string label = m.name + (IsMe(m.name) ? " (you)" : MutedMark(m.name));
        rows.push_back({Kind::kMember, m.name, label, m.leader ? "LEADER" : (m.online ? "ONLINE" : "OFFLINE"),
                        m.leader ? kOrange : (m.online ? kOnline : kQuiet)});
      }
      if (s.room_access_known) {
        // who = the action that flips it
        rows.push_back({Kind::kAccess, s.room_private ? "sala_publica" : "sala_privada", "Room access",
                        s.room_private ? "PRIVATE" : "PUBLIC", s.room_private ? kOrange : kOnline});
      }
      rows.push_back({Kind::kLeave, "", "Leave the room", "LEAVE", kQuiet});
    }
    if (s.in_room) rows.push_back({Kind::kChat, "", "Write a message", "CHAT", kBlue});
    return rows;
  }
  if (tab == kTabRecent) {
    for (const auto& n : s.recent) rows.push_back({Kind::kRecent, n, n + MutedMark(n) + " (played with you)", "ADD", kBlue});
    for (const auto& n : s.blocked) rows.push_back({Kind::kBlocked, n, n + " (blocked)", "UNBLOCK", kQuiet});
    return rows;
  }
  for (const auto& n : s.invites) {
    rows.push_back({Kind::kInvite, n, n + " invites you to play",
                    "INVITE", kOrange});
  }
  for (const auto& n : s.requests) rows.push_back({Kind::kRequest, n, n + " wants to be your friend", "REQUEST", kBlue});
  if (!s.mate.empty()) {
    rows.push_back({Kind::kMate, s.mate, "Match with " + s.mate, s.ready ? "READY" : "WAITING",
                    s.ready ? kOnline : kQuiet});
  }
  for (const auto& f : s.friends) {
    Row row{Kind::kFriend, f.name, f.name + MutedMark(f.name), FriendTag(f), f.online ? kOnline : kQuiet};
    row.online = f.online;
    row.in_room = f.in_room;
    rows.push_back(std::move(row));
  }
  rows.push_back({Kind::kAdd, "", "Add a friend", "KEYBOARD", kQuiet});
  return rows;
}

std::string Hint(const Row& row, bool leader) {
  switch (row.kind) {
    case Kind::kBlocked: return "A / Enter: unblock";
    case Kind::kInvite:
    case Kind::kRequest: return "A / Enter: accept     X / Del: decline";
    case Kind::kMate: return "A / Enter: cancel the match";
    case Kind::kFriend:
      return row.in_room ? "A: invite to play   X: join room   Start: invite to room   RB / T: message"
                         : "A: invite to play   X / Start: invite to room   RB / T: message";
    case Kind::kRecent: return "A / Enter: send friend request";
    case Kind::kAdd: return "A / Enter: type their username";
    case Kind::kRoomInvite: return "A / Enter: accept     X / Del: decline";
    case Kind::kMember: return leader && !IsMe(row.who) ? "X / Del: kick from the room" : "";
    case Kind::kChat: return "A / Enter: write in the chat";
    case Kind::kAccess:
      if (!leader) return "Only the leader can change who can join";
      return row.who == "sala_privada" ? "Public: friends can join     A / Enter: make it private"
                                       : "Private: invitation only     A / Enter: make it public";
    case Kind::kLeave: return "A / Enter: leave the room";
  }
  return "";
}

// And Y to block / LB and M to mute: anyone but yourself.
bool CanBlock(const Row& row) {
  switch (row.kind) {
    case Kind::kFriend: case Kind::kRecent: case Kind::kRequest: case Kind::kInvite: case Kind::kMate:
    case Kind::kRoomInvite:
      return true;
    case Kind::kMember: return !IsMe(row.who);
    default: return false;
  }
}

bool CanMute(const Row& row) {
  switch (row.kind) {
    case Kind::kFriend: case Kind::kRecent: case Kind::kMate: return true;
    case Kind::kMember: return !IsMe(row.who);
    default: return false;
  }
}

// ---- On-screen keyboard (controller): 5 rows of 10. '#' = n with tilde, '~' = capitals. ASCII plus that letter only.
constexpr const char* kOskRows[5] = {"1234567890", "qwertyuiop", "asdfghjkl#", "zxcvbnm.,?", "~!-_:'()/+"};
const char* kEnye = "\xC3\xB1";
const char* kEnyeCap = "\xC3\x91";

std::string OskKey(int r, int c, bool caps) {
  const char ch = kOskRows[r][c];
  if (ch == '#') return caps ? kEnyeCap : kEnye;
  if (ch == '~') return "Aa";
  if (std::isalpha(static_cast<unsigned char>(ch))) return std::string(1, caps ? char(std::toupper(ch)) : ch);
  return std::string(1, ch);
}

// Last n bytes of s without cutting a UTF-8 character.
std::string Tail(const std::string& s, size_t n) {
  if (s.size() <= n) return s;
  size_t from = s.size() - n;
  while (from < s.size() && (static_cast<unsigned char>(s[from]) & 0xC0) == 0x80) ++from;
  return s.substr(from);
}

// Splits the text into lines of at most n bytes, breaking at spaces when possible.
std::vector<std::string> Wrap(const std::string& text, size_t n) {
  std::vector<std::string> out;
  std::string rest = text;
  while (rest.size() > n) {
    size_t cut = rest.rfind(' ', n);
    if (cut == std::string::npos || cut == 0) {
      cut = n;
      while (cut > 0 && (static_cast<unsigned char>(rest[cut]) & 0xC0) == 0x80) --cut;
    }
    out.push_back(rest.substr(0, cut));
    const size_t next = rest.find_first_not_of(' ', cut);
    rest.erase(0, next == std::string::npos ? rest.size() : next);
  }
  if (!rest.empty() || out.empty()) out.push_back(rest);
  return out;
}

class Social : public rex::ui::DialogBase {
 public:
  ~Social() override {
    Block(false);
    VoiceShutdown();
  }

  // Keeps the game's input until the buttons are released, so the B that closes doesn't
  // reach its menu.
  bool WantsExclusiveInput() const override { return open_ || draining_ || !asking_.empty(); }

  bool Draw(ImGuiIO& io) override {
    g_account = net::Saved();
    if (g_account.server.empty()) return true;  // no online: as if it weren't there
    const Snapshot snap = net::Get();
    for (const auto& [from, text] : net::TakeDirect()) {  // private message: a notice
      last_direct_[from] = text;
      Toast(from + ": " + text);
    }
    const uint16_t buttons = pads_.Buttons();

    VoiceMuted(std::vector<std::string>(Muted().begin(), Muted().end()));
    VoiceDraw(io, buttons, snap.in_room ? snap.room_id : 0);

    in_room_ = snap.in_room;
    leader_ = snap.in_room && IsMe(snap.room_leader);
    if (snap.room_id != room_seen_) {  // joined a room (or was removed): show the Room tab
      if (snap.room_id != 0 && open_) tab_ = kTabRoom, chosen_ = 0, typing_ = false;
      room_seen_ = snap.room_id;
    }
    if (typing_ && chat_target_ && dm_to_.empty() && !in_room_) typing_ = false;
    net::SetFast(open_ && (tab_ == kTabRoom || in_room_));
    const std::vector<Row> rows = Rows(snap, tab_);
    chosen_ = rows.empty() ? 0 : std::clamp(chosen_, 0, int(rows.size()) - 1);
    editions_ = snap.editions;
    Pending(snap);
    Pad(rows, buttons);
    if (asking_.empty()) Keyboard(rows);
    Notice(io, snap);
    if (open_) Paint(io, snap, rows);
    if (!asking_.empty()) Question(io);
    Block(WantsExclusiveInput());
    return true;  // never removed
  }

 private:
  void Block(bool on) {
    if (on == blocked_) return;
    if (rex::hid::IInputSystem* input = Input()) {
      on ? input->AcquireUIBlock() : input->ReleaseUIBlock();
      blocked_ = on;
    }
  }

  void Toast(const std::string& text) {
    toast_ = text;
    toast_until_ = ImGui::GetTime() + 8.0;
  }

  // The invitations not yet answered.
  void Pending(const Snapshot& snap) {
    if (!snap.loaded) return;
    const auto has = [](const std::vector<std::string>& list, const std::string& n) {
      return std::find(list.begin(), list.end(), n) != list.end();
    };
    for (auto it = answered_.begin(); it != answered_.end();) it = has(snap.invites, *it) ? std::next(it) : answered_.erase(it);
    for (auto it = answered_room_.begin(); it != answered_room_.end();) {
      it = has(snap.room_invites, *it) ? std::next(it) : answered_room_.erase(it);
    }
    for (const auto& [n, number] : snap.invite_n) {  // invited again: ask again
      if (invite_numbers_[n] != number) invite_numbers_[n] = number, answered_.erase(n);
    }
    pending_.clear();
    for (const auto& n : snap.invites) {
      if (answered_.count(n)) continue;
      pending_ = n;
      break;
    }
    pending_room_.clear();
    for (const auto& n : snap.room_invites) {
      if (answered_room_.count(n)) continue;
      pending_room_ = n;
      break;
    }
    if (!asking_.empty() && !has(asking_room_ ? snap.room_invites : snap.invites, asking_)) {
      asking_.clear();  // withdrawn
      draining_ = true;
    }
  }

  // Back+X or F8: the question if there is an invitation, else the window.
  void Request() {
    if (!asking_.empty()) return;
    const std::string& who = !pending_.empty() ? pending_ : pending_room_;
    if (who.empty()) return Open();
    asking_room_ = pending_.empty();
    asking_ = who;
    yes_ = true;
    asked_at_ = ImGui::GetTime();
  }

  void AcceptInvite(const std::string& who) {
    net::Send("aceptar", who);
    Toast("To join " + who + ": ONLINE > QUICK MATCH > SEARCH");
  }

  void Answer(bool yes) {
    if (asking_room_) {
      net::Send(yes ? "sala_aceptar" : "sala_rechazar", asking_);
      answered_room_.insert(asking_);
      if (yes) Open(), tab_ = kTabRoom;
    } else {
      yes ? AcceptInvite(asking_) : net::Send("ignorar", asking_);
      answered_.insert(asking_);
    }
    asking_.clear();
    draining_ = true;
  }

  // Half a second ignored: an A meant for the game's menu doesn't accept by accident.
  bool Armed() const { return ImGui::GetTime() - asked_at_ > 0.5; }

  void Question(ImGuiIO& io) {
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float s = fit.s;
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, kDim);
    dl->AddRectFilled(fit.at(230, 230), fit.at(1050, 490), kPlate, 10.0f * s);
    dl->AddRect(fit.at(230, 230), fit.at(1050, 490), kAccent, 10.0f * s, 0, 3.0f * s);
    Text(dl, fit, DisplayFont(), 15, 640, 246, kQuiet, "SERVER OPENJAM", 1);
    Text(dl, fit, DisplayFont(), 26, 640, 284, kName,
         asking_room_ ? asking_ + " invites you to their room" : asking_ + " invites you to play", 1);
    Text(dl, fit, TextFont(), 16, 640, 338, kQuiet, asking_room_ ? "Do you want to join?" : "Do you want to play?", 1);
    const auto button = [&](float left, const char* label, bool value) {
      const ImVec2 a = fit.at(left, 380), b = fit.at(left + 200, 434);
      const bool over = io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= a.y && io.MousePos.y < b.y;
      if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) yes_ = value;
      const bool here = yes_ == value;
      dl->AddRectFilled(a, b, here ? kRowChosen : kRowIdle, 4.0f * s);
      dl->AddRect(a, b, here ? kAccent : kEdge, 4.0f * s, 0, (here ? 3.0f : 1.0f) * s);
      Text(dl, fit, DisplayFont(), 22, left + 100, 389, kName, label, 1);
      return over && ImGui::IsMouseClicked(0);
    };
    const bool clicked_yes = button(420, "Accept", true);
    const bool clicked_no = button(660, "Decline", false);
    Text(dl, fit, TextFont(), 14, 640, 450, kQuiet, "A / Enter: choose     B / Esc: decline", 1);
    const auto hit = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    if (hit(ImGuiKey_LeftArrow)) yes_ = true;
    if (hit(ImGuiKey_RightArrow)) yes_ = false;
    if (!Armed()) return;
    if (clicked_yes) return Answer(true);
    if (clicked_no) return Answer(false);
    if (hit(ImGuiKey_Enter) || hit(ImGuiKey_KeypadEnter)) return Answer(yes_);
    if (hit(ImGuiKey_Escape)) return Answer(false);
  }

  // A short notice when something arrives and the window is closed.
  void Notice(ImGuiIO& io, const Snapshot& snap) {
    const double now = ImGui::GetTime();
    {
      std::lock_guard lock(g_notice_mutex);
      if (!g_notice.empty()) Toast(g_notice), g_notice.clear();
    }
    for (const auto& answer : net::TakeAnswers()) Toast(answer);
    // One device per account: open the window once, to ask what to do.
    loaded_ = snap.loaded;
    elsewhere_ = snap.elsewhere;
    in_match_ = snap.elsewhere_in_match;
    if (!snap.elsewhere && snap.state == net::State::kSignedIn) asked_elsewhere_ = false;
    if (snap.elsewhere && !asked_elsewhere_) {
      asked_elsewhere_ = true;
      if (!open_) Open();
    }
    if (snap.loaded) {
      std::set<std::string> present;
      const auto news = [&](const std::string& key, const std::string& text) {
        present.insert(key);
        if (!seen_.count(key)) Toast(text);
      };
      for (const auto& n : snap.invites) {
        const auto number = snap.invite_n.find(n);
        news("I" + n + "#" + std::to_string(number == snap.invite_n.end() ? 0u : number->second),
             n + " invites you to play");
      }
      for (const auto& n : snap.room_invites) news("Q" + n, n + " invites you to their room");
      for (const auto& n : snap.requests) news("S" + n, n + " wants to be your friend");
      if (snap.ready) {
        news("P" + snap.mate, snap.invited_mate ? snap.mate + " accepted: host with QUICK MATCH > SEARCH, then X"
                                                : "Match with " + snap.mate + ": ONLINE > QUICK MATCH > SEARCH");
      }
      seen_ = std::move(present);
    }
    // Once a run, on picking ONLINE: how to open this window.
    if (!hinted_ && tb2::online::Active()) {
      hinted_ = true;
      if (now >= toast_until_) Toast("Friends, chat rooms and voice"), toast_until_ = now + 12.0;
    }
    if (open_ || !asking_.empty()) return;
    // An invitation not answered yet stays up, except during a match.
    std::string line = now < toast_until_ ? toast_ : std::string();
    const bool pending = !pending_.empty() || !pending_room_.empty();
    if (line.empty() && pending && !tb2::online::MatchLinkUp()) {
      line = !pending_.empty() ? pending_ + " invites you to play" : pending_room_ + " invites you to their room";
    }
    if (line.empty()) return;
    const std::string how = line.find(" invites you") != std::string::npos ||
                                    line.find(" wants to be your friend") != std::string::npos
                                ? "Press Back + X to answer (F8 on keyboard)"
                                : "Press Back + X to open SERVER OPENJAM (F8 on keyboard)";
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float widest = std::max(Width(fit, DisplayFont(), 20, line), Width(fit, TextFont(), 14, how));
    const float half = std::clamp(widest * 0.5f + 20.0f, 270.0f, 630.0f);
    dl->AddRectFilled(fit.at(640 - half, 18), fit.at(640 + half, 82), kPlate, 8.0f * fit.s);
    dl->AddRect(fit.at(640 - half, 18), fit.at(640 + half, 82), kAccent, 8.0f * fit.s, 0, 2.0f * fit.s);
    Text(dl, fit, DisplayFont(), 20, 640, 24, kName, line, 1);
    Text(dl, fit, TextFont(), 14, 640, 54, kQuiet, how, 1);
  }

  void Open() {
    open_ = true;
    typing_ = false;
    chosen_ = 0;
    tab_ = (in_room_ || !pending_room_.empty()) ? kTabRoom : kTabFriends;
    
  }

  void SetTab(int tab) {
    if (tab_ == tab) return;
    tab_ = tab;
    chosen_ = 0;
    typing_ = false;
    confirm_.clear();
  }

  void Shut() {
    open_ = false;
    typing_ = false;
  }

  void Move(int by, const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const int n = int(rows.size());
    chosen_ = (chosen_ + by + n) % n;
  }

  void Accept(const std::vector<Row>& rows) {
    if (!loaded_ && elsewhere_) {  // in a match it can't be taken: only try again
      if (in_match_)
        net::SignIn(net::Saved());
      else
        net::PlayHere();
      return;
    }
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    switch (row.kind) {
      case Kind::kInvite: AcceptInvite(row.who); break;
      case Kind::kRequest: net::Send("confirmar", row.who); break;
      case Kind::kMate: net::Send("cancelar", row.who); break;
      case Kind::kFriend: {
        if (!row.online) break;
        const auto game = editions_.find(row.who);
        if (game != editions_.end() && game->second != "The Bigs 2") {
          Toast(row.who + " is playing " + game->second + ", not The Bigs 2");
          break;
        }
        net::Send("invitar", row.who);
        break;
      }
      case Kind::kRecent: net::Send("buscar", row.who); break;
      case Kind::kBlocked: net::Send("desbloquear", row.who); break;
      case Kind::kAdd:
        StartTyping(false);
        break;
      case Kind::kRoomInvite: net::Send("sala_aceptar", row.who); break;
      case Kind::kMember: break;
      case Kind::kChat: StartTyping(true); break;
      case Kind::kAccess:
        if (leader_) net::Send(row.who, "");
        break;
      case Kind::kLeave: net::Send("sala_salir", ""); break;
    }
  }

  void StartTyping(bool chat) {
    typing_ = true;
    chat_target_ = chat;
    dm_to_.clear();
    typed_.clear();
    osk_r_ = 1, osk_c_ = 0;
  }

  // Second press of the same key on the same thing, within 4 s: confirms (kick).
  bool Confirm(const std::string& what) {
    const double now = ImGui::GetTime();
    if (confirm_ != what || now > confirm_until_) {
      confirm_ = what;
      confirm_until_ = now + 4.0;
      return false;
    }
    confirm_.clear();
    return true;
  }

  // RB / T: private message to the selected friend.
  void DirectMessage(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (row.kind != Kind::kFriend || !row.online) return;
    StartTyping(true);
    dm_to_ = row.who;
  }

  // Start / I: invite to the room (with no room, the server creates one with you as leader).
  void RoomInvite(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (row.kind == Kind::kFriend) net::Send("sala_invitar", row.who);
  }

  // Y: block (asked twice); LB / M: mute or unmute the other player.
  void BlockKey(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (!CanBlock(row)) return;
    const double now = ImGui::GetTime();
    if (block_ask_ != row.who || now > block_until_) {
      block_ask_ = row.who;
      block_until_ = now + 4.0;
      return;
    }
    net::Send("bloquear", row.who);
    block_ask_.clear();
  }

  void MuteKey(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (!CanMute(row)) return;
    const std::string key = Lower(row.who);
    if (!Muted().erase(key)) Muted().insert(key);
    SaveMuted();
  }

  // X / Del: decline; on a friend, join their room (if they have one) or invite them to yours; on a member,
  // kick them (leader only, asked twice).
  void Reject(const std::vector<Row>& rows) {
    if (rows.empty()) return;
    const Row& row = rows[size_t(chosen_)];
    if (row.kind == Kind::kInvite) net::Send("ignorar", row.who);
    if (row.kind == Kind::kRequest) net::Send("rechazar", row.who);
    if (row.kind == Kind::kRoomInvite) net::Send("sala_rechazar", row.who);
    if (row.kind == Kind::kFriend) net::Send(row.in_room ? "sala_unirse" : "sala_invitar", row.who);
    if (row.kind == Kind::kMember && leader_ && !IsMe(row.who) && Confirm("k" + row.who)) {
      net::Send("sala_expulsar", row.who);
    }
  }

  void Pad(const std::vector<Row>& rows, uint16_t buttons) {
    const uint16_t pressed = uint16_t(buttons & ~last_);
    last_ = buttons;
    const bool combo = (buttons & kBack) && (buttons & kX);
    const bool combo_now = combo && !last_combo_;
    last_combo_ = combo;
    if (draining_ && !buttons && !ImGui::IsKeyDown(ImGuiKey_Enter) && !ImGui::IsKeyDown(ImGuiKey_Escape) &&
        !ImGui::IsMouseDown(0)) {
      draining_ = false;
    }
    if (combo_now) {
      if (open_) {
        Shut();
        draining_ = true;
      } else {
        Request();
      }
      return;
    }
    if (combo) return;
    if (!asking_.empty()) {
      if (pressed & (kUp | kLeftPad)) yes_ = true;
      if (pressed & (kDown | kRightPad)) yes_ = false;
      if (Armed() && (pressed & kA)) Answer(yes_);
      else if (Armed() && (pressed & kB)) Answer(false);
      return;
    }
    if (!open_) return;
    if (pressed & kB) {  // Back alone is left for the Back+X combo
      if (typing_) {
        typing_ = false;
      } else {
        Shut();
        draining_ = true;
      }
      return;
    }
    if (typing_) {
      OskPad(pressed);
      return;
    }
    if (pressed & kLeftPad) SetTab((tab_ + 2) % 3);
    if (pressed & kRightPad) SetTab((tab_ + 1) % 3);
    if (pressed & kUp) Move(-1, rows);
    if (pressed & kDown) Move(1, rows);
    if (pressed & kA) Accept(rows);
    if (pressed & kX) Reject(rows);
    if (pressed & kY) BlockKey(rows);
    if (pressed & kLB) MuteKey(rows);
    if (pressed & kStart) RoomInvite(rows);
    if (pressed & kRB) DirectMessage(rows);
  }

  // On-screen keyboard: D-pad moves, A types the key, X erases, Y space, Start sends, B goes back.
  void OskPad(uint16_t pressed) {
    if (pressed & kUp) osk_r_ = (osk_r_ + 4) % 5;
    if (pressed & kDown) osk_r_ = (osk_r_ + 1) % 5;
    if (pressed & kLeftPad) osk_c_ = (osk_c_ + 9) % 10;
    if (pressed & kRightPad) osk_c_ = (osk_c_ + 1) % 10;
    if (pressed & kA) OskPress(osk_r_, osk_c_);
    if (pressed & kX) Backspace();
    if (pressed & kY) AddText(" ");
    if (pressed & kStart) Submit();
  }

  void OskPress(int r, int c) {
    if (kOskRows[r][c] == '~') {
      caps_ = !caps_;
      return;
    }
    AddText(OskKey(r, c, caps_));
  }

  // One character (printable ASCII or n with tilde). A user name only takes letters, digits and _.
  void AddText(const std::string& s) {
    if (s.empty()) return;
    if (!chat_target_) {
      if (s.size() != 1 || !(std::isalnum(static_cast<unsigned char>(s[0])) || s[0] == '_')) return;
      if (typed_.size() < 15) typed_ += s;
      return;
    }
    const bool enye = s == kEnye || s == kEnyeCap;
    if (!enye && (s.size() != 1 || s[0] < 32 || s[0] > 126)) return;
    if (s == " " && (typed_.empty() || typed_.back() == ' ')) return;  // no double or leading spaces
    if (typed_.size() + s.size() <= 120) typed_ += s;
  }

  void Backspace() {
    while (!typed_.empty() && (static_cast<unsigned char>(typed_.back()) & 0xC0) == 0x80) typed_.pop_back();
    if (!typed_.empty()) typed_.pop_back();
  }

  void Submit() {
    if (!dm_to_.empty()) {
      if (typed_.find_first_not_of(' ') == std::string::npos) return;
      net::Send("mensaje", dm_to_, typed_);
      typed_.clear();
      typing_ = false;
    } else if (chat_target_) {
      if (!in_room_ || typed_.find_first_not_of(' ') == std::string::npos) return;
      net::Send("sala_chat", "", typed_);
      typed_.clear();  // the keyboard stays open to keep chatting
    } else if (typed_.size() >= 3) {
      net::Send("buscar", typed_);
      typing_ = false;
    }
  }

  void Keyboard(const std::vector<Row>& rows) {
    const auto hit = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    if (hit(ImGuiKey_F8)) {
      open_ ? Shut() : Request();
      return;
    }
    if (!open_) return;
    const bool enter = hit(ImGuiKey_Enter) || hit(ImGuiKey_KeypadEnter);
    if (typing_) {
      // Keys are read directly, without text input: letters, digits, space and ASCII symbols.
      // (The n with tilde only comes from the on-screen keyboard.) In a user name, "-" types "_".
      const bool shift = ImGui::GetIO().KeyShift;
      for (int i = 0; i < 26; ++i) {
        if (hit(ImGuiKey(ImGuiKey_A + i))) AddText(std::string(1, char((chat_target_ && shift ? 'A' : 'a') + i)));
      }
      for (int i = 0; i < 10; ++i) {
        const bool pad_key = hit(ImGuiKey(ImGuiKey_Keypad0 + i));
        if (hit(ImGuiKey(ImGuiKey_0 + i)) || pad_key) {
          AddText(std::string(1, (shift && chat_target_ && !pad_key) ? ")!@#$%^&*("[i] : char('0' + i)));
        }
      }
      if (hit(ImGuiKey_Minus)) AddText(std::string(1, (!chat_target_ || shift) ? '_' : '-'));
      if (chat_target_) {
        if (hit(ImGuiKey_Space)) AddText(" ");
        if (hit(ImGuiKey_Period)) AddText(".");
        if (hit(ImGuiKey_Comma)) AddText(",");
        if (hit(ImGuiKey_Slash)) AddText(shift ? "?" : "/");
        if (hit(ImGuiKey_Semicolon)) AddText(shift ? ":" : ";");
        if (hit(ImGuiKey_Apostrophe)) AddText(shift ? "\"" : "'");
        if (hit(ImGuiKey_Equal)) AddText(shift ? "+" : "=");
      }
      if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) Backspace();
      if (hit(ImGuiKey_Escape)) typing_ = false;
      if (enter) Submit();
      return;
    }
    if (hit(ImGuiKey_Escape)) Shut();
    if (hit(ImGuiKey_LeftArrow)) SetTab((tab_ + 2) % 3);
    if (hit(ImGuiKey_RightArrow) || hit(ImGuiKey_Tab)) SetTab((tab_ + 1) % 3);
    if (hit(ImGuiKey_UpArrow)) Move(-1, rows);
    if (hit(ImGuiKey_DownArrow)) Move(1, rows);
    if (hit(ImGuiKey_Delete)) Reject(rows);
    if (hit(ImGuiKey_Y)) BlockKey(rows);
    if (hit(ImGuiKey_M)) MuteKey(rows);
    if (hit(ImGuiKey_I)) RoomInvite(rows);
    if (hit(ImGuiKey_T)) DirectMessage(rows);
    if (enter) Accept(rows);
  }

  // The game's 1280x720 stage, fitted to the window.
  struct Fit {
    float s, x, y;
    ImVec2 at(float sx, float sy) const { return ImVec2(x + sx * s, y + sy * s); }
  };
  static Fit StageFit(const ImVec2& display) {
    const float s = (std::min)(display.x / 1280.0f, display.y / 720.0f);
    return {s, (display.x - 1280.0f * s) * 0.5f, (display.y - 720.0f * s) * 0.5f};
  }

  // Much bigger text than the mockup, to read it from the couch.
  static constexpr float kZoom = 1.2f;
  static constexpr float kKeyZoom = 1.5f;  // the on-screen keyboard's keys

  static void Text(ImDrawList* dl, const Fit& fit, ImFont* font, float size, float x, float y, ImU32 color,
                   const std::string& text, int align = 0, float zoom = kZoom) {
    float w = Width(fit, font, size, text, zoom);
    // A line of small text doesn't leave the panel: it gets narrower.
    const float limit = size <= 16 ? kPanel - 24 : 1000.0f;
    const float squeeze = w > limit ? limit / w : 1.0f;
    w *= squeeze;
    if (align) x -= align == 2 ? w : w * 0.5f;
    const float px = size * zoom * fit.s;
    y += size * (kKeyZoom - zoom) * 0.5f;  // centred where the bigger text was
    const std::string plain = Plain(text);
    if (gamefont::Width(Face(font), px * kGameCell, plain) >= 0) {
      gamefont::Draw(dl, Face(font), px * kGameCell, fit.at(x, y + size * zoom * (1 - kGameCell) * 0.5f), color, plain,
                     squeeze);
    } else {  // accented letters and such: the app's font
      dl->AddText(font, px, fit.at(x, y), color, text.c_str());
    }
  }

  // The game's lettering: Agency for titles and names, Bolt for the rest.
  static constexpr float kGameCell = 1.0f;
  static gamefont::Face Face(ImFont* font) {
    return font == DisplayFont() ? gamefont::Face::kAgency : gamefont::Face::kBolt;
  }
  static std::string Plain(std::string text) {
    for (size_t at; (at = text.find("\xC2\xB7")) != std::string::npos;) text.replace(at, 2, "-");
    return text;
  }

  // Mockup panel: a column on the right, with the game visible beside it.
  static constexpr float kPanel = 560.0f;

  static bool Over(const ImGuiIO& io, const ImVec2& a, const ImVec2& b) {
    return io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= a.y && io.MousePos.y < b.y;
  }

  static void Box(ImDrawList* dl, const Fit& fit, float x0, float y0, float x1, float y1, ImU32 fill, ImU32 edge,
                  float thick = 1.0f) {
    dl->AddRectFilled(fit.at(x0, y0), fit.at(x1, y1), fill, 4.0f * fit.s);
    dl->AddRect(fit.at(x0, y0), fit.at(x1, y1), edge, 4.0f * fit.s, 0, thick * fit.s);
  }

  static float Width(const Fit& fit, ImFont* font, float size, const std::string& text, float zoom = kZoom) {
    const float game = gamefont::Width(Face(font), size * zoom * fit.s * kGameCell, Plain(text));
    if (game >= 0) return game / fit.s;
    return font->CalcTextSizeA(size * zoom * fit.s, FLT_MAX, 0.0f, text.c_str()).x / fit.s;
  }

  // Small button aligned to the right at x1.
  static void Chip(ImDrawList* dl, const Fit& fit, float x1, float y, const std::string& text, ImU32 color) {
    if (text.empty()) return;
    const float w = Width(fit, TextFont(), 13, text) + 18.0f;
    Box(dl, fit, x1 - w, y, x1, y + 30, kRowIdle, kEdge);
    Text(dl, fit, TextFont(), 13, x1 - w * 0.5f, y + 3, color, text, 1);
  }

  static void Bars(ImDrawList* dl, const Fit& fit, float x, float y, bool on) {
    const float heights[3] = {on ? 8.0f : 4.0f, on ? 14.0f : 4.0f, on ? 10.0f : 4.0f};
    for (int k = 0; k < 3; ++k) {
      const float bx = x + 5.0f * float(k);
      dl->AddRectFilled(fit.at(bx, y + 14 - heights[k]), fit.at(bx + 3, y + 14), on ? kAccent : kEdge, fit.s);
    }
  }

  void Paint(ImGuiIO& io, const Snapshot& snap, const std::vector<Row>& rows) {
    const Fit fit = StageFit(io.DisplaySize);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float right = (io.DisplaySize.x - fit.x) / fit.s;
    const float top = -fit.y / fit.s, bottom = (io.DisplaySize.y - fit.y) / fit.s;
    const float left = right - kPanel, mid = left + kPanel * 0.5f;
    const double now = ImGui::GetTime();
    dl->AddRectFilled(fit.at(left, top), fit.at(right, bottom), kPlate);
    dl->AddLine(fit.at(left, top), fit.at(left, bottom), kEdge, fit.s);

    // Header
    const bool account = !Cfg().user.empty() && !Cfg().password.empty();
    Text(dl, fit, DisplayFont(), 19, left + 18, 4, kName, "SERVER OPENJAM");
    if (account) {
      Text(dl, fit, TextFont(), 14, left + 18, 36, snap.loaded ? kAccentText : kQuiet,
           Cfg().user + (snap.loaded ? " \xC2\xB7 online" : " \xC2\xB7 connecting"));
    }
    const int voice = VoiceState();
    if (voice >= 0) {
      Chip(dl, fit, right - 18, 16, voice == 0 ? "Mic on" : voice == 1 ? "Mic off" : "Voice off",
           voice == 0 ? kAccentText : kBad);
      Text(dl, fit, TextFont(), 11, right - 44 - Width(fit, TextFont(), 13, "Voice off"), 21, kQuiet, "R3", 2);
    }
    dl->AddLine(fit.at(left, 62), fit.at(right, 62), kLine, fit.s);

    if (!account || !snap.loaded) {
      if (!account) {
        Text(dl, fit, TextFont(), 18, mid, 320, kName, "Your account is missing.", 1);
        Text(dl, fit, TextFont(), 14, mid, 350, kQuiet, "Set user= and password= in config/openjam_online.ini", 1);
      } else if (snap.elsewhere) {
        Text(dl, fit, TextFont(), 18, mid, 320, kName, "THIS ACCOUNT IS ALREADY PLAYING", 1);
        Text(dl, fit, TextFont(), 14, mid, 350, kQuiet,
             snap.elsewhere_in_match ? "It is in a match on another device." : "It is in use on another device.", 1);
        Text(dl, fit, TextFont(), 16, mid, 390, kName,
             snap.elsewhere_in_match ? "A / Enter: try again" : "A / Enter: play here", 1);
      } else {
        Text(dl, fit, TextFont(), 16, mid, 330, kQuiet, snap.error.empty() ? "Connecting..." : snap.error, 1);
      }
      Text(dl, fit, TextFont(), 14, mid, 698, kQuiet, "B / Esc: close", 1);
      return;
    }

    // Tabs
    const char* tab_names[3] = {"Room", "Friends", "Recent"};
    const size_t badge[3] = {snap.room_invites.size(), snap.invites.size() + snap.requests.size(), 0};
    const float tab_w = kPanel / 3.0f;
    for (int i = 0; i < 3; ++i) {
      const float x0 = left + float(i) * tab_w;
      const bool here = i == tab_;
      if (Over(io, fit.at(x0, 62), fit.at(x0 + tab_w, 96)) && ImGui::IsMouseClicked(0)) SetTab(i);
      if (here) {
        dl->AddRectFilled(fit.at(x0, 63), fit.at(x0 + tab_w, 96), kRowIdle);
        dl->AddRectFilled(fit.at(x0, 94), fit.at(x0 + tab_w, 96), kAccent);
      }
      std::string label = tab_names[i];
      if (badge[i]) label += " (" + std::to_string(badge[i]) + ")";
      Text(dl, fit, DisplayFont(), 15, x0 + tab_w * 0.5f, 67, here ? kAccentText : kQuiet, label, 1);
    }
    dl->AddLine(fit.at(left, 96), fit.at(right, 96), kLine, fit.s);

    if (typing_) {
      if (chat_target_) {
        PaintChat(dl, fit, snap, left, right, 104, 420);
      } else {
        Text(dl, fit, TextFont(), 14, left + 18, 104, kQuiet, "Add a friend");
      }
      PaintKeyboard(io, dl, fit, left, right, 428);
    } else {
      if (tab_ == kTabRoom) {
        PaintRoom(dl, fit, snap, rows, left, right);
      } else {
        PaintList(dl, fit, snap, rows, left, right);
      }
      if (snap.in_room) {
        dl->AddLine(fit.at(left, 444), fit.at(right, 444), kLine, fit.s);
        PaintChat(dl, fit, snap, left, right, 450, 604);
        PaintInput(io, dl, fit, rows, left, right);
      }
    }

    if (snap.message_seq != message_seq_) {
      message_seq_ = snap.message_seq;
      message_until_ = now + 6.0;
    }
    if (now < message_until_) Text(dl, fit, TextFont(), 14, mid, 646, kOrange, snap.message, 1);

    if (typing_) {
      Text(dl, fit, TextFont(), 13, mid, 672, kQuiet, "A: type   X: delete   Y: space   Start: send   B: back", 1);
      Text(dl, fit, TextFont(), 13, mid, 694, kQuiet, "Keyboard: type, Enter sends, Esc goes back", 1);
      return;
    }
    if (rows.empty()) {
      Text(dl, fit, TextFont(), 13, mid, 694, kQuiet, "Left / Right: tabs     B / Esc: close", 1);
      return;
    }
    const Row& here = rows[size_t(chosen_)];
    const std::string hint = Hint(here, leader_);
    if (!hint.empty() && now >= message_until_) {
      const std::vector<std::string> parts = Wrap(hint, 56);
      for (size_t i = 0; i < parts.size() && i < 2; ++i) {
        Text(dl, fit, TextFont(), 13, mid, 649 + float(i) * 22, kName, parts[i], 1);
      }
    }
    if (block_ask_ == here.who && now < block_until_ && CanBlock(here)) {
      Text(dl, fit, TextFont(), 13, mid, 694, kOrange, "Press Y again to block " + here.who, 1);
    } else if (confirm_ == "k" + here.who && now < confirm_until_ && here.kind == Kind::kMember) {
      Text(dl, fit, TextFont(), 13, mid, 694, kOrange, "Press X again to kick " + here.who, 1);
    } else {
      std::string keys;
      if (CanBlock(here)) keys += "Y: block     ";
      if (CanMute(here)) keys += "LB / M: mute     ";
      Text(dl, fit, TextFont(), 13, mid, 694, kQuiet, keys + "B / Esc: close", 1);
    }
  }

  // Room tab: invitations and members, free places and the row of buttons.
  void PaintRoom(ImDrawList* dl, const Fit& fit, const Snapshot& snap, const std::vector<Row>& rows, float left,
                 float right) {
    constexpr int kSlots = 6;
    constexpr float kFirst = 130, kPitch = 45;
    std::vector<int> list, buttons;
    for (int i = 0; i < int(rows.size()); ++i) {
      const Kind k = rows[size_t(i)].kind;
      if (k == Kind::kAccess || k == Kind::kLeave) {
        buttons.push_back(i);
      } else if (k != Kind::kChat) {
        list.push_back(i);
      }
    }
    if (snap.in_room) {
      Text(dl, fit, TextFont(), 13, left + 18, 104, kQuiet,
           "Room \xC2\xB7 " + std::to_string(snap.members.size()) + " of 8");
    }
    const int count = int(list.size());
    const int at = int(std::find(list.begin(), list.end(), chosen_) - list.begin());
    const int first = at < count ? std::clamp(at - kSlots / 2, 0, (std::max)(0, count - kSlots)) : 0;
    int drawn = 0;
    for (int n = first; n < count && drawn < kSlots; ++n, ++drawn) {
      const Row& row = rows[size_t(list[size_t(n)])];
      const float y = kFirst + float(drawn) * kPitch;
      if (list[size_t(n)] == chosen_) Box(dl, fit, left + 10, y, right - 10, y + 44, kRowChosen, kAccent, 2.0f);
      std::string name = row.who, sub, chip;
      ImU32 chip_color = kName;
      if (row.kind == Kind::kMember) {
        sub = row.tag == "LEADER" ? "Leader" : row.tag == "ONLINE" ? "Online" : "Offline";
        if (IsMe(row.who)) {
          sub += " \xC2\xB7 you";
        } else {
          chip = IsMuted(row.who) ? "Muted" : "Mute";
          if (IsMuted(row.who)) chip_color = kBad;
        }
      } else if (row.kind == Kind::kRoomInvite) {
        sub = "Invites you to their room";
        chip = "A Accept";
        chip_color = kAccentText;
      } else {  // any other row: its text and its label
        name = row.label;
        chip = row.tag;
      }
      Bars(dl, fit, left + 20, y + 15, row.kind == Kind::kMember && VoiceTalking(row.who));
      Text(dl, fit, DisplayFont(), 15, left + 46, y - 1, kName, name);
      Text(dl, fit, TextFont(), 11, left + 46, y + 24, row.tag == "LEADER" ? kAccentText : kQuiet, sub);
      Chip(dl, fit, right - 18, y + 7, chip, chip_color);
    }
    if (snap.in_room) {
      const int open_slots = (std::min)(kSlots - drawn, kSlots - int(snap.members.size()));
      for (int i = 0; i < open_slots; ++i) {
        const float y = kFirst + float(drawn + i) * kPitch;
        Text(dl, fit, TextFont(), 13, left + 46, y + 10, kFree, "Open slot");
        dl->AddLine(fit.at(left + 18, y + 44), fit.at(right - 18, y + 44), kLine, fit.s);
      }
    } else {
      const float y = kFirst + float(drawn) * kPitch + 12, mid = (left + right) * 0.5f;
      Text(dl, fit, TextFont(), 16, mid, y, kName, "You are not in a room.", 1);
      Text(dl, fit, TextFont(), 13, mid, y + 36, kQuiet, "Friends tab: X or Start invites a friend", 1);
      Text(dl, fit, TextFont(), 13, mid, y + 60, kQuiet, "to your room (it is created for you).", 1);
      Text(dl, fit, TextFont(), 13, mid, y + 94, kQuiet, "If a friend is in a public room, X joins it.", 1);
    }
    const float width = (kPanel - 36 - 12) / 3.0f;
    for (size_t n = 0; n < buttons.size(); ++n) {
      const Row& row = rows[size_t(buttons[n])];
      const float x = left + 18 + float(n) * (width + 6);
      const bool here = buttons[n] == chosen_;
      const std::string label = row.kind == Kind::kAccess  ? "Access: " + row.tag
                                : std::string("Leave room");
      Box(dl, fit, x, 405, x + width, 440, here ? kRowChosen : kRowIdle, here ? kAccent : kEdge, here ? 2.0f : 1.0f);
      Text(dl, fit, TextFont(), 13, x + width * 0.5f, 411, kName, label, 1);
    }
  }

  // Friends and Recent tabs: status dot, name and the button for what it does.
  void PaintList(ImDrawList* dl, const Fit& fit, const Snapshot& snap, const std::vector<Row>& rows, float left,
                 float right) {
    const int visible = snap.in_room ? 5 : 8;
    constexpr float kFirst = 104, kPitch = 66;
    const int count = int(rows.size());
    const int first = std::clamp(chosen_ - visible / 2, 0, (std::max)(0, count - visible));
    for (int i = first; i < (std::min)(count, first + visible); ++i) {
      const Row& row = rows[size_t(i)];
      const float y = kFirst + float(i - first) * kPitch;
      if (i == chosen_) Box(dl, fit, left + 10, y, right - 10, y + 64, kRowChosen, kAccent, 2.0f);
      dl->AddLine(fit.at(left + 18, y + 65), fit.at(right - 18, y + 65), kLine, fit.s);
      if (row.kind == Kind::kAdd) {
        Text(dl, fit, DisplayFont(), 15, (left + right) * 0.5f, y + 18, kAccentText, row.label, 1);
        continue;
      }
      std::string name = row.who, sub, chip;
      ImU32 dot = kAccent;
      switch (row.kind) {
        case Kind::kInvite:  // the label says whether it is to play or to their Online Arena
          sub = row.label.find("their game") != std::string::npos ? "Invites you to their game" : "Invites you to play";
          chip = "A Accept";
          dot = kOrange;
          break;
        case Kind::kRequest: sub = "Wants to be your friend"; chip = "A Accept"; dot = kOrange; break;
        case Kind::kMate:
          sub = row.tag == "READY" ? "Match ready" : "Waiting to play";
          chip = "A Cancel";
          break;
        case Kind::kFriend:
          sub = row.tag == "IN MATCH"    ? "In match"
                : row.tag == "SEARCHING" ? "Searching"
                : row.tag == "IN ROOM"   ? "In room"
                : row.online             ? "Online"
                                         : "Offline";
          chip = row.in_room ? "X Join" : row.online ? "A Invite" : "";
          dot = !row.online ? kFree : row.tag == "IN MATCH" ? kOrange : kAccent;
          break;
        case Kind::kRecent: sub = "Played with you"; chip = "A Add"; dot = kEdge; break;
        case Kind::kBlocked: sub = "Blocked"; chip = "A Unblock"; dot = kBad; break;
        default: name = row.label; chip = row.tag; break;
      }
      if (row.kind != Kind::kBlocked && IsMuted(row.who)) sub += " \xC2\xB7 muted";
      dl->AddCircleFilled(fit.at(left + 26, y + 32), 6.0f * fit.s, dot);
      if (const auto e = snap.editions.find(row.who); e != snap.editions.end() && e->second != "The Bigs 2") name += "  \xC2\xB7  " + e->second;
      if (const auto m = last_direct_.find(row.who); m != last_direct_.end()) {
        sub = "Says: " + (m->second.size() > 44 ? Tail(m->second, 44) : m->second);
      }
      Text(dl, fit, DisplayFont(), 15, left + 42, y + 5, row.online || row.kind != Kind::kFriend ? kName : kQuiet,
           name);
      Text(dl, fit, TextFont(), 12, left + 42, y + 36, kQuiet, sub);
      Chip(dl, fit, right - 18, y + 17, chip, kAccentText);
    }
    if (tab_ == kTabRecent && count == 0) {
      Text(dl, fit, TextFont(), 15, (left + right) * 0.5f, kFirst + 20, kQuiet, "Nobody yet.", 1);
    }
  }

  // The text box at the bottom: it is the Room tab's "Write a message" row.
  void PaintInput(ImGuiIO& io, ImDrawList* dl, const Fit& fit, const std::vector<Row>& rows, float left,
                  float right) {
    const bool room_tab = tab_ == kTabRoom;
    const bool here = room_tab && !rows.empty() && rows[size_t(chosen_)].kind == Kind::kChat;
    Box(dl, fit, left + 18, 610, right - 18, 640, kRowIdle, here ? kAccent : kEdge, here ? 2.0f : 1.0f);
    Text(dl, fit, TextFont(), 14, left + 28, 614, kQuiet, room_tab ? "Write a message" : "Write from the Room tab");
    if (!room_tab) return;
    Chip(dl, fit, right - 24, 610, "Keyboard", kName);
    if (Over(io, fit.at(left + 18, 610), fit.at(right - 18, 640)) && ImGui::IsMouseClicked(0)) StartTyping(true);
  }

  // On-screen keyboard (controller) with the line being typed; top = y of that line.
  void PaintKeyboard(ImGuiIO& io, ImDrawList* dl, const Fit& fit, float left, float right, float top) {
    Box(dl, fit, left + 18, top, right - 18, top + 30, kRowIdle, kAccent, 1.5f);
    if (typed_.empty()) {
      Text(dl, fit, TextFont(), 14, left + 28, top + 3, kQuiet,
           !dm_to_.empty() ? "Message to " + dm_to_ + "..."
           : chat_target_  ? std::string("Type a message...")
                           : std::string("Type your friend's username..."));
    } else {
      Text(dl, fit, TextFont(), 15, left + 28, top + 2, kName,
           (dm_to_.empty() ? std::string() : "To " + dm_to_ + ": ") + Tail(typed_, 34) + "_");
    }
    const float pitch_x = (kPanel - 36) / 10.0f, cell_w = pitch_x - 3, y0 = top + 38, pitch_y = 31, cell_h = 28;
    for (int r = 0; r < 5; ++r) {
      for (int c = 0; c < 10; ++c) {
        const float x = left + 19.5f + float(c) * pitch_x, y = y0 + float(r) * pitch_y;
        const bool over = Over(io, fit.at(x, y), fit.at(x + cell_w, y + cell_h));
        if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) osk_r_ = r, osk_c_ = c;
        const bool here = r == osk_r_ && c == osk_c_;
        const bool caps_key = kOskRows[r][c] == '~';
        Box(dl, fit, x, y, x + cell_w, y + cell_h, here ? kRowChosen : kRowIdle,
            here || (caps_key && caps_) ? kAccent : kEdge, here ? 2.0f : 1.0f);
        Text(dl, fit, DisplayFont(), 15, x + cell_w * 0.5f, y + 1, kName, OskKey(r, c, caps_), 1, kKeyZoom);
        if (over && ImGui::IsMouseClicked(0)) OskPress(r, c);
      }
    }
    // Mouse-only buttons (on a controller: Y, X, Start).
    const auto button = [&](float x0, float x1, const char* label, ImU32 fill) {
      const float y = y0 + 5 * pitch_y;
      Box(dl, fit, x0, y, x1, y + 26, fill, kEdge);
      Text(dl, fit, TextFont(), 13, (x0 + x1) * 0.5f, y + 2, kName, label, 1);
      return Over(io, fit.at(x0, y), fit.at(x1, y + 26)) && ImGui::IsMouseClicked(0);
    };
    if (button(left + 90, left + 270, "Space", kRowIdle)) AddText(" ");
    if (button(left + 278, left + 388, "Delete", kRowIdle)) Backspace();
    if (button(left + 396, left + 506, "Send", kPrimary)) Submit();
  }

  // Room chat between top and bottom: header and as many of the last lines as fit.
  void PaintChat(ImDrawList* dl, const Fit& fit, const Snapshot& snap, float left, float right, float top,
                 float bottom) {
    constexpr float kPitchChat = 27;
    Text(dl, fit, TextFont(), 13, left + 18, top, kQuiet, "Room chat \xC2\xB7 room of " + snap.room_leader);
    struct Out {
      std::string head, text;
      ImU32 color;
    };
    std::vector<Out> out;
    for (const auto& c : snap.chat) {
      const bool system = c.name == "*";
      const std::string head = system ? std::string() : c.name + ": ";
      const std::vector<std::string> parts = Wrap(head + c.text, 50);
      for (size_t i = 0; i < parts.size(); ++i) {
        const bool named = i == 0 && !head.empty() && parts[0].compare(0, head.size(), head) == 0;
        out.push_back({named ? head : std::string(), named ? parts[0].substr(head.size()) : parts[i],
                       system ? kQuiet : kName});
      }
    }
    const size_t fit_lines = size_t((bottom - top - 26) / kPitchChat);
    const size_t first = out.size() > fit_lines ? out.size() - fit_lines : 0;
    float y = bottom - float(out.size() - first) * kPitchChat;  // stuck to the bottom, like the mockup
    for (size_t i = first; i < out.size(); ++i, y += kPitchChat) {
      float x = left + 18;
      if (!out[i].head.empty()) {
        Text(dl, fit, TextFont(), 14, x, y, kAccentText, out[i].head);
        x += Width(fit, TextFont(), 14, out[i].head);
      }
      Text(dl, fit, TextFont(), 14, x, y, out[i].color, out[i].text);
    }
    if (out.empty()) Text(dl, fit, TextFont(), 13, left + 18, bottom - kPitchChat, kQuiet, "No messages yet.");
  }

  Pads pads_;
  bool open_ = false, draining_ = false, typing_ = false, last_combo_ = false, blocked_ = false;
  int chosen_ = 0;
  uint16_t last_ = 0;
  std::string typed_, toast_, asking_, pending_, pending_room_, block_ask_, confirm_, dm_to_;
  double block_until_ = 0.0, confirm_until_ = 0.0, asked_at_ = 0.0;
  double toast_until_ = 0.0, message_until_ = 0.0;
  bool hinted_ = false, asked_elsewhere_ = false, loaded_ = false, elsewhere_ = false, in_match_ = false;
  std::set<std::string> seen_, answered_, answered_room_;
  std::map<std::string, unsigned> invite_numbers_;
  std::map<std::string, std::string> last_direct_, editions_;
  bool yes_ = true;
  unsigned message_seq_ = 0;
  // room and on-screen keyboard
  int tab_ = kTabFriends, room_seen_ = 0, osk_r_ = 1, osk_c_ = 0;
  bool in_room_ = false, leader_ = false, asking_room_ = false, chat_target_ = false, caps_ = false;
};

}  // namespace

void SocialNotice(const std::string& text) {
  std::lock_guard lock(g_notice_mutex);
  g_notice = text;
}

void InitSocial(const std::filesystem::path& dir) {
  g_dir = dir;
  InitVoice(dir);
  net::Watch(true);  // sign in with the saved account, if any
  if (rex::ui::IUISystem* ui = UI()) ui->AddDialog(std::make_unique<Social>());
}

}  // namespace tb2
