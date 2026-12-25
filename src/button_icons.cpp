// thebigs2 - PlayStation button icons (button_icons.h).
//
// The game's button pictures are 24 textures in data/frontend/fecmn.tex, used by every screen and
// the HUD: a 48-byte header (+4 width, +6 height, +11 bits per pixel, +12 a hash of the contents,
// all big endian), then A R G B pixels in the console's 2D tiling. The hash tells which picture it
// is. sub_82496E08 makes a texture from one (most are stored, not packed, so they don't go through
// the unpacker) and returns its index in the renderer's table, whose entries say where the pixels
// went. Writing there changes the picture, also later while the game runs.
//
// The pictures are our own (tools/gen_button_icons.py draws assets/icons/playstation.rgba). They
// go by the position of the button on the pad: LT is L2 and LB is L1. (The PS3 game swapped them,
// but with a PlayStation pad this port gets LT from L2.)
//
// The buttons over the bases are 3D models, data/models/buttonmodels.big: a coloured dome and a
// white letter, triangle strips of {x, y, z, ARGB}. The dome gets dark, the letter's vertices and
// indices are rewritten as the symbol. The L1 / L2 / R1 / R2 models already read that way.
//
// The pause menu's controls page (igpausecontrols.txt) places the buttons on the controller
// picture: there the left stick and the d-pad trade places.

#include "button_icons.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "game_settings.h"
#include "guest_memory.h"
#include "trace_hook.h"

namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
const unsigned char kPixels[] = {
#embed "../assets/icons/playstation.rgba"
};
#pragma clang diagnostic pop

constexpr uint32_t kHeader = 48;

struct Icon {
  std::string_view name;
  uint32_t hash;  // of the Xbox picture
  uint32_t size;  // width and height
};
// The order of tools/gen_button_icons.py.
constexpr Icon kIcons[] = {
    {"a_button", 0x29D1B1A0, 32},
    {"b_button", 0xB592B400, 32},
    {"x_button", 0x51FD6540, 32},
    {"y_button", 0x6B1A0A80, 32},
    {"LBbutton", 0x275DDEA0, 32},
    {"RBbutton", 0x02146D60, 32},
    {"LTbutton", 0x55D59E80, 32},
    {"RTbutton", 0x9FD4C900, 32},
    {"a_button_ig", 0xB16665E0, 64},
    {"b_button_ig", 0x3BCD1E20, 64},
    {"x_button_ig", 0x8F3FEF00, 64},
    {"y_button_ig", 0x1FD96D60, 64},
    {"LBbutton_ig", 0x102D16C0, 64},
    {"RBbutton_ig", 0xC3777C80, 64},
    {"LTbutton_ig", 0x8DDD3FE0, 64},
    {"RTbutton_ig", 0x09DE4900, 64},
    {"butback", 0x7B6FE740, 64},
    {"butstart", 0xC5776B20, 64},
    {"dpad", 0xD764EF20, 64},
    {"analog", 0x36F5B440, 64},
    {"controller", 0x26944E00, 256},
    {"controllerhigh", 0xF6B35C40, 128},
    {"controllerout1", 0x75840D20, 128},
    {"controllerout2", 0x453E7440, 128},
};

constexpr size_t PixelBytes() {
  size_t bytes = 0;
  for (const Icon& icon : kIcons) bytes += size_t(icon.size) * icon.size * 4;
  return bytes;
}
static_assert(sizeof(kPixels) == PixelBytes(), "run tools/gen_button_icons.py");

uint32_t LoadBE32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
uint32_t LoadLE32(const uint8_t* p) {
  return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0];
}
void StoreBE32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (24 - 8 * i));
}
void StoreBE16(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}
void StoreFloat(uint8_t* p, float v) {
  uint32_t bits;
  std::memcpy(&bits, &v, 4);
  StoreBE32(p, bits);
}

// Where a pixel of a 32-bit texture sits in the Xbox 360's 2D tiling, in pixels. width: a
// multiple of 32.
uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t width) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * (width >> 5)) << 9;
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << 2;
  const uint32_t o =
      macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << 5) + ((y & 1) << 4);
  return (((o & ~511u) << 3) + ((o & 448) << 2) + (o & 63) + ((y & 16) << 7) +
          ((((((y & 8) >> 2) + (x >> 3)) & 3) << 6))) >>
         2;
}

// The pictures the game has loaded.
struct Loaded {
  uint32_t renderer = 0;
  uint32_t index = 0;         // in its texture table
  std::vector<uint8_t> xbox;  // the game's own pixels
};
std::mutex g_mutex;
std::array<Loaded, std::size(kIcons)> g_loaded;
bool g_shown = false;  // what the loaded pictures show: PlayStation?

