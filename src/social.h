// thebigs2 - SERVER OPENJAM's social window (friends, messages, rooms, voice). F8 or
// Back+X opens it over the game.

#pragma once

#include <filesystem>
#include <string>

namespace tb2 {

// From the app's OnInit, after InitOnlineMenu. dir: the settings folder.
void InitSocial(const std::filesystem::path& dir);
// A short notice over the game. From any thread.
void SocialNotice(const std::string& text);

}  // namespace tb2
