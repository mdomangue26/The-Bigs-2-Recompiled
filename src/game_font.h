// The game's own lettering (data/system/720/*.bcf), read from the player's game
// files at run time. ASCII only: callers fall back to the app font otherwise.
#pragma once

#include <filesystem>
#include <string>

#include <imgui.h>

namespace tb2::gamefont {

enum class Face { kAgency, kBolt };  // titles and names / everything else

void SetGameRoot(const std::filesystem::path& game_root);

// Width in pixels of `text` with a cell `height` pixels tall, or a negative
// number when the game font cannot show it (missing files or characters).
float Width(Face face, float height, const std::string& text);

// Draws it; `squeeze` narrows the letters (1 = as designed).
void Draw(ImDrawList* dl, Face face, float height, ImVec2 pos, ImU32 color, const std::string& text,
          float squeeze = 1.0f);

}  // namespace tb2::gamefont
