// thebigs2 - user settings file, display mode, and bring-your-own disc image.

#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <cctype>
#include <sstream>
#include <vector>

#include <SDL3/SDL.h>

#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/logging/log_category.h>
#include <rex/module.h>
#include <rex/platform.h>
#include <rex/platform/file.h>

#include "game_settings.h"

#if !defined(_WIN32)
#include <unistd.h>
#endif

#ifndef TB2_XEX_MD5
#define TB2_XEX_MD5 ""
#endif

namespace tb2 {
namespace fs = std::filesystem;

bool InAppBundle() {
#if defined(__APPLE__)
  static const bool bundle =
      rex::platform::GetExecutableFolder().parent_path().filename() == "Contents" &&
      rex::platform::GetExecutableFolder().parent_path().parent_path().extension() == ".app";
  return bundle;
#else
  return false;
#endif
}

#if REX_PLATFORM_PS5
// The title's own folder (/data/homebrew/<title id>/ over FTP): the sandbox hides the rest of
// /data and the USB drives from a title.
constexpr const char* kPs5DataFolder = "/app0";
#endif

fs::path MacDataFolder() {
  const char* home = std::getenv("HOME");
  return fs::path(home && *home ? home : "/tmp") / "Library" / "Application Support" / "thebigs2";
}

fs::path DefaultUserRoot() {
#if defined(__APPLE__)
  return MacDataFolder();
#elif REX_PLATFORM_PS5
  return kPs5DataFolder;
#else
  // Where the SDK put saves before (GetUserFolder()/<app name>), so they carry over.
  return rex::platform::GetUserFolder() / "thebigs2";
#endif
}

fs::path DefaultLogRoot(const fs::path& user_root) {
#if defined(__APPLE__)
  const char* home = std::getenv("HOME");
  return fs::path(home && *home ? home : "/tmp") / "Library" / "Logs" / "thebigs2";
#else
  return user_root / "logs";
#endif
}

namespace {

constexpr const char* kConfigName = "thebigs2.toml";

constexpr const char* kTemplate = R"TOML(# The Bigs 2 - settings
#
# Edit while the game is closed, or in game with the settings menu (F4, or
# hold Back + Y on a controller). Any setting can also be given on the command
# line for one run, e.g.  thebigs2 --resolution_scale=1
# Delete this file to get the defaults (and these comments) back.

# --- Game disc ---------------------------------------------------------------
# Your disc image: a full disc dump (.iso) or an XISO. On first launch its
# files are extracted to the game folder next to the AppImage / thebigs2.exe
# (or to the game folder of the save data folder); after that the .iso isn't
# needed. The setup
# screen on first launch preselects this; the image you pick there is saved here.
iso_path = ""

# --- Display -----------------------------------------------------------------
# true = fullscreen, false = in a window.
fullscreen = true

# Fullscreen kind when fullscreen = true:
#   false = borderless: uses the desktop's own resolution and refresh rate
#           (display_resolution / display_refresh_rate are ignored).
#   true  = exclusive: switches the monitor to the mode below.
fullscreen_exclusive = false

# "desktop", or WIDTHxHEIGHT such as "1920x1080", "2560x1440", "3840x2160",
# "1280x800" (Steam Deck). In a window this is the window size; in exclusive
# fullscreen it is the monitor mode (the closest one it supports).
display_resolution = "desktop"

# Monitor refresh rate in Hz, exclusive fullscreen only. 0 = the desktop rate.
# The game runs at 60 fps in menus and 30 in matches (see frame_rate): 60 or 120
# give the smoothest motion; 144/165 will judder slightly unless you have VRR
# (G-Sync/FreeSync).
display_refresh_rate = 0

# Monitor to open on: 0 = system default, 1 = first, 2 = second, ...
monitor = 0

# Seconds before an idle mouse pointer hides; it comes back as soon as you move
# the mouse. 0 keeps it on screen always. The game is played with a pad or the
# keyboard, so the pointer has nothing to do over its own menus - the settings
# menu (F4) does take the mouse: clicking a setting's right half steps it
# forward, the left half back.
cursor_timeout = 3

# The game draws a 16:9 picture, as it did on the Xbox 360. This is what
# happens on a screen of another shape:
#   "16:9"      keep it, with black bars on the sides of a wider screen (21:9,
#               32:9) or above and below a taller one. Nothing is cut off and
#               nothing is distorted. The console's own look.
#   "ultrawide" widen the CAMERA to the screen's shape: you see more of the
#               field at the sides, not a bigger version of the same view.
#               Nothing is cut off and nothing is distorted, so this is the one
#               to pick on a 21:9 or 32:9 screen. It does nothing on 16:9 or
#               narrower, where there is nothing to widen. The menus and the
#               scoreboard do come out wider than on the console.
#   "fill"      scale the picture until it fills the screen and let what no
#               longer fits run off the edges. Nothing is distorted, but you
#               see LESS, not more: on a 21:9 screen about an eighth of the
#               height goes off the top and the same off the bottom, which
#               crops the scoreboard and the pitch meter.
#   "stretch"   fill the screen by distorting the picture (players and the ball
#               come out too wide on a 21:9 screen).
aspect_ratio = "16:9"

@GPU_BACKEND@# --- Scaling -----------------------------------------------------------------
# Internal render scale: 1 = 1x (the game's own 1280x720), 2 = 2x (2560x1440),
# 3 = 3x (3840x2160). Higher is sharper and slower. Use 1 on GPUs without
# fragment shader interlock (AMD RADV, Steam Deck) - see
# render_target_path_vulkan - and with frame_rate = 60.
resolution_scale = 2

# EDRAM emulation path: "fsi" (accurate; needed for resolution_scale > 1 in
# this game) or "host" (host render targets; faster, but at scale > 1 the
# bat, cap and shoes get green stripes). GPUs without fragment shader
# interlock always use "host".
render_target_path_vulkan = "fsi"

# Texture filtering: -1 = the game's own (as on the Xbox 360), 0 = off,
# 1-5 = force 1x/2x/4x/8x/16x anisotropic. Forcing it sharpens the field and
# stands at a distance and costs some GPU time.
anisotropic_override = 3

# The game's 4x MSAA on the main scene (smoother edges). On the Xbox 360 it
# needed the frame drawn in 3 tiles; without it the GPU emulation does about
# half the CPU work and ~20% less GPU work. Not set = automatic: on at 1x,
# off at 2x and up (the resolution scale already smooths edges) and on the
# Steam Deck.
# scene_msaa = true

# Colours of day games: "original" (orange, like dusk, as on the Xbox 360) or
# "daylight" (early afternoon, without the tint). Night games don't change.
# Applies from the next match.
day_lighting = "original"

# --- Frame rate --------------------------------------------------------------
# Frame rate in matches: 30 or 60. Menus always run at 60.
#   30 = the game's own cap, as on the Xbox 360 (default).
#   60 = EXPERIMENTAL. Game speed stays correct (the game steps by real time),
#        but it needs a fast CPU and GPU:
#        - desktop: holds 60 at resolution_scale = 1; at 2 the GPU may fall
#          short (about 53 fps on an RTX 4060), which looks worse than 30;
#        - Steam Deck: holds 60 in gameplay, slows down during transitions;
#        - PlayStation 5: works well at 2, not tested at 3.
#        If it stutters, go back to 30.
#   Online matches always run at 30.
frame_rate = 30

# --- Controls ----------------------------------------------------------------
# Buttons shown in the game's prompts and menus: "xbox" (A B X Y, LB, LT) or
# "playstation" (Cross, Circle, Square, Triangle, L1, L2). Only the pictures and
# names change, not what the buttons do.
button_icons = "xbox"

# Keyboard key that quits (controller: hold Back + Start for 2 seconds).
bind_quit = "F10"

# Keyboard key that opens the settings menu (controller: hold Back + Y).
bind_settings_menu = "F4"

# --- Keyboard as controller --------------------------------------------------
# The keyboard plays as player 1's controller, together with the first pad.
# false = keyboard does nothing in game (the hotkeys above still work).
mnk_mode = true

# Each button takes one key or several, separated by commas ("Q,I"), and a key
# may need modifiers ("Shift+Up"). Modifiers must match exactly, so "Up" and
# "Shift+Up" can drive different buttons. Key names: A-Z, 0-9, F1-F24, Space,
# Return, Tab, Backspace, Escape, Delete, Insert, Home, End, PageUp, PageDown,
# Up, Down, Left, Right, Semicolon, Quote, Comma, Period, Slash, Backslash,
# Minus, Plus, LBracket, RBracket, Backtick, Numpad0-Numpad9, NumpadPlus,
# NumpadMinus, NumpadStar, NumpadSlash, NumpadEnter, CapsLock, LMB, RMB, MMB.
# Don't reuse the hotkeys F3, F4, F7, F8, F9, F10 or Backtick.
keybind_a = "Semicolon,Space"
keybind_b = "Quote,Backspace"
keybind_x = "L"
keybind_y = "P"
keybind_left_shoulder = "1"
keybind_right_shoulder = "3"
keybind_left_trigger = "Q,I"
keybind_right_trigger = "E,O"
keybind_back = "Z,Tab"
keybind_start = "X,Return"
keybind_lstick_up = "W"
keybind_lstick_down = "S"
keybind_lstick_left = "A"
keybind_lstick_right = "D"
keybind_lstick_press = "F"
keybind_rstick_up = "Up"
keybind_rstick_down = "Down"
keybind_rstick_left = "Left"
keybind_rstick_right = "Right"
keybind_rstick_press = "K"
keybind_dpad_up = "Shift+Up"
keybind_dpad_down = "Shift+Down"
keybind_dpad_left = "Shift+Left"
keybind_dpad_right = "Shift+Right"
)TOML";

fs::path PlatformConfigDir() {
#if defined(_WIN32)
  if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
    return fs::path(appdata) / "thebigs2";
  }
#elif defined(__APPLE__)
  return MacDataFolder();
#elif REX_PLATFORM_PS5
  return kPs5DataFolder;
#else
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
    return fs::path(xdg) / "thebigs2";
  }
  if (const char* home = std::getenv("HOME"); home && *home) {
    return fs::path(home) / ".config" / "thebigs2";
  }