bool IsIcon(const uint8_t* file, const Icon& icon) {
  return LoadBE32(file + 12) == icon.hash && LoadBE32(file + 4) == (icon.size << 16 | icon.size) &&
         file[11] == 32;
}

// The pixels of a loaded picture, or null when that place in the table is something else by now.
// The renderer: +3624 the texture table, whose +20 is the number of entries and +24 the entries, 80
// bytes each: +0 users, +4 name, +60 width, +64 height, +72 pixels.
uint8_t* TexturePixels(uint8_t* base, const Loaded& loaded, const Icon& icon) {
  if (!loaded.renderer) return nullptr;
  const uint32_t table = LoadBE32(GuestPtr(base, loaded.renderer + 3624));
  if (!table || loaded.index >= LoadBE32(GuestPtr(base, table + 20))) return nullptr;
  const uint32_t entries = LoadBE32(GuestPtr(base, table + 24));
  if (!entries) return nullptr;
  const uint8_t* entry = GuestPtr(base, entries + loaded.index * 80);
  const char* name = reinterpret_cast<const char*>(entry + 4);
  const uint32_t pixels = LoadBE32(entry + 72);
  if (int32_t(LoadBE32(entry)) <= 0 || std::string_view(name, strnlen(name, 56)) != icon.name ||
      LoadBE32(entry + 60) != icon.size || LoadBE32(entry + 64) != icon.size || !pixels)
    return nullptr;
  return GuestPtr(base, pixels);
}

bool Draw(uint8_t* base, size_t index, bool playstation) {
  const Loaded& loaded = g_loaded[index];
  const uint32_t size = kIcons[index].size;
  uint8_t* pixels = TexturePixels(base, loaded, kIcons[index]);
  if (!pixels) return false;
  if (!playstation) {
    std::memcpy(pixels, loaded.xbox.data(), loaded.xbox.size());
    return true;
  }
  const uint8_t* rgba = kPixels;
  for (size_t i = 0; i < index; ++i) rgba += size_t(kIcons[i].size) * kIcons[i].size * 4;
  for (uint32_t y = 0; y < size; ++y) {
    for (uint32_t x = 0; x < size; ++x, rgba += 4) {
      uint8_t* argb = pixels + TiledOffset(x, y, size) * 4;
      argb[0] = rgba[3];
      argb[1] = rgba[0];
      argb[2] = rgba[1];
      argb[3] = rgba[2];
    }
  }
  return true;
}

// --- The buttons over the bases ---------------------------------------------

struct Point {
  float x, z;  // z grows towards the top of the symbol
};

// The symbol as closed bands: pairs of points (outer, inner) make a triangle strip each.
std::vector<std::vector<Point>> Symbol(char button) {
  constexpr float kPi = 3.14159265f;
  std::vector<std::vector<Point>> strips;
  auto outline = [&](std::vector<Point> corners, float inner) {
    std::vector<Point> strip;
    for (size_t i = 0; i <= corners.size(); ++i) {
      const Point p = corners[i % corners.size()];
      strip.push_back(p);
      strip.push_back({p.x * inner, p.z * inner});
    }
    strips.push_back(std::move(strip));
  };
  if (button == 'A') {  // cross
    constexpr float q = 0.0100f, h = 0.0017f;
    for (const float s : {1.0f, -1.0f})
      strips.push_back({{-q - h, s * (-q + h)}, {-q + h, s * (-q - h)}, {q - h, s * (q + h)}, {q + h, s * (q - h)}});
  } else if (button == 'B') {  // circle
    std::vector<Point> corners;
    for (int i = 0; i < 28; ++i)
      corners.push_back({0.0125f * std::cos(i * kPi / 14), 0.0125f * std::sin(i * kPi / 14)});
    outline(corners, 0.73f);
  } else if (button == 'X') {  // square
    constexpr float q = 0.0107f;
    outline({{-q, -q}, {q, -q}, {q, q}, {-q, q}}, 0.70f);
  } else {  // triangle, around its centre
    constexpr float r = 0.0145f;
    outline({{0, r}, {r * 0.866f, -r * 0.5f}, {-r * 0.866f, -r * 0.5f}}, 0.58f);
  }
  return strips;
}

struct Part {
  uint8_t* data = nullptr;
  uint32_t size = 0;
};

// The part of a model file whose name starts and ends like this. The file: +0 magic, +12 the
// number of parts, +16 the table's offset, 20 bytes per part {name, size, data, ...}, little endian.
Part FindPart(uint8_t* file, uint32_t file_size, std::string_view start, std::string_view end) {
  const uint32_t count = LoadLE32(file + 12), table = LoadLE32(file + 16);
  if (count > 64 || table > file_size || file_size - table < count * 20) return {};
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* entry = file + table + i * 20;
    const uint32_t name_at = LoadLE32(entry), size = LoadLE32(entry + 4), data = LoadLE32(entry + 8);
    if (name_at >= file_size || data > file_size || size > file_size - data) continue;
    const char* text = reinterpret_cast<const char*>(file + name_at);
    const std::string_view name(text, strnlen(text, file_size - name_at));
    if (name.starts_with(start) && name.ends_with(end)) return {file + data, size};
  }
  return {};
}

