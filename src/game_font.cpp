#include "game_font.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include <rex/logging/log_category.h>

namespace tb2::gamefont {
namespace {

struct Glyph {
  float u0 = 0, v0 = 0, u1 = 0, v1 = 0;  // in the font's picture
  float advance = 0, left = 0;           // in its pixels
};

struct Font {
  bool tried = false, ok = false;
  int width = 0, height = 0;
  float cell = 1;
  Glyph glyphs[128] = {};
  ImFontAtlasRectId rect = ImFontAtlasRectId_Invalid;
};

std::filesystem::path g_dir;
Font g_fonts[2][2];  // face, size (25 / 50)

// The .bcf files: a little-endian header and a table of named sections.
struct Section {
  const uint8_t* data = nullptr;
  size_t size = 0;
};

uint32_t Le32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

// The glyph table keeps the console's byte order.
uint32_t Be32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

float BeFloat(const uint8_t* p) {
  const uint32_t bits = Be32(p);
  float v;
  std::memcpy(&v, &bits, 4);
  return v;
}

Section Find(const std::vector<uint8_t>& file, const char* name) {
  if (file.size() < 24 || Le32(file.data()) != 0x01020304) return {};
  const uint32_t count = Le32(file.data() + 12), table = Le32(file.data() + 16);
  for (uint32_t i = 0; i < count && table + 20ull * (i + 1) <= file.size(); ++i) {
    const uint8_t* entry = file.data() + table + 20 * i;
    const uint32_t label = Le32(entry), size = Le32(entry + 4), offset = Le32(entry + 8);
    if (label + std::strlen(name) >= file.size() || uint64_t(offset) + size > file.size()) continue;
    if (std::strcmp(reinterpret_cast<const char*>(file.data() + label), name) == 0) {
      return {file.data() + offset, size};
    }
  }
  return {};
}

// Where pixel (x, y) of a one-byte-per-pixel Xbox 360 tiled texture is stored.
size_t Tiled(uint32_t x, uint32_t y, uint32_t width) {
  const uint32_t aligned = (width + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << 7;
  const uint32_t micro = (x & 7) + ((y & 6) << 2);
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << 3) + ((y & 1) << 4);
  return ((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
         ((((y & 8) >> 2) + (x >> 3)) & 3) * 64;
}

bool Load(Font& font, const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  const std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const Section texture = Find(file, "_TEXTURE_"), table = Find(file, "_FONTDATA_");
  if (texture.size <= 48 || table.size < 28) return false;
  font.width = (texture.data[4] << 8) | texture.data[5];
  font.height = (texture.data[6] << 8) | texture.data[7];
  if (font.width <= 0 || font.width > 2048 || font.height <= 0 || font.height > 2048) return false;

  for (size_t at = 0; at + 28 <= table.size; at += 28) {
    const uint32_t code = Be32(table.data + at);
    if (code >= 128) continue;
    Glyph& g = font.glyphs[code];
    g.u0 = BeFloat(table.data + at + 4);
    g.v0 = BeFloat(table.data + at + 8);
    g.u1 = BeFloat(table.data + at + 12);
    g.v1 = BeFloat(table.data + at + 16);
    g.advance = float(int32_t(Be32(table.data + at + 20)));
    g.left = float(int32_t(Be32(table.data + at + 24)));
  }
  const Glyph& space = font.glyphs[' '];
  font.cell = (space.v1 - space.v0) * float(font.height);
  if (font.cell < 1) return false;

  ImFontAtlas* atlas = ImGui::GetIO().Fonts;
  ImFontAtlasRect r;
  font.rect = atlas->AddCustomRect(font.width, font.height, &r);
  if (font.rect == ImFontAtlasRectId_Invalid || !atlas->TexData) return false;
  const uint8_t* pixels = texture.data + 48;
  const size_t count = texture.size - 48;
  const int bpp = atlas->TexData->BytesPerPixel;
  for (int y = 0; y < font.height; ++y) {
    auto* out = static_cast<uint8_t*>(atlas->TexData->GetPixelsAt(r.x, r.y + y));
    for (int x = 0; x < font.width; ++x) {
      const size_t at = Tiled(uint32_t(x), uint32_t(y), uint32_t(font.width));
      const uint8_t alpha = at < count ? pixels[at] : 0;
      if (bpp == 4) {
        out[x * 4 + 0] = out[x * 4 + 1] = out[x * 4 + 2] = 255;
        out[x * 4 + 3] = alpha;
      } else {
        out[x] = alpha;
      }
    }
  }
  return true;
}

// The picture that suits this height, loaded the first time it is asked for.
Font* Get(Face face, float height) {
  if (g_dir.empty()) return nullptr;
  const int size = height > 34.0f ? 1 : 0;
  Font& font = g_fonts[int(face)][size];
  if (!font.tried) {
    font.tried = true;
    const std::string name = std::string(face == Face::kAgency ? "Agency" : "Bolt") + (size ? "50" : "25") + ".bcf";
    font.ok = Load(font, g_dir / name);
    if (!font.ok) REXLOG_WARN("Game font {} not loaded ({})", name, (g_dir / name).string());
  }
  return font.ok ? &font : nullptr;
}

}  // namespace

void SetGameRoot(const std::filesystem::path& game_root) {
  g_dir = game_root.empty() ? std::filesystem::path() : game_root / "data" / "system" / "720";
}

float Width(Face face, float height, const std::string& text) {
  const Font* font = Get(face, height);
  if (!font) return -1.0f;
  float width = 0;
  for (const char c : text) {
    const auto code = static_cast<unsigned char>(c);
    if (code >= 128 || font->glyphs[code].advance <= 0) return -1.0f;
    width += font->glyphs[code].advance;
  }
  return width * height / font->cell;
}

void Draw(ImDrawList* dl, Face face, float height, ImVec2 pos, ImU32 color, const std::string& text, float squeeze) {
  const Font* font = Get(face, height);
  if (!font) return;
  ImFontAtlas* atlas = ImGui::GetIO().Fonts;
  ImFontAtlasRect r;
  if (!atlas->GetCustomRect(font->rect, &r)) return;
  const float scale = height / font->cell;
  const auto uv = [&](float u, float v) {
    return ImVec2(r.uv0.x + (r.uv1.x - r.uv0.x) * u, r.uv0.y + (r.uv1.y - r.uv0.y) * v);
  };
  float x = pos.x;
  for (const char c : text) {
    const Glyph& g = font->glyphs[static_cast<unsigned char>(c) & 127];
    const float left = x + g.left * scale * squeeze;
    const float w = (g.u1 - g.u0) * float(font->width) * scale * squeeze;
    if (c != ' ') {
      dl->AddImage(atlas->TexRef, ImVec2(left, pos.y), ImVec2(left + w, pos.y + height), uv(g.u0, g.v0),
                   uv(g.u1, g.v1), color);
    }
    x += g.advance * scale * squeeze;
  }
}

}  // namespace tb2::gamefont