#endif
  return rex::platform::GetUserFolder() / "thebigs2";
}

bool InAppImage() {
  const char* appimage = std::getenv("APPIMAGE");
  return appimage && *appimage;
}

std::string LowerHex(const uint8_t* d, size_t n) {
  static const char* kHex = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s += kHex[d[i] >> 4];
    s += kHex[d[i] & 15];
  }
  return s;
}

// Opens a disc image and finds its root default.xex (or null).
struct OpenedDisc {
  std::unique_ptr<rex::filesystem::IContainerImage> image;
  const rex::filesystem::ContainerNode* xex = nullptr;
};

OpenedDisc OpenDisc(const fs::path& iso) {
  OpenedDisc out;
  auto* factory = REX_INTERFACE(rex::filesystem::IFileSystemFactory);
  if (!factory) {
    return out;
  }
  auto opened = factory->OpenContainer(iso);
  if (!opened || (*opened)->GetType() != rex::filesystem::ContainerType::kGDFX) {
    return out;
  }
  out.image = std::move(*opened);
  out.xex = out.image->Find("default.xex");
  return out;
}

// Calls `chunk` with the bytes of a file in order, 8 MB at a time; stops when it returns false.
bool ReadNode(const rex::filesystem::IContainerImage& image,
              const rex::filesystem::ContainerNode& node,
              const std::function<bool(const uint8_t*, size_t)>& chunk) {
  constexpr size_t kChunk = 8u << 20;
  const std::span<const uint8_t> view = image.View(node);
  if (view.size() == node.info.size) {
    for (size_t at = 0; at < view.size(); at += kChunk) {
      if (!chunk(view.data() + at, std::min(kChunk, view.size() - at))) return false;
    }
    return true;
  }
  std::vector<uint8_t> buffer(std::min<uint64_t>(kChunk, node.info.size));
  for (uint64_t at = 0; at < node.info.size;) {
    auto read = image.Read(node, at, std::span(buffer.data(),
                                               size_t(std::min<uint64_t>(kChunk, node.info.size - at))));
    if (!read || *read == 0) return false;
    if (!chunk(buffer.data(), *read)) return false;
    at += *read;
  }
  return true;
}

}  // namespace