constexpr uint32_t kVertex = 16;  // x, y, z, ARGB

bool ReplaceModel(uint8_t* file, uint32_t size) {
  struct Model {
    char button;
    uint32_t size;
    std::string_view letter;  // the letter's mesh; the A's dome is called ButtonY too
    uint32_t color;
  };
  constexpr Model kModels[] = {{'A', 6344, "Trim_Char_A", 0xFF7CA0FF},
                               {'B', 10184, "Trim_Char_B", 0xFFFF5C60},
                               {'X', 6344, "Trim_Char_X", 0xFFF082D6},
                               {'Y', 5832, "Trim_Char_Y", 0xFF40D6AA}};
  for (const Model& model : kModels) {
    if (size != model.size) continue;
    const Part dome = FindPart(file, size, "Button", "Shape Vertices 0");
    const Part vertices = FindPart(file, size, model.letter, "Shape Vertices 0");
    const Part indices = FindPart(file, size, model.letter, "Shape Indices 0");
    if (!dome.data || !vertices.data || !indices.data) continue;

    // The letter's middle (its node moves that onto the dome's) and its top.
    float low[3], high[3];
    for (uint32_t v = 0; v < vertices.size / kVertex; ++v) {
      for (int k = 0; k < 3; ++k) {
        const uint32_t bits = LoadBE32(vertices.data + v * kVertex + k * 4);
        float value;
        std::memcpy(&value, &bits, 4);
        low[k] = v ? std::min(low[k], value) : value;
        high[k] = v ? std::max(high[k], value) : value;
      }
    }
    std::vector<Point> points;
    std::vector<uint32_t> strip;  // one strip, joined by triangles without area, seen from both sides
    for (const std::vector<Point>& band : Symbol(model.button)) {
      const uint32_t first = uint32_t(points.size()), count = uint32_t(band.size());
      points.insert(points.end(), band.begin(), band.end());
      if (!strip.empty()) {
        strip.push_back(strip.back());
        strip.push_back(first);
      }
      for (uint32_t i = 0; i < count; ++i) strip.push_back(first + i);
      // Back again. The counts are even, so one extra index gives the way back the other winding.
      strip.push_back(first + count - 1);
      for (uint32_t i = count; i-- > 0;) strip.push_back(first + i);
    }
    if (points.size() > vertices.size / kVertex || strip.size() > indices.size / 2) return false;

    for (uint32_t v = 0; v < dome.size / kVertex; ++v)
      StoreBE32(dome.data + v * kVertex + 12, 0xFF1A1B20);
    for (uint32_t v = 0; v < vertices.size / kVertex; ++v) {
      const Point p = v < points.size() ? points[v] : points[0];
      uint8_t* out = vertices.data + v * kVertex;
      StoreFloat(out, (low[0] + high[0]) * 0.5f + p.x);
      StoreFloat(out + 4, high[1]);
      StoreFloat(out + 8, (low[2] + high[2]) * 0.5f + p.z);
      StoreBE32(out + 12, model.color);
    }
    for (uint32_t i = 0; i < indices.size / 2; ++i)
      StoreBE16(indices.data + i * 2, i < strip.size() ? strip[i] : strip.back());
    REXLOG_INFO("Button icons: 3D button {} drawn as PlayStation", model.button);
    return true;
  }
  return false;
}

// --- The controls page --------------------------------------------------------

constexpr uint32_t kControlsSize = 21644;
constexpr std::string_view kControlsStart = "cFEScreen IGPauseControls";

