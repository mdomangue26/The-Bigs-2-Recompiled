// thebigs2 - user settings file, display mode, and bring-your-own disc image.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <map>
#include <functional>
#include <string>

namespace tb2 {

// Where thebigs2.toml lives: config/ next to a portable AppImage; next to the
// executable if one is already there (portable install); otherwise
// $XDG_CONFIG_HOME/thebigs2/ (~/.config/...) on Linux or %APPDATA%\thebigs2\
// on Windows.
std::filesystem::path ResolveConfigPath(const std::filesystem::path& exe_dir_default);

// The Mac build: 1x and host render targets by default (see the settings template).
bool MacProfile();
// True in the PlayStation 5 build: PlayStation buttons by default, everything the
// game writes in the title's folder (/app0).
bool Ps5Profile();

// The main menu's ONLINE entry. Left out on the PlayStation 5 for now; TB2_NO_ONLINE=1 leaves it
// out anywhere (to check that menu on a PC).
bool OnlineAvailable();

// Running from thebigs2.app (macOS).
bool InAppBundle();

// ~/Library/Application Support/thebigs2: the Mac's settings, saves and game files.
std::filesystem::path MacDataFolder();

// Saves (and the extracted game) when not portable: where the SDK put them before
// (~/.local/share/thebigs2 on Linux), MacDataFolder() on macOS.
std::filesystem::path DefaultUserRoot();

// Logs when they can't go next to the executable (~/Library/Logs/thebigs2 on macOS).
std::filesystem::path DefaultLogRoot(const std::filesystem::path& user_root);

// Steam Deck build: the Deck AppImage sets TB2_PROFILE=steamdeck, which
// switches the defaults (and the settings file written on first launch) to
// 1x, host render targets, the game's own texture filtering and no keyboard.
bool SteamDeckProfile();

// Writes the commented template if the file does not exist yet.
void EnsureConfigFile(const std::filesystem::path& config_path);

// Sets (or adds) `key = "value"` in the config file, keeping everything else.
void SaveConfigString(const std::filesystem::path& config_path, std::string_view key,
                      std::string_view value);

// Sets `key = literal` (a TOML value: 2, true, "fsi") in the config file,
// keeping everything else; a commented-out `# key = ...` line (how the
// template leaves automatic settings) is uncommented, and a key the file
// lacks is added at its end. std::nullopt comments the key out, so its
// default applies.
void SaveConfigValue(const std::filesystem::path& config_path, std::string_view key,
                     const std::optional<std::string>& literal);

// "value" as a TOML basic string.
std::string QuoteConfigString(std::string_view value);

// The settings the config file sets (uncommented lines), as TOML literals; the
// first line wins for a key set twice. Keys under a [table] come as table.key.
std::map<std::string, std::string> ReadConfigValues(const std::filesystem::path& config_path);

// True if logs can be written next to the executable.
bool ExeDirWritable();

// The directory a user would think of as "where the game is": the folder that
// holds the AppImage when running from one, else the executable's folder.
std::filesystem::path LauncherFolder();

// AppImage in a writable folder: everything lives in subfolders next to it
// (game/, config/, saves/, cache/, logs/) instead of ~/.config and
// ~/.local/share.
bool PortableMode();

// First portable run in a folder: copies the saves (from `old_user_data`) and
// the settings file (~/.config/thebigs2) of a non-portable install into the
// portable folders, if those don't exist yet. The originals are kept. The
// Steam Deck profile copies only the saves.
void MigrateToPortable(const std::filesystem::path& old_user_data);

// --- Disc image -----------------------------------------------------------

std::string IsoPathSetting();
void SetIsoPathSetting(const std::string& path);

// Checks that `iso` is a readable Xbox 360 disc image (full dump or XISO)
// whose default.xex is the exact one this build was recompiled from.
// On failure returns false and fills `error` with a user-facing message.
bool CheckIso(const std::filesystem::path& iso, std::string& error);

// Looks for a matching *.iso next to the launcher. Returns empty if none.
std::filesystem::path FindIsoNearLauncher();

// True if `dir` holds a complete extraction made by ExtractIso.
bool IsExtractedGame(const std::filesystem::path& dir);

// Extracts every file of the disc image into `dest` (via `dest`.partial, so
// an interrupted run is never mistaken for a finished one). `progress` gets
// 0..100 now and then, from the calling thread, and cancels by returning
// false. Blocking; run off the UI thread.
bool ExtractIso(const std::filesystem::path& iso, const std::filesystem::path& dest,
                const std::function<bool(int)>& progress, std::string& error);

// --- Display --------------------------------------------------------------

// Applies display_resolution / display_refresh_rate to the game window, then
// refreshes OutputAspect and re-applies the aspect settings, since the output's
// shape may have changed. Must run on the UI thread. `startup` also sizes a
// windowed window.
void ApplyDisplaySettings(bool startup);

// The aspect ratio of what the game presents into (the window, or the display
// mode before the window exists): what aspect_ratio = "ultrawide" widens the
// camera to, unless ultrawide_aspect fixes a value.
// Reads a cached value, so any thread. 0 until RefreshOutputAspect has run.
double OutputAspect();

// Re-reads the output's shape into that cache. Queries SDL's video subsystem,
// so it MUST run on the UI thread; ApplyDisplaySettings calls it. True when the
// aspect ratio changed.
bool RefreshOutputAspect();

// The aspect ratio the camera is widened to, as ApplyAspectSettings resolved
// it; 0 when aspect_ratio is not "ultrawide" or the screen is not wider than
// 16:9. Read by the render hook on every draw: lock-free, any thread.
double UltrawideAspect();

// Applies aspect_ratio: 16:9 with bars, a wider camera (ultrawide), an
// aspect-correct crop (fill) or stretch, through the SDK presenter's
// gpu.xenos.present_* settings and UltrawideAspect. Call once the SDK's
// modules are up (App::OnInit) and again whenever aspect_ratio changes; the
// presenter picks the new values up on the next frame. Any thread.
void ApplyAspectSettings();

// A Bink video started (true) or the last one ended (false). While one plays,
// ApplyAspectSettings presents 16:9 with bars and doesn't widen the camera,
// whatever aspect_ratio says: videos are flat 16:9 pictures, so "ultrawide" (and
// "stretch") would only stretch them and "fill" would crop them. Any thread.
void SetVideoPlaying(bool playing);

// Re-applies the exclusive-fullscreen mode whenever the window (re)enters
// fullscreen; `post_to_ui` must run the callback on the UI thread.
void InstallDisplayWatch(std::function<void(std::function<void()>)> post_to_ui);

}  // namespace tb2

// hooks.cpp
void TB2_Md5(const void* data, size_t size, uint8_t out[16]);