fs::path ResolveConfigPath(const fs::path& exe_dir_default) {
  std::error_code ec;
  if (PortableMode()) return LauncherFolder() / "config" / kConfigName;
  if (!InAppImage() && fs::is_regular_file(exe_dir_default, ec)) {
    return exe_dir_default;  // portable: a config next to the binary wins
  }
  return PlatformConfigDir() / kConfigName;
}

bool MacProfile() {
#if defined(__APPLE__)
  return true;
#else
  return false;
#endif
}

bool Ps5Profile() { return REX_PLATFORM_PS5 != 0; }

bool OnlineAvailable() { return !Ps5Profile() && !std::getenv("TB2_NO_ONLINE"); }

bool SteamDeckProfile() {
  static const bool deck = [] {
    const char* profile = std::getenv("TB2_PROFILE");
    return profile && std::strcmp(profile, "steamdeck") == 0;
  }();
  return deck;
}

namespace {

// The controller remapping section (SDK padbind_*), at the end of the
// template and appended to settings files written before it existed.
constexpr const char* kControllerSection = R"TOML(
# --- Controller buttons ------------------------------------------------------
# What each button of the controller presses in the game, for every
# controller (the keyboard has its own keys above). Values: A, B, X, Y, LB,
# RB, LT, RT, Back, Start, LS, RS (stick clicks), Up, Down, Left, Right
# (d-pad), or None to turn a button off. Also in the settings menu (F4).
padbind_a = "A"
padbind_b = "B"
padbind_x = "X"
padbind_y = "Y"
padbind_lb = "LB"
padbind_rb = "RB"
padbind_lt = "LT"
padbind_rt = "RT"
padbind_back = "Back"
padbind_start = "Start"
padbind_ls = "LS"
padbind_rs = "RS"
padbind_up = "Up"
padbind_down = "Down"
padbind_left = "Left"
padbind_right = "Right"
)TOML";

// Appended to settings files written by older versions that lack it.
constexpr const char* kFrameRateSection = R"TOML(
# --- Frame rate --------------------------------------------------------------
# Frame rate in matches: 30 or 60. Menus always run at 60.
#   30 = the game's own cap, as on the Xbox 360 (default).
#   60 = EXPERIMENTAL. Game speed stays correct (the game steps by real time),
#        but it needs a fast CPU and GPU:
#        - desktop: holds 60 at resolution_scale = 1; at 2 the GPU may fall
#          short (about 53 fps on an RTX 4060), which looks worse than 30;
#        - Steam Deck: holds 60 in gameplay, slows down during transitions;
#        - PlayStation 5: works well at 2, not tested at 3.
#        If it stutters, go back to 30.
#   Online matches always run at 30.
frame_rate = 30
)TOML";

// Appended to settings files written before aspect_ratio replaced
// present_letterbox.
constexpr const char* kAspectSection = R"TOML(
# --- Aspect ratio ------------------------------------------------------------
# The game draws a 16:9 picture, as it did on the Xbox 360. This is what
# happens on a screen of another shape:
#   "16:9"      keep it, with black bars on the sides of a wider screen (21:9,
#               32:9) or above and below a taller one. Nothing is cut off and
#               nothing is distorted. The console's own look.
#   "ultrawide" widen the CAMERA to the screen's shape: you see more of the
#               field at the sides, not a bigger version of the same view.
#               Nothing is cut off and nothing is distorted, so this is the one
#               to pick on a 21:9 or 32:9 screen. It does nothing on 16:9 or
#               narrower, where there is nothing to widen. The menus and the
#               scoreboard do come out wider than on the console.
#   "fill"      scale the picture until it fills the screen and let what no
#               longer fits run off the edges. Nothing is distorted, but you
#               see LESS, not more: on a 21:9 screen about an eighth of the
#               height goes off the top and the same off the bottom, which
#               crops the scoreboard and the pitch meter.
#   "stretch"   fill the screen by distorting the picture (players and the ball
#               come out too wide on a 21:9 screen).
# It replaces present_letterbox, which older versions had; a
# present_letterbox = false still above counts as "stretch" until this is set.
aspect_ratio = "16:9"
)TOML";

constexpr const char* kSteamDeckHeader = R"TOML(# Steam Deck build. These defaults are tuned for the Deck: the game renders at
# its own 1280x720 (resolution_scale = 1), which fills the 1280x800 screen edge
# to edge with thin bars top and bottom; host render targets (the Deck's GPU
# can't run "fsi"); the game's own texture filtering; and no keyboard
# controls. Matches run at the game's 30 fps; frame_rate = 60 is experimental:
# it holds 60 in gameplay and slows down during transitions.
#
)TOML";

constexpr const char* kMacHeader = R"TOML(# Mac build. The game renders at its own 1280x720 (resolution_scale = 1)
# through host render targets, which every Mac GPU runs. A fast Mac can try
# resolution_scale = 2 with render_target_path_vulkan = "fsi" (the log says
# at startup whether the GPU supports "fsi"; without it, keep 1x).
#
)TOML";

constexpr const char* kPs5Header = R"TOML(# PlayStation 5 build. The game renders at 2560x1440 (resolution_scale = 2) and
# shows PlayStation buttons. resolution_scale = 3 renders at 3840x2160, which
# may not hold 30 fps in matches. frame_rate = 60 works well at 2. The console has
# one screen and no keyboard, so the window, monitor and key settings below do
# nothing here.
# EDRAM emulation is "host" here since test build 6: "fsi" is not tested much on
# the console.
#
)TOML";

