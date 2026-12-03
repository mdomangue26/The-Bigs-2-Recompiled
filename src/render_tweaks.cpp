// thebigs2 - main scene MSAA / predicated tiling; the depth of field NaN fix.
//
// At startup the game (sub_82219148) sets up its main scene render pass
// (engine render-pass table entry 5) with 4x MSAA. A 1280x720 frame at 4x MSAA
// doesn't fit the Xbox 360's 10 MB EDRAM, so it also enables predicated tiling
// with 3 tiles (240-row bands): every frame the GPU replays the scene's
// command buffer once per tile. Emulated, that triples the command processor's
// work for the scene (about 3,800 draws a frame) and renders 4x MSAA. Without
// MSAA, 1280x720 colour + depth (7.4 MB) fits in EDRAM in one piece, so the
// game needs no tiling at all.
//
// Engine setters (renderlib/xbox360), entry = this->table(+3616) + index * 348:
//   sub_82491BF8(this, index, count): +264 tile count, +20 tiling on (count != 0)
//   sub_82491CB8(this, index, type):  +268 multisample type (0 none, 1 2x, 2 4x)
//   sub_82491C20(this, index, tile, ...): tile rectangles (unused without tiling)

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include <rex/logging/log_category.h>
#include <rex/ppc/context.h>
#include <rex/ppc/recompiled_code.h>

#include "game_settings.h"
#include "guest_memory.h"
#include "settings.h"
#include "trace_hook.h"

// tb2.scene_msaa: main scene 4x MSAA as on the Xbox 360, or none (no 3-tile rendering either).
// Which EDRAM emulation path the GPU emulation uses is logged by the SDK ("EDRAM path: ...").

extern "C" REX_FUNC(__imp__sub_82491BF8);
extern "C" REX_FUNC(sub_82491BF8) {
  TB2_TRACE_HOOKED(0x82491BF8);
  if (!tb2::Settings().scene_msaa.Get() && ctx.r5.u32 > 1) {
    REXLOG_INFO("[render] entry {}: predicated tiling ({} tiles) off", ctx.r4.u32, ctx.r5.u32);
    ctx.r5.u64 = 0;
  }
  [[clang::musttail]] return __imp__sub_82491BF8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_82491CB8);
extern "C" REX_FUNC(sub_82491CB8) {
  TB2_TRACE_HOOKED(0x82491CB8);
  if (!tb2::Settings().scene_msaa.Get() && ctx.r5.u32 != 0) {
    REXLOG_INFO("[render] entry {}: multisample type {} -> none", ctx.r4.u32, ctx.r5.u32);
    ctx.r5.u64 = 0;
  }
  [[clang::musttail]] return __imp__sub_82491CB8(ctx, base);
}

// Depth of field blur at a camera cut (the strike-out cameras): on the
// effect's first frame the game's blur radius is 0 and its 16 Gaussian
// weights come out 0/0 = NaN (pixel shader c65-c68, sample offsets c69-c76
// all 0). Both blur passes then write 0 and the frame's composite comes out
// black. A zero-radius blur is a copy: equal weights over the 16 taps (at
// offset 0) make it one. SetPixelShaderConstantF = sub_823BC8E8 (r3 device,
// r4 first register, r5 data, r6 register count); the data is the engine's
// per-frame material constant block (sub_82492B08).
// ---------------------------------------------------------------------------
// Native ultrawide (Hor+): widens the camera's horizontal field of view, so a
// 21:9 or 32:9 screen shows more of the field instead of a cropped or stretched
// 16:9 picture. aspect_ratio = "ultrawide" turns it on; ApplyAspectSettings
// (settings.cpp) resolves the aspect ratio to widen to, normally the screen's own,
// and the hook reads it through tb2::UltrawideAspect(), 0 when off.
//
// sub_823BC810 = SetVertexShaderConstantF (r3 device, r4 first register, r5 data,
// r6 register count). Identified by the shape of the code: its body is identical
// to SetPixelShaderConstantF (sub_823BC8E8) but based at r4+120 instead of
// r4+376, and 376-120 = 256, which is how the Xenos splits its constant bank
// (vertex 0-255, pixel 256-511). The camera matrix arrives in register c0.
//
// The game's own projection, measured in memory (the intro camera):
//   m00 = 1.35800   m11 = -2.41421   [10] = 1.00002   [11] = -0.10000  [14] = 1.0
// m11 = -(1+sqrt(2)) = -cot(22.5 deg), i.e. a 45 degree vertical field of view,
// and m00 = cot(fov/2)/aspect = 2.41421/1.77778 = 1.358.
//
// The frame stays 16:9 - it is tied to the Xbox 360's EDRAM size and cannot grow -
// so the widened scene is drawn squeezed into it and only comes out right once the
// presenter stretches it to the screen. It is anamorphic, which is why
// aspect_ratio = "ultrawide" also presents stretched. The original values are put
// back after the call, so the engine's own buffer is untouched and only what
// reaches the GPU changes.
//
// The signature is deliberately NOT tied to the field of view, nor to single
// elements of the matrix. The intro, the menus and every camera in a match use
// different fields of view, and in a match c0 carries the projection already
// multiplied by the view, which leaves m00 negative and row 3 rotated. What holds
// in every case are the lengths of the rows; the body explains it.
//
// The 2D is left alone on purpose. The only non-perspective matrix that reaches c0
// is the identity, so the HUD and the menus emit their vertices in clip space
// already and there is no projection to scale: on an ultrawide screen they come out
// as wide as the stretch makes them.
//
// Diagnostic: one log line per kind of matrix that passes through c0, so a new
// pass can be recognised without RenderDoc (grep the log for "[fov] c0").
// Perspectives are told apart by their aspect ratio, which stays put however the
// camera moves. Orthographic and affine matrices are told apart by kind alone:
// their aspect ratio drifts by itself, and keyed on it they once filled the log
// with 218 KB in half a match. Capped at kLogMatrixLimit lines all the same.
constexpr int kLogMatrixLimit = 24;
std::atomic<int> g_matrices_logged{0};

