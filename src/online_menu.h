// thebigs2 - what ONLINE on the main menu does before the game's own online
// menu: turns on the Xbox Live stand-in (online.h) with the player's name, and
// signs in to OpenJam (openjam.h) with the account in openjam_online.ini.
// Nothing is drawn: hosting or joining is decided at the game's Search.

#pragma once

#include <filesystem>

namespace tb2 {

// Once, at startup: openjam_online.ini lives next to config_path.
void InitOnlineMenu(std::filesystem::path config_path);

// ONLINE was picked. Call from a game thread.
void StartOnline();

}  // namespace tb2