// The template with the platform's values (see kSteamDeckHeader, kMacHeader, kPs5Header).
std::string ConfigTemplate() {
  std::string text = std::string(kTemplate) + kControllerSection;
  const size_t gpu = text.find("@GPU_BACKEND@");
#if defined(_WIN32)
  text.replace(gpu, 13,
               "# Graphics API: \"vulkan\" (default; the settings below are tuned for it)\n"
               "# or \"d3d12\" (less tested; uses render_target_path_d3d12 instead).\n"
               "gpu_backend = \"vulkan\"\n\n");
#else
  text.erase(gpu, 13);
#endif
  auto set = [&text](std::string_view from, std::string_view to) {
    const size_t pos = text.find(std::string("\n") + std::string(from) + "\n");
    if (pos != std::string::npos) text.replace(pos + 1, from.size(), to);
  };
  if (MacProfile()) {
    set("resolution_scale = 2", "resolution_scale = 1");
    set("render_target_path_vulkan = \"fsi\"", "render_target_path_vulkan = \"host\"");
    return kMacHeader + text;
  }
  if (Ps5Profile()) {
    set("render_target_path_vulkan = \"fsi\"", "render_target_path_vulkan = \"host\"");
    set("button_icons = \"xbox\"", "button_icons = \"playstation\"");
    set("mnk_mode = true", "mnk_mode = false");
    return kPs5Header + text;
  }
  if (!SteamDeckProfile()) return text;
  set("resolution_scale = 2", "resolution_scale = 1");
  set("render_target_path_vulkan = \"fsi\"", "render_target_path_vulkan = \"host\"");
  set("anisotropic_override = 3", "anisotropic_override = -1");
  set("mnk_mode = true", "mnk_mode = false");
  return kSteamDeckHeader + text;
}

}  // namespace

namespace {

// True if a top-level `key = ...` line exists.
bool HasSetting(const std::string& text, std::string_view key) {
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line.compare(i, key.size(), key) != 0) continue;
    size_t j = line.find_first_not_of(" \t", i + key.size());
    if (j != std::string::npos && line[j] == '=') return true;
  }
  return false;
}

// Settings files are written once, on first launch: add sections that newer
// versions introduced, leaving everything else as the user has it.
void UpgradeConfigFile(const fs::path& config_path) {
  std::string text;
  {
    std::ifstream in(config_path, std::ios::binary);
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    text = ss.str();
  }
  {
    // The controller section's lines the file doesn't have yet (the settings
    // menu may already have written some).
    std::string section, line;
    std::istringstream in(kControllerSection);
    bool any = false;
    while (std::getline(in, line)) {
      const size_t eq = line.find(" = ");
      if (eq != std::string::npos && line[0] != '#') {
        if (HasSetting(text, line.substr(0, eq))) continue;
        any = true;
      }
      section += line + '\n';
    }
    if (any) {
      std::ofstream out(config_path, std::ios::binary | std::ios::app);
      if (out) {
        if (!text.empty() && text.back() != '\n') out << '\n';
        out << "\n# Added by a newer version of the game." << section;
        text += section;
      }
    }
  }
  // The first PS5 builds wrote "fsi", and "host" did nothing in them. Once: the note stays in the
  // file, so "fsi" can be picked again afterwards.
  constexpr std::string_view kPs5HostNote = "# EDRAM emulation is \"host\" here since test build 6";
  if (Ps5Profile() && text.find(kPs5HostNote) == std::string::npos) {
    SaveConfigValue(config_path, "render_target_path_vulkan", "\"host\"");
    std::ofstream out(config_path, std::ios::binary | std::ios::app);
    if (out) out << "\n" << kPs5HostNote << ": \"fsi\" is\n# not tested much on the console.\n";
    out.close();
    std::ifstream in(config_path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    text = ss.str();
  }
  // The value of a top-level `key = ...` line (last one wins, trailing comment
  // dropped), "" if the file has none.
  auto value_of = [&text](std::string_view key) {
    std::istringstream in(text);
    std::string line, found;
    while (std::getline(in, line)) {
      const size_t i = line.find_first_not_of(" \t");
      if (i == std::string::npos || line.compare(i, key.size(), key) != 0) continue;
      const size_t eq = line.find_first_not_of(" \t", i + key.size());
      if (eq == std::string::npos || line[eq] != '=') continue;
      std::string value = line.substr(eq + 1, line.find('#', eq + 1) - (eq + 1));
      const size_t first = value.find_first_not_of(" \t\r");
      if (first == std::string::npos) continue;
      found = value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
    }
    return found;
  };
  auto append = [&](const std::string& note, const std::string& section) {
    std::ofstream out(config_path, std::ios::binary | std::ios::app);
    if (!out) return;
    if (!text.empty() && text.back() != '\n') out << '\n';
    out << "\n# Added by a newer version of the game" << note << ".\n" << section;
    text += section;
  };
  if (!HasSetting(text, "frame_rate")) {
    // frame_rate replaces fps_60: carry an existing `fps_60 = true` over.
    std::string section = kFrameRateSection;
    if (value_of("fps_60") == "true") {
      section.replace(section.find("frame_rate = 30"), 15, "frame_rate = 60");
    }
    append(" (frame_rate replaces fps_60)", section);
  }
  if (!HasSetting(text, "aspect_ratio")) {
    // aspect_ratio replaces present_letterbox: letterbox off meant stretching.
    std::string section = kAspectSection;
    if (value_of("present_letterbox") == "false") {
      section.replace(section.find("aspect_ratio = \"16:9\""), 21, "aspect_ratio = \"stretch\"");
    }
    append(" (aspect_ratio replaces present_letterbox)", section);
  }
}

}  // namespace

void EnsureConfigFile(const fs::path& config_path) {
  std::error_code ec;
  if (fs::exists(config_path, ec)) {
    UpgradeConfigFile(config_path);
    return;
  }
  fs::create_directories(config_path.parent_path(), ec);
  std::ofstream f(config_path, std::ios::binary);
  if (f) f << ConfigTemplate();
}

