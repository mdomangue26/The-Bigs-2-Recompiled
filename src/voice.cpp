// thebigs2 - voice chat (see voice.h): when there is voice, the mute key and the indicator;
// sound and network are in voice_core.cpp, on their own thread. Ported from the OpenJam
// NBA JAM port.

#include "voice.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdlib>
#include <fstream>

#include <imgui.h>

#include <rex/logging/log_category.h>

#include "openjam.h"
#include "ui_theme.h"
#include "voice_core.h"

namespace tb2 {
namespace {

constexpr uint16_t kR3 = 0x0080;

struct Voice {
  bool enabled = true, mic = true, r3 = false;
  Tb2VoiceOptions options;
  Tb2VoiceMode mode = Tb2VoiceMode::kOn;
  double flash_until = 0.0, logged_at = 0.0;
  int room = 0;
  std::vector<std::string> muted;
  Tb2VoiceStatus last;
};

Voice& V() {
  static Voice voice;
  return voice;
}

std::string Trim(const std::string& s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

struct Line {
  std::string label;
  ImU32 color;
};

// Loudspeaker: the body, the cone and two waves.
void Speaker(ImDrawList* dl, float x, float y, float s, ImU32 color) {
  const ImVec2 cone[4] = {{x + 4 * s, y + 5 * s}, {x + 9 * s, y + 1 * s}, {x + 9 * s, y + 15 * s}, {x + 4 * s, y + 11 * s}};
  dl->AddRectFilled(ImVec2(x, y + 5 * s), ImVec2(x + 4 * s, y + 11 * s), color);
  dl->AddConvexPolyFilled(cone, 4, color);
  for (const float radius : {4.0f, 8.0f}) {
    dl->PathArcTo(ImVec2(x + 10 * s, y + 8 * s), radius * s, -0.9f, 0.9f);
    dl->PathStroke(color, 0, 1.6f * s);
  }
}

// No box or title: one line per person speaking (two at most), and nothing when everyone is quiet.
// `mine` keeps your own line for a few seconds after switching the microphone with R3.
void Paint(const ImGuiIO& io, const Voice& v, const Tb2VoiceStatus& status, bool mine) {
  const ImU32 kTalk = IM_COL32(255, 255, 255, 255), kDim = kTalk;  // all white
  std::vector<Line> lines;
  std::string me = v.options.user.empty() ? std::string("You") : v.options.user;
  if (v.mode == Tb2VoiceMode::kOff) me += " (voice off)";
  else if (v.mode == Tb2VoiceMode::kMuted) me += v.mic ? " (mic off)" : " (listen only)";
  else if (status.mic_failed) me += " (no mic)";
  const bool talking = status.talking && v.mode == Tb2VoiceMode::kOn;
  if (talking || mine) lines.push_back({me, talking ? kTalk : kDim});
  for (const auto& t : status.others) {
    if (t.talking && lines.size() < 2) lines.push_back({t.name.empty() ? std::string("Player") : t.name, kTalk});
  }

  // Bottom right, one and a half times bigger than the window's text.
  const float s = 1.5f * (std::max)(0.5f, (std::min)(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f));
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  ImFont* font = theme::Font(theme::Face::kText, 21);
  for (size_t i = 0; i < lines.size(); ++i) {
    const char* text = lines[i].label.c_str();
    const float width = 25.0f * s + font->CalcTextSizeA(16.0f * s, FLT_MAX, 0.0f, text).x;
    const float x = io.DisplaySize.x - 24.0f * s - width;
    const float top = io.DisplaySize.y - 40.0f * s - 22.0f * s * float(lines.size() - 1 - i);
    Speaker(dl, x + 1.0f * s, top + 1.0f * s, s, IM_COL32(0, 0, 0, 200));  // shadow: readable without a background
    Speaker(dl, x, top, s, lines[i].color);
    dl->AddText(font, 16.0f * s, ImVec2(x + 26.0f * s, top + 1.0f * s), IM_COL32(0, 0, 0, 220), text);
    dl->AddText(font, 16.0f * s, ImVec2(x + 25.0f * s, top), lines[i].color, text);
  }
}

}  // namespace

void InitVoice(const std::filesystem::path& dir) {
  Voice& v = V();
  std::ifstream ini(dir / "openjam_voz.ini");
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
    if (key == "voz") v.enabled = value != "0";
    else if (key == "micro") v.mic = value != "0";
    else if (key == "puerto" && std::atoi(value.c_str()) > 0) v.options.port = std::atoi(value.c_str());
    else if (key == "umbral") v.options.gate = std::clamp(std::atoi(value.c_str()), 0, 32767);
  }
  if (!v.mic) v.mode = Tb2VoiceMode::kMuted;
  REXLOG_INFO("Voice: {} (port {}, gate {}, mic {})", v.enabled ? "on" : "off", v.options.port, v.options.gate,
              v.mic ? "yes" : "no");
}

void VoiceDraw(ImGuiIO& io, uint16_t pad, int room) {
  Voice& v = V();
  if (!v.enabled) return;
  if (v.options.user.empty()) {  // the account the thread starts with
    const openjam::Account account = openjam::Saved();
    if (account.server.empty() || account.user.empty() || account.password.empty()) return;
    v.options.server = account.server;
    v.options.user = account.user;
    Tb2VoiceCoreStart(v.options);
  }
  const double now = ImGui::GetTime();
  if (room != v.room) {  // entering a room opens the microphone
    if (room != 0) v.mode = v.mic ? Tb2VoiceMode::kOn : Tb2VoiceMode::kMuted;
    v.room = room;
  }
  const bool active = room != 0 || openjam::Playing();
  if (active) {
    const bool r3 = (pad & kR3) != 0;
    const bool pressed = r3 && !v.r3;
    v.r3 = r3;
    if (pressed) {
      v.mode = v.mode == Tb2VoiceMode::kOn      ? Tb2VoiceMode::kMuted
               : v.mode == Tb2VoiceMode::kMuted ? Tb2VoiceMode::kOff
                                                : (v.mic ? Tb2VoiceMode::kOn : Tb2VoiceMode::kMuted);
      v.flash_until = now + 3.0;
    }
  }
  Tb2VoiceCoreSet(active, v.mode);
  Tb2VoiceCoreMute(v.muted);
  const Tb2VoiceStatus status = Tb2VoiceCoreStatus();
  if (status.peer != v.last.peer || (status.peer && now - v.logged_at > 10.0)) {
    v.logged_at = now;
    REXLOG_INFO("Voice: {} (sent {}, received {}, mic {})", status.peer ? "someone to talk to" : "nobody",
                status.sent, status.received, status.mic_open ? "open" : status.mic_failed ? "failed" : "closed");
  }
  v.last = status;
  if (active) Paint(io, v, status, now < v.flash_until);
}

void VoiceMuted(const std::vector<std::string>& names) { V().muted = names; }

int VoiceState() {
  const Voice& v = V();
  if (!v.enabled) return -1;
  return v.mode == Tb2VoiceMode::kOn ? 0 : v.mode == Tb2VoiceMode::kMuted ? 1 : 2;
}

bool VoiceTalking(const std::string& name) {
  const Voice& v = V();
  const auto same = [&name](const std::string& other) {
    return std::equal(name.begin(), name.end(), other.begin(), other.end(), [](unsigned char a, unsigned char b) {
      return std::tolower(a) == std::tolower(b);
    });
  };
  if (same(v.options.user)) return v.last.talking && v.mode == Tb2VoiceMode::kOn;
  for (const auto& t : v.last.others) {
    if (same(t.name)) return t.talking && !t.muted;
  }
  return false;
}

void VoiceShutdown() { Tb2VoiceCoreStop(); }

}  // namespace tb2