// The left stick and the d-pad trade places; the stick's line and label go along on all four
// pages. Every number keeps its length: the file has to keep its own.
bool MoveControls(char* text) {
  constexpr std::pair<std::string_view, std::string_view> kMoves[] = {
      {"File=\"dpad.bct\"\nX=0.33594\nY=0.45703\n", "File=\"dpad.bct\"\nX=0.24414\nY=0.33203\n"},
      {"cFEBitmap analogL\n{\nFile=\"analog.bct\"\nX=0.25195\nY=0.33984\n",
       "cFEBitmap analogL\n{\nFile=\"analog.bct\"\nX=0.34375\nY=0.46484\n"},
      // The letters on the sticks: left aligned for "LS" / "RS", so a single letter starts further in.
      {"\nX=0.26758\nY=0.36332\n", "\nX=0.38058\nY=0.49020\n"},
      {"\nX=0.55468\nY=0.49220\n", "\nX=0.57368\nY=0.49020\n"},
      {"cFEShape l_stick\n{\nX=0.27224\nY=0.50790\nW=0.05289\n",
       "cFEShape l_stick\n{\nX=0.27224\nY=0.65490\nW=0.11000\n"},
      {"cFEShape l_stick\n{\nX=0.27183\nY=0.50790\nW=0.05289\n",
       "cFEShape l_stick\n{\nX=0.27183\nY=0.65490\nW=0.11000\n"},
      {"cFEWidget cFEWidget\n{\nX=-0.07011\nY=0.44469\n", "cFEWidget cFEWidget\n{\nX=-0.07011\nY=0.59169\n"},
      {"cFEWidget cFEWidget\n{\nX=-0.07011\nY=0.44244\n", "cFEWidget cFEWidget\n{\nX=-0.07011\nY=0.58944\n"},
      {"cFEWidget cFEWidget\n{\nX=-0.06888\nY=0.44018\n", "cFEWidget cFEWidget\n{\nX=-0.06888\nY=0.58718\n"},
      {"cFEWidget cFEWidget\n{\nX=-0.02706\nY=0.44018\n", "cFEWidget cFEWidget\n{\nX=-0.02706\nY=0.58718\n"},
  };
  std::string page(text, kControlsSize);
  for (const auto& [from, to] : kMoves) {
    size_t at = page.find(from);
    if (at == std::string::npos || from.size() != to.size()) return false;
    for (; at != std::string::npos; at = page.find(from, at + to.size()))
      page.replace(at, from.size(), to);
  }
  std::memcpy(text, page.data(), page.size());
  return true;
}

}  // namespace

namespace tb2 {

bool PlayStationIcons() { return Settings().button_icons.Get() == "playstation"; }

void ReplaceButtonIcons(uint8_t* base, uint32_t source, uint32_t source_size, uint32_t buffer) {
  if (!buffer || !source || source_size < 8 || source == buffer) return;
  const uint32_t size = LoadBE32(GuestPtr(base, source));  // unpacked
  uint8_t* data = GuestPtr(base, buffer);

  if (size == kControlsSize) {
    char* text = reinterpret_cast<char*>(data);
    if (PlayStationIcons() && std::string_view(text, kControlsStart.size()) == kControlsStart &&
        !MoveControls(text))
      REXLOG_WARN("Button icons: igpausecontrols.txt not as expected, left as it is");
    return;
  }
  if (size > 5000 && size < 11000 && PlayStationIcons() && LoadLE32(data) == 0x01020304)
    ReplaceModel(data, size);
}

void UpdateButtonIcons(uint8_t* base) {
  const bool playstation = PlayStationIcons();
  std::lock_guard lock(g_mutex);
  if (playstation == g_shown) return;
  g_shown = playstation;
  size_t drawn = 0;
  for (size_t i = 0; i < std::size(kIcons); ++i) {
    if (Draw(base, i, playstation)) ++drawn;
  }
  REXLOG_INFO("Button icons: {} ({} pictures)", playstation ? "PlayStation" : "Xbox", drawn);
}

const char* PlayStationString(uint32_t id) {
  switch (id) {
    case 531: return "Press OPTIONS button to exit";
    case 4184: return "PRESS OPTIONS";
    case 6013: return "Press OPTIONS button";
    case 81008: return "Press OPTIONS to Join";
    case 4049:  // on the stick's picture
    case 10841: return "L";
    case 4050:
    case 10842: return "R";
    case 10846: return "PITCHOUT(+L2 button)";
    case 39600: return "Reconnect controller #%d";
    case 39601: return "Controller unplugged";
    case 39602: return "The controller has been disconnected. Please reconnect the controller.";
    case 39801: return "L2";
    default: return nullptr;
  }
}

}  // namespace tb2

// sub_82496E08(renderer, texture file, name, ...) returns the texture's index in the table.
extern "C" REX_FUNC(__imp__sub_82496E08);
extern "C" REX_FUNC(sub_82496E08) {
  TB2_TRACE_HOOKED(0x82496E08);
  const uint32_t renderer = ctx.r3.u32, file = ctx.r4.u32;
  __imp__sub_82496E08(ctx, base);
  if (!renderer || !file || ctx.r3.s32 < 0) return;
  const uint8_t* data = GuestPtr(base, file);
  for (size_t i = 0; i < std::size(kIcons); ++i) {
    if (!IsIcon(data, kIcons[i])) continue;
    std::lock_guard lock(g_mutex);
    g_loaded[i].renderer = renderer;
    g_loaded[i].index = ctx.r3.u32;
    g_loaded[i].xbox.assign(data + kHeader, data + kHeader + kIcons[i].size * kIcons[i].size * 4);
    if (g_shown) Draw(base, i, true);
    return;
  }
}