namespace {

// `key` and the rest of a `key = ...` line (after the "="), if `line` is one:
// top level, or commented out ("# key = ...") when `commented` is set.
bool MatchSetting(std::string_view line, std::string_view key, bool commented,
                  std::string_view* rest_out) {
  size_t i = line.find_first_not_of(" \t");
  if (i == std::string_view::npos) return false;
  line.remove_prefix(i);
  if (commented) {
    if (line.empty() || line[0] != '#') return false;
    line.remove_prefix(1);
    i = line.find_first_not_of(" \t");
    if (i == std::string_view::npos) return false;
    line.remove_prefix(i);
  }
  if (!line.starts_with(key)) return false;
  line.remove_prefix(key.size());
  i = line.find_first_not_of(" \t");
  if (i == std::string_view::npos || line[i] != '=') return false;
  if (rest_out) *rest_out = line.substr(i + 1);
  return true;
}

std::string ReadText(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// The value of a `key = value` line as a TOML literal: up to a trailing
// comment, outside quotes.
std::string LiteralOf(std::string_view rest) {
  std::string out;
  bool quoted = false, escaped = false;
  for (char c : rest) {
    if (!quoted && c == '#') break;
    if (quoted && !escaped && c == '"') quoted = false;
    else if (!quoted && c == '"') quoted = true;
    escaped = quoted && !escaped && c == '\\';
    out += c;
  }
  const size_t first = out.find_first_not_of(" \t\r");
  const size_t last = out.find_last_not_of(" \t\r");
  return first == std::string::npos ? std::string() : out.substr(first, last - first + 1);
}

}  // namespace

std::map<std::string, std::string> ReadConfigValues(const fs::path& config_path) {
  std::map<std::string, std::string> values;
  std::istringstream in(ReadText(config_path));
  std::string line, table;
  while (std::getline(in, line)) {
    const size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line[i] == '#') continue;
    if (line[i] == '[') {  // [gpu] -> keys below are gpu.*
      const size_t end = line.find(']', i);
      table = end == std::string::npos ? std::string() : line.substr(i + 1, end - i - 1) + ".";
      continue;
    }
    const size_t eq = line.find('=', i);
    if (eq == std::string::npos) continue;
    std::string key = line.substr(i, eq - i);
    key.erase(key.find_last_not_of(" \t") + 1);
    if (key.size() > 1 && key.front() == '"' && key.back() == '"') key = key.substr(1, key.size() - 2);
    key = table + key;
    if (!values.contains(key)) values[key] = LiteralOf(std::string_view(line).substr(eq + 1));
  }
  return values;
}

void SaveConfigValue(const fs::path& config_path, std::string_view key,
                     const std::optional<std::string>& literal) {
  const std::string text = ReadText(config_path);
  // Lines, without their line breaks.
  std::vector<std::string> lines;
  for (size_t pos = 0; pos <= text.size();) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    lines.emplace_back(text, pos, end - pos);
    pos = end + 1;
  }
  if (!text.empty() && text.back() == '\n') lines.pop_back();
  const std::string set_line = literal ? std::string(key) + " = " + *literal : std::string();
  // The key's line, else its commented-out line (the template's form of a
  // setting left at its default).
  auto find = [&](bool commented) -> std::optional<size_t> {
    for (size_t i = 0; i < lines.size(); ++i)
      if (MatchSetting(lines[i], key, commented, nullptr)) return i;
    return std::nullopt;
  };
  if (const auto i = find(false)) {
    lines[*i] = literal ? set_line : "# " + lines[*i].substr(lines[*i].find_first_not_of(" \t"));
  } else if (!literal) {
    return;  // already at its default
  } else if (const auto j = find(true)) {
    lines[*j] = set_line;
  } else {
    lines.push_back(set_line);  // a setting the file predates
  }
  std::string out_text;
  for (const auto& l : lines) out_text += l + "\n";
  std::error_code ec;
  fs::create_directories(config_path.parent_path(), ec);
  std::ofstream out(config_path, std::ios::binary | std::ios::trunc);
  out << out_text;
}

void SaveConfigString(const fs::path& config_path, std::string_view key, std::string_view value) {
  SaveConfigValue(config_path, key, QuoteConfigString(value));
}

std::string QuoteConfigString(std::string_view value) {
  // TOML basic string: escape backslashes and quotes (Windows paths).
  std::string quoted = "\"";
  for (char c : value) {
    if (c == '\\' || c == '"') quoted += '\\';
    quoted += c;
  }
  return quoted + "\"";
}

#if defined(_WIN32)
// access() ignores ACLs on Windows (e.g. Program Files): try creating a file.
bool DirWritable(const fs::path& dir) {
  const fs::path probe = dir / ".thebigs2_write_test";
  { std::ofstream f(probe, std::ios::binary | std::ios::trunc); if (!f) return false; }
  std::error_code ec;
  fs::remove(probe, ec);
  return true;
}
#endif

bool ExeDirWritable() {
  if (InAppImage() || InAppBundle() || Ps5Profile()) return false;
#if defined(_WIN32)
  static const bool writable = DirWritable(rex::platform::GetExecutableFolder());
  return writable;
#else
  return access(rex::platform::GetExecutableFolder().c_str(), W_OK) == 0;
#endif
}

fs::path LauncherFolder() {
#if REX_PLATFORM_PS5
  return kPs5DataFolder;
#endif
  if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) {
    return fs::path(appimage).parent_path();
  }
  if (InAppBundle()) {
    // thebigs2.app/Contents/MacOS/thebigs2 -> the folder holding thebigs2.app
    return rex::platform::GetExecutableFolder().parent_path().parent_path().parent_path();
  }
  return rex::platform::GetExecutableFolder();
}

bool PortableMode() {
  static const bool portable = [] {
#if defined(_WIN32)
    // The Windows zip is a folder like the AppImage's: everything next to the
    // exe, unless it was put somewhere read-only (Program Files).
    return ExeDirWritable();
#else
    if (!InAppImage()) return false;
    if (access(LauncherFolder().c_str(), W_OK) == 0) return true;
    // Logging isn't up yet; stderr is all there is.
    std::fprintf(stderr,
                 "thebigs2: %s is not writable, using ~/.config and ~/.local/share instead "
                 "of a portable setup\n",
                 LauncherFolder().c_str());
    return false;
#endif
  }();
  return portable;
}

