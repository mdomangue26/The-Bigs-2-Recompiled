// thebigs2 - PlayStation button icons instead of the Xbox ones (tb2.button_icons, "Button icons"
// in the settings menu).
#pragma once

#include <cstdint>

namespace tb2 {

// Whether prompts show PlayStation buttons.
bool PlayStationIcons();

// Called with every file the game has unpacked (sub_8240BD00: source, its size, the new buffer).
// Swaps the 3D buttons over the bases and the controls page's layout; everything else is left alone.
void ReplaceButtonIcons(uint8_t* base, uint32_t source, uint32_t source_size, uint32_t buffer);

// Called once per frame on the game's render thread: redraws the pictures already loaded after
// the setting changed.
void UpdateButtonIcons(uint8_t* base);

// The PlayStation wording of a game string that names a controller part, or null to keep it.
const char* PlayStationString(uint32_t id);

}  // namespace tb2
