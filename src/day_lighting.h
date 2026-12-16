// thebigs2 - day games with early afternoon colours instead of the game's orange dusk
// (tb2.day_lighting, "Day lighting" in the settings menu).
#pragma once

#include <cstdint>

namespace tb2 {

// Called with every file the game has unpacked (sub_8240BD00: source, its size, the new
// buffer). Regrades a day park's colour tables; everything else is left alone.
void RegradeDayLighting(uint8_t* base, uint32_t source, uint32_t source_size, uint32_t buffer);

}  // namespace tb2