// True the first time `key` (never 0, which marks a free slot) is seen. Safe
// against two threads seeing the same new key at once: only one of them wins.
static bool FirstSighting(uint64_t key) {
  static std::atomic<uint64_t> seen[kLogMatrixLimit]{};
  for (auto& slot : seen) {
    uint64_t current = 0;
    if (slot.compare_exchange_strong(current, key)) return true;
    if (current == key) return false;
  }
  return false;  // table full
}

extern "C" REX_FUNC(__imp__sub_823BC810);
extern "C" REX_FUNC(sub_823BC810) {
  TB2_TRACE_HOOKED(0x823BC810);
  const double target = tb2::UltrawideAspect();  // 0 = off
  const uint32_t count = ctx.r6.u32, data = ctx.r5.u32;
  // The camera matrix always arrives in register c0, measured at run time.
  if (target <= 1.0 || !data || count < 4 || count > 256 || ctx.r4.u32 != 0) {
    [[clang::musttail]] return __imp__sub_823BC810(ctx, base);
  }
  float m[16] = {};
  auto load = [&](uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; ++i) {
      uint32_t bits;
      std::memcpy(&bits, GuestPtr(base, data + i * 4), 4);
      bits = __builtin_bswap32(bits);
      std::memcpy(&m[i], &bits, 4);
    }
  };
  auto norm3 = [](const float* v) {
    return std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]);
  };
  auto note = [&](const char* kind, double row0, double row1, double row3, double aspect,
                  bool widened) {
    if (g_matrices_logged.fetch_add(1) >= kLogMatrixLimit) return;
    REXLOG_INFO("[fov] c0 {}: |row 0| {:.5f} |row 1| {:.5f} |row 3| {:.5f} aspect {:.5f} "
                "(m00 {:.5f} m11 {:.5f} row 3 {:.3f} {:.3f} {:.3f} {:.3f}) -> {}",
                kind, row0, row1, row3, aspect, m[0], m[5], m[12], m[13], m[14], m[15],
                widened ? "WIDENED" : "left alone");
  };
  const bool log_matrices = g_matrices_logged.load(std::memory_order_relaxed) < kLogMatrixLimit;

  // Row-major with clip = M * pos: row 0 (indices 0..3) gives clip.x and row 3
  // (12..15) gives clip.w. In the menus c0 holds the projection on its own, but in
  // a match it holds M = P * V, with the camera's rotation and position already
  // inside: m00 is then not the projection's m00 (it even comes out negative) and
  // the aspect ratio cannot be read off single elements.
  //
  // What does not depend on the view are the LENGTHS of the rows. With V rigid
  // (a rotation R plus a translation) and P a diagonal perspective:
  //   row 3 of M = row 2 of R, plus the translation -> its xyz part has length 1
  //   row 0 of M = m00 * row 0 of R                 -> its xyz part has length m00
  //   row 1 of M = m11 * row 1 of R                 -> its xyz part has length |m11|
  // so |row 1| / |row 0| is the projection's aspect ratio, 16:9, whatever the field
  // of view and wherever the camera points. It holds just as well for the bare
  // projection of the menus, where R is the identity. Shadow maps are square, so
  // they come out 1:1, and anything orthographic or affine has |row 3| = 0, so both
  // stay out of it.
  //
  // c0 is set once per draw and most of those are not a camera, so the cheap half
  // of the test goes first: four floats and one square root reject everything
  // orthographic or affine.
  load(12, 16);
  const double row3 = norm3(&m[12]);
  const bool persp = row3 > 0.99 && row3 < 1.01;
  if (!persp) {
    if (log_matrices) {
      // w = 1 is orthographic or affine (the 2D's identity among them).
      const bool ortho = std::fabs(m[15] - 1.0f) < 0.01f;
      static std::atomic<bool> noted[2]{};
      if (!noted[ortho].load(std::memory_order_relaxed) && !noted[ortho].exchange(true)) {
        load(0, 7);
        const double row0 = norm3(&m[0]), row1 = norm3(&m[4]);
        note(ortho ? "orthographic/affine" : "other", row0, row1, row3,
             row0 > 1e-6 ? row1 / row0 : 0.0, false);
      }
    }
    [[clang::musttail]] return __imp__sub_823BC810(ctx, base);
  }
  load(0, 7);
  const double row0 = norm3(&m[0]), row1 = norm3(&m[4]);
  const double aspect = row0 > 1e-6 ? row1 / row0 : 0.0;
  const bool camera = std::isfinite(aspect) && aspect > 1.74 && aspect < 1.82;

  if (log_matrices) {
    // Keyed on the aspect ratio rather than on the bits: keyed on the exact floats,
    // a moving camera in a match would use up every slot on its own.
    const double bucket = std::isfinite(aspect) ? std::clamp(aspect, 0.0, 999.0) : 0.0;
    const uint64_t key =
        (1ull << 63) | (uint64_t(camera) << 32) | uint32_t(bucket * 100.0 + 0.5);
    if (FirstSighting(key)) note("perspective", row0, row1, row3, aspect, camera);
  }
  if (!camera) {
    [[clang::musttail]] return __imp__sub_823BC810(ctx, base);
  }

  // Multiplying row 0 by k scales clip.x, which for a perspective is exactly a
  // wider horizontal field of view (Hor+): S * (P * V) = (S * P) * V, with
  // S = diag(k, 1, 1, 1). The frame is still 16:9, so the result is squeezed, and
  // the presenter's stretch undoes that: correct geometry and more field at the
  // sides.
  const double k = (16.0 / 9.0) / target;
  uint8_t* patched_at[4] = {};
  uint32_t original_bits[4] = {};
  for (uint32_t i = 0; i < 4; ++i) {
    if (m[i] == 0.0f) continue;  // scaling a zero changes nothing
    const float wanted = float(double(m[i]) * k);
    uint32_t bits;
    std::memcpy(&bits, &wanted, 4);
    patched_at[i] = GuestPtr(base, data + i * 4);
    std::memcpy(&original_bits[i], patched_at[i], 4);
    const uint32_t be = __builtin_bswap32(bits);
    std::memcpy(patched_at[i], &be, 4);
  }
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 6) {
    REXLOG_INFO("[fov] ultrawide camera: |row 0| {:.5f} -> {:.5f} (aspect {:.5f} -> "
                "{:.5f}, horizontal {:.1f} -> {:.1f} degrees)",
                row0, row0 * k, aspect, target, 2 * 57.29578 * std::atan(1.0 / row0),
                2 * 57.29578 * std::atan(1.0 / (row0 * k)));
  }
  __imp__sub_823BC810(ctx, base);
  // The engine's buffer goes back as it was: only what reached the GPU changed.
  for (uint32_t i = 0; i < 4; ++i)
    if (patched_at[i]) std::memcpy(patched_at[i], &original_bits[i], 4);
}

extern "C" REX_FUNC(__imp__sub_823BC8E8);
extern "C" REX_FUNC(sub_823BC8E8) {
  TB2_TRACE_HOOKED(0x823BC8E8);
  if (ctx.r4.u32 == 65 && ctx.r6.u32 == 4) {
    auto at = [&](uint32_t i) {
      return GuestPtr(base, ctx.r5.u32 + i * 4);
    };
    bool all_nan = true;
    for (uint32_t i = 0; i < 16 && all_nan; ++i) {
      uint32_t v;
      std::memcpy(&v, at(i), 4);
      v = __builtin_bswap32(v);
      all_nan = (v & 0x7F800000u) == 0x7F800000u && (v & 0x7FFFFFu);
    }
    if (all_nan) {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 5)
        REXLOG_INFO("[render] depth of field blur with NaN weights (radius 0): made a copy");
      const uint32_t sixteenth = __builtin_bswap32(0x3D800000u);  // 1/16
      for (uint32_t i = 0; i < 16; ++i) std::memcpy(at(i), &sixteenth, 4);
    }
  }
  [[clang::musttail]] return __imp__sub_823BC8E8(ctx, base);
}