void MigrateToPortable(const fs::path& old_user_data) {
  std::error_code ec;
  const fs::path old_config = PlatformConfigDir() / kConfigName;
  const fs::path root = LauncherFolder();
  const fs::path saves = root / "saves";
  if (!fs::exists(saves, ec) && fs::is_directory(old_user_data, ec)) {
    // Profiles (save games) and achievements; not the extracted game, the
    // shader cache or logs, which are rebuilt or not worth carrying over.
    fs::create_directories(saves, ec);
    for (const auto& e : fs::directory_iterator(old_user_data, ec)) {
      const std::string name = e.path().filename().string();
      if (!e.is_directory(ec) || name == "game" || name == "game.partial" || name == "cache" ||
          name == "logs" || name == "traces") {
        continue;
      }
      fs::copy(e.path(), saves / name, fs::copy_options::recursive, ec);
      std::fprintf(stderr, "thebigs2: copied %s to %s%s\n", e.path().string().c_str(),
                   (saves / name).string().c_str(), ec ? (" FAILED: " + ec.message()).c_str() : "");
    }
  }
  const fs::path config = root / "config" / kConfigName;
  // Not into a Steam Deck folder: a desktop install's settings (2x, fsi) would
  // replace the Deck defaults. Saves are fine to carry over.
  if (!SteamDeckProfile() && !fs::exists(config, ec) && fs::is_regular_file(old_config, ec)) {
    fs::create_directories(config.parent_path(), ec);
    fs::copy_file(old_config, config, ec);
    std::fprintf(stderr, "thebigs2: copied %s to %s%s\n", old_config.string().c_str(), config.string().c_str(),
                 ec ? (" FAILED: " + ec.message()).c_str() : "");
  }
}

std::string IsoPathSetting() { return Settings().iso_path.Get(); }

void SetIsoPathSetting(const std::string& path) {
  ApplySettingText("tb2.iso_path", path);
}

namespace {

constexpr const char* kMarker = ".extracted";

bool XexMatches(const OpenedDisc& disc, std::string* actual_out) {
  const std::string expected = TB2_XEX_MD5;
  if (expected.empty()) return true;
  std::vector<uint8_t> xex;
  xex.reserve(size_t(disc.xex->info.size));
  if (!ReadNode(*disc.image, *disc.xex, [&](const uint8_t* data, size_t size) {
        xex.insert(xex.end(), data, data + size);
        return true;
      })) {
    return false;
  }
  uint8_t digest[16];
  TB2_Md5(xex.data(), xex.size(), digest);
  std::string actual = LowerHex(digest, 16);
  if (actual_out) *actual_out = actual;
  return actual == expected;
}

using FileList = std::vector<std::pair<fs::path, const rex::filesystem::ContainerNode*>>;

bool IsDirectory(const rex::filesystem::ContainerNode& node) {
  return (static_cast<uint16_t>(node.info.attributes) &
          static_cast<uint16_t>(rex::filesystem::FileAttributes::kDirectory)) != 0;
}

void CollectFiles(const rex::filesystem::IContainerImage& image,
                  const rex::filesystem::ContainerNode& dir, const fs::path& rel, FileList& files,
                  std::vector<fs::path>& dirs) {
  const auto nodes = image.GetNodes();
  for (const uint32_t index : dir.children) {
    const rex::filesystem::ContainerNode& child = nodes[index];
    fs::path p = rel / child.info.name;
    if (IsDirectory(child)) {
      dirs.push_back(p);
      CollectFiles(image, child, p, files, dirs);
    } else {
      files.emplace_back(p, &child);
    }
  }
}

}  // namespace

bool CheckIso(const fs::path& iso, std::string& error) {
  std::error_code ec;
  if (!fs::is_regular_file(iso, ec)) {
    error = "Disc image not found:\n" + iso.string();
    return false;
  }
  OpenedDisc disc = OpenDisc(iso);
  if (!disc.image) {
    error = "This file is not an Xbox 360 disc image (or it is damaged):\n" + iso.string();
    return false;
  }
  if (!disc.xex) {
    error = "This disc image has no default.xex - it is not a game disc:\n" + iso.string();
    return false;
  }
  std::string actual;
  if (!XexMatches(disc, &actual)) {
    error = "This disc image is not the version of The Bigs 2 this build was made from.\n\n" +
            iso.string() + "\n\ndefault.xex MD5: " + actual + "\nexpected:        " +
            TB2_XEX_MD5;
    return false;
  }
  return true;
}

fs::path FindIsoNearLauncher() {
  std::error_code ec;
  std::vector<fs::path> dirs = {LauncherFolder(), LauncherFolder() / "game"};
  for (const auto& dir : dirs) {
    for (const auto& e : fs::directory_iterator(dir, ec)) {
      auto ext = e.path().extension().string();
      for (auto& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
      if (ext != ".iso" || !e.is_regular_file(ec)) continue;
      OpenedDisc disc = OpenDisc(e.path());
      if (disc.xex && XexMatches(disc, nullptr)) return e.path();
    }
  }
  return {};
}

bool IsExtractedGame(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_regular_file(dir / "default.xex", ec)) return false;
  std::ifstream in(dir / kMarker);
  if (!in) return false;
  std::string md5;
  in >> md5;
  // An extraction made for a different build (other XEX) doesn't count.
  const std::string expected = TB2_XEX_MD5;
  return expected.empty() || md5 == expected;
}

bool ExtractIso(const fs::path& iso, const fs::path& dest,
                const std::function<bool(int)>& progress, std::string& error) {
  OpenedDisc disc = OpenDisc(iso);
  if (!disc.image || !disc.xex) {
    error = "Could not read the disc image:\n" + iso.string();
    return false;
  }
  FileList files;
  std::vector<fs::path> dirs;
  CollectFiles(*disc.image, disc.image->GetRoot(), {}, files, dirs);
  uint64_t total = 0;
  for (auto& [p, f] : files) total += f->info.size;

  std::error_code ec;
  const fs::path partial = dest.string() + ".partial";
  fs::remove_all(partial, ec);
  fs::create_directories(partial, ec);
  if (ec) {
    error = "Could not create " + partial.string() + ":\n" + ec.message();
    return false;
  }
  const auto space = fs::space(partial, ec);
  if (!ec && space.available < total + (64ull << 20)) {
    error = "Not enough free space to extract the game.\n\nNeeded: " +
            std::to_string((total >> 20) + 64) + " MB\nFree:   " +
            std::to_string(space.available >> 20) + " MB\nin " + partial.string();
    fs::remove_all(partial, ec);
    return false;
  }
  for (const auto& d : dirs) fs::create_directories(partial / d, ec);

  REXLOG_INFO("Extracting {} ({} files, {} MB) to {}", iso.string(), files.size(), total >> 20,
              dest.string());
  uint64_t done = 0;
  int last_pct = -1;
  for (const auto& [rel, f] : files) {
    std::ofstream out(partial / rel, std::ios::binary | std::ios::trunc);
    bool cancelled = false;
    const bool read = ReadNode(*disc.image, *f, [&](const uint8_t* data, size_t n) {
      out.write(reinterpret_cast<const char*>(data), std::streamsize(n));
      done += n;
      const int pct = total ? int(done * 100 / total) : 100;
      if (pct != last_pct) {
        last_pct = pct;
        if (!progress(pct)) {
          cancelled = true;
          return false;
        }
      }
      return bool(out);
    });
    out.close();
    if (cancelled) {
      fs::remove_all(partial, ec);
      error = "cancelled";
      return false;
    }
    // A failed write stops ReadNode too (its callback returns out's state), so
    // check the write first or a full disk reads as a damaged disc image.
    if (!out) {
      error = "Failed writing " + (partial / rel).string() + "\n(disk full or no permission?)";
      fs::remove_all(partial, ec);
      return false;
    }
    if (!read) {
      error = "Could not read " + rel.string() + " from the disc image";
      fs::remove_all(partial, ec);
      return false;
    }
  }
  {
    std::ofstream marker(partial / kMarker);
    marker << TB2_XEX_MD5 << "\n" << iso.string() << "\n";
  }
  fs::remove_all(dest, ec);
  fs::rename(partial, dest, ec);
  if (ec) {
    error = "Could not move the extracted game into place:\n" + ec.message();
    return false;
  }
  REXLOG_INFO("Extraction finished");
  return true;
}

// --- Display ----------------------------------------------------------------

namespace {

SDL_Window* GameWindow() {
  int count = 0;
  SDL_Window** windows = SDL_GetWindows(&count);
  SDL_Window* w = (windows && count > 0) ? windows[0] : nullptr;
  SDL_free(windows);
  return w;
}

bool ParseResolution(int& w, int& h) {
  const std::string value = Settings().display_resolution.Get();
  if (value.empty() || value == "desktop" || value == "native") return false;
  return std::sscanf(value.c_str(), "%dx%d", &w, &h) == 2 && w > 0 && h > 0;
}

void ApplyExclusiveMode(SDL_Window* win) {
  if (SettingText("ui.fullscreen_exclusive") != "true") return;

  const SDL_DisplayID display = SDL_GetDisplayForWindow(win);
  const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display);
  int w = desktop ? desktop->w : 0, h = desktop ? desktop->h : 0;
  ParseResolution(w, h);
  const float hz = float(Settings().display_refresh_rate.Get());
  if (w <= 0 || h <= 0) return;

  SDL_DisplayMode mode{};
  if (!SDL_GetClosestFullscreenDisplayMode(display, w, h, hz > 0 ? hz : 0.0f, true, &mode)) {
    REXLOG_WARN("Display has no mode near {}x{} @ {} Hz: {}", w, h, hz, SDL_GetError());
    return;
  }
  const SDL_DisplayMode* cur = SDL_GetWindowFullscreenMode(win);
  if (cur && cur->w == mode.w && cur->h == mode.h && cur->refresh_rate == mode.refresh_rate &&
      cur->pixel_density == mode.pixel_density) {
    REXLOG_INFO("Display mode {}x{} @ {:.3g} Hz", mode.w, mode.h, mode.refresh_rate);
    return;
  }
  if (!SDL_SetWindowFullscreenMode(win, &mode)) {
    REXLOG_WARN("Could not switch to {}x{} @ {:.3g} Hz: {}", mode.w, mode.h, mode.refresh_rate,
                SDL_GetError());
    return;
  }
  REXLOG_INFO("Display mode {}x{} @ {:.3g} Hz", mode.w, mode.h, mode.refresh_rate);
}

std::function<void(std::function<void()>)> g_post_to_ui;

// The shape of what the game presents into. Written on the UI thread by
// RefreshOutputAspect.
std::atomic<double> g_output_aspect{0.0};

// The aspect ratio the camera is being widened to, 0 when it is not. Resolved by
// ApplyAspectSettings, read by the render hook on guest threads every draw.
std::atomic<double> g_ultrawide{0.0};

bool DisplayEventWatch(void*, SDL_Event* e) {
  // PIXEL_SIZE_CHANGED is in here for aspect_ratio = "ultrawide": a resized
  // window changes the shape the camera has to be widened to.
  if (e->type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN ||
      e->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED ||
      e->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
    if (g_post_to_ui) g_post_to_ui([] { ApplyDisplaySettings(false); });
  }
  return true;
}

}  // namespace

// The window's own pixels once it exists; before that, whatever the game is about
// to present into, so the automatic mode is already right on the first frame.
// display_resolution only counts when it is actually used: borderless fullscreen
// ignores it and takes the desktop's mode, and reading it there would report 16:9
// on an ultrawide desktop and switch the widening off without a word.
bool RefreshOutputAspect() {
  int w = 0, h = 0;
  double aspect = 0.0;
  const bool borderless = SettingText("ui.fullscreen") == "true" &&
                          SettingText("ui.fullscreen_exclusive") != "true";
  if (SDL_Window* win = GameWindow(); win && SDL_GetWindowSizeInPixels(win, &w, &h) && h > 0) {
    aspect = double(w) / double(h);
  } else if (!borderless && ParseResolution(w, h) && h > 0) {
    aspect = double(w) / double(h);
  } else if (const SDL_DisplayMode* d = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
             d && d->h > 0) {
    aspect = double(d->w) / double(d->h);
  }
  if (aspect <= 0.0) return false;
  const double before = g_output_aspect.exchange(aspect);
  return std::fabs(before - aspect) > 0.001;
}

void ApplyDisplaySettings(bool startup) {
  if (SDL_Window* win = GameWindow()) {
    // SDL keeps the exclusive mode with the window and uses it whenever the
    // window is fullscreen, so this is safe while a fullscreen switch is pending.
    if (SettingText("ui.fullscreen") == "true" ||
        (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) {
      ApplyExclusiveMode(win);
    } else if (startup) {
      int w = 0, h = 0;
      if (ParseResolution(w, h)) {
        SDL_SetWindowSize(win, w, h);
        REXLOG_INFO("Window size {}x{}", w, h);
        SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
      }
    }
  }
  // Now that the mode is settled: the output's shape is what aspect_ratio =
  // "ultrawide" widens the camera to, and this is the UI thread, where SDL's
  // video calls belong.
  if (RefreshOutputAspect() || startup) ApplyAspectSettings();
}

void InstallDisplayWatch(std::function<void(std::function<void()>)> post_to_ui) {
  g_post_to_ui = std::move(post_to_ui);
  SDL_AddEventWatch(DisplayEventWatch, nullptr);
}

// --- Aspect ratio -----------------------------------------------------------
//
// The game draws a 16:9 picture (1280x720 guest, scaled by resolution_scale).
// What happens on a screen of another shape is the SDK presenter's to decide,
// through three of its settings (gpu.xenos.present_*):
//
//   present_letterbox            keep the picture's aspect ratio (bars) or
//                                stretch it to the window.
//   present_allow_overscan_cutoff  may the presenter crop the picture at all.
//   present_safe_area_x / _y     the percentage of the picture's width /
//                                height that must stay visible when it does.
//
// The presenter only ever crops as much as it needs: it scales the picture so
// the window's wider side is filled exactly and lets the rest run off the
// edges, and falls back to bars as soon as that would cut into the safe area.
// So a low safe area means "fill the screen, keep the shape, cut off what
// doesn't fit" - Vert- on a 21:9 screen, Hor- on a 4:3 one - and 100 means
// "never crop". 50 is low enough for every display up to 32:9 (a 21:9 screen
// crops about an eighth of the height at the top and the same at the bottom)
// and stays within the range the setting documents, so the fill mode uses it
// rather than a number worked out from the window size.
//
// None of this widens the game's field of view: a 21:9 screen shows the same
// scene filling the screen, not more of it at the sides. "ultrawide" is what
// does that, by widening the camera itself (render_tweaks.cpp); here it only
// resolves the aspect ratio to widen to and presents the result stretched.

namespace {

constexpr const char* kSafeAreaFill = "50";
constexpr const char* kSafeAreaKeepAll = "100";

// present_letterbox = false in a settings file written before aspect_ratio
// existed means "stretch". Read once, before ApplyAspectSettings overrides it.
bool LegacyStretch() {
  static const bool stretch = SettingText("gpu.xenos.present_letterbox") == "false";
  return stretch;
}

}  // namespace

double OutputAspect() {
  return g_output_aspect.load();
}

// Narrower than about 16:9 means there is nothing to widen: the game already
// draws 16:9, so aspect_ratio's bars or crop are the right answer there.
constexpr double kUltrawideFloor = 1.78;

double UltrawideAspect() {
  return g_ultrawide.load(std::memory_order_relaxed);
}

namespace {
// True while a Bink video plays (bink_video.cpp).
std::atomic<bool> g_video_playing{false};
}  // namespace

void SetVideoPlaying(bool playing) {
  if (g_video_playing.exchange(playing) == playing) return;
  REXLOG_INFO("Aspect ratio: Bink video {}", playing ? "started, 16:9 until it ends" : "ended");
  ApplyAspectSettings();
}

void ApplyAspectSettings() {
  // Called from the UI thread (display changes), the settings menu and the
  // guest thread that plays videos.
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  const bool legacy_stretch = LegacyStretch();  // before the resolution below
  std::string mode = Settings().aspect_ratio.Get();
  if (Settings().aspect_ratio.GetLayer() == rex::SettingLayer::kDefault && legacy_stretch) {
    mode = "stretch";
  }
  // Videos are flat 16:9 pictures: shown as they are, with bars, whatever the
  // setting (no camera to widen, and stretching or cropping only distorts them).
  if (g_video_playing.load()) mode = "16:9";

  // "ultrawide" is the one setting a player picks; everything it needs is worked
  // out here, once, rather than in the render hook on every draw. It widens the
  // camera (the hook reads g_ultrawide) and presents stretched, because a widened
  // frame is anamorphic and the stretch is what brings it back to shape.
  double widen = 0.0;
  if (mode == "ultrawide") {
    // It needs the shape of the output, and only the UI thread can read that;
    // RefreshOutputAspect calls back here as soon as it has.
    if (OutputAspect() <= 0.0) return;
    const double fixed = Settings().ultrawide_aspect.Get();
    const double target = fixed > 1.0 ? fixed : OutputAspect();
    if (target > kUltrawideFloor) {
      widen = target;
      mode = "stretch";
      REXLOG_INFO("Aspect ratio: ultrawide, camera widened to {:.5f} (screen {:.5f})", target,
                  OutputAspect());
    } else {
      REXLOG_INFO("Aspect ratio: ultrawide, but the screen is {:.5f}, 16:9 or narrower, so "
                  "there is nothing to widen; keeping 16:9",
                  OutputAspect());
      mode = "16:9";
    }
  }
  g_ultrawide.store(widen, std::memory_order_relaxed);

  const bool stretch = mode == "stretch";
  const bool fill = mode == "fill";
  if (!stretch && !fill && mode != "16:9") {
    REXLOG_WARN("aspect_ratio = \"{}\" is not one of \"16:9\", \"ultrawide\", \"fill\", "
                "\"stretch\"; keeping 16:9",
                mode);
  }
  // present_allow_overscan_cutoff is not set here: the presenter captures it when it
  // is created, long before this runs, so main.cpp allows it up front and the safe
  // area is what actually decides. 100 crops nothing.
  ApplySettingText("gpu.xenos.present_letterbox", stretch ? "false" : "true");
  ApplySettingText("gpu.xenos.present_safe_area_x", fill ? kSafeAreaFill : kSafeAreaKeepAll);
  ApplySettingText("gpu.xenos.present_safe_area_y", fill ? kSafeAreaFill : kSafeAreaKeepAll);
  REXLOG_INFO("Aspect ratio: {}", stretch ? "stretched to the window"
                                          : fill ? "filling the screen, 16:9 kept, cropped as "
                                                   "much as the screen's shape needs"
                                                 : "16:9 with bars");
}

}  // namespace tb2
