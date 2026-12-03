// Bink videos (data/misc/*.bik: the intro logos and trailer, award and Hall of
// Fame clips) always play at 16:9 with bars, whatever aspect_ratio says. With
// "ultrawide" (and "stretch") the presenter stretches the whole frame, which is
// right for the widened 3D camera but distorts a video; "fill" would crop it.
//
// A video is recognised by its file: the player opens the .bik with CreateFileA
// when the video starts and keeps the handle until it ends (measured: the
// 2KSports logo's handle lives exactly as long as the logo plays, and the next
// video's file is opened right after it is closed). Both functions are the
// XDK's xapilib, reached through the game's file I/O table (0x825CCA58):
//
//   sub_823A65C8 = CreateFileA(r3 name, r4 access, r5 share, r6 security,
//                  r7 disposition, r8 flags, r9 template) -> r3 handle or -1.
//                  Calls RtlInitAnsiString, then table slot +12 (NtCreateFile).
//   sub_823A63B8 = CloseHandle(r3 handle) -> r3 1 / 0. Table slot +4 (NtClose).

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>

#include <rex/logging/log_category.h>
#include <rex/ppc/context.h>
#include <rex/ppc/recompiled_code.h>

#include "guest_memory.h"
#include "settings.h"

namespace {

constexpr uint32_t kInvalidHandle = 0xFFFFFFFF;

// The .bik handles open right now. Normally one; a few slots in case the game
// ever preloads the next video before closing the current one.
std::mutex g_mutex;
std::array<uint32_t, 8> g_handles{};
std::atomic<int> g_open{0};  // lets CloseHandle skip the lock for every other file

bool IsBink(uint8_t* base, uint32_t name_addr) {
  if (!name_addr) return false;
  const char* name = reinterpret_cast<const char*>(GuestPtr(base, name_addr));
  const size_t length = strnlen(name, 512);
  if (length < 4) return false;
  std::string_view ext(name + length - 4, 4);
  return std::equal(ext.begin(), ext.end(), ".bik", [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == b;
  });
}

}  // namespace

// CreateFileA lies in the D3D range the render trace build wraps itself.
#if !defined(TB2_RENDER_TRACE)
extern "C" REX_FUNC(__imp__sub_823A65C8);
extern "C" REX_FUNC(sub_823A65C8) {
  const bool bink = IsBink(base, ctx.r3.u32);
  __imp__sub_823A65C8(ctx, base);
  if (!bink || ctx.r3.u32 == kInvalidHandle) return;
  const uint32_t handle = ctx.r3.u32;
  {
    std::lock_guard lock(g_mutex);
    auto slot = std::find(g_handles.begin(), g_handles.end(), 0u);
    if (slot == g_handles.end()) return;  // never seen; the video just isn't forced
    *slot = handle;
    g_open.fetch_add(1);
    tb2::SetVideoPlaying(true);  // under the lock: see the delayed end below
  }
}
#endif

extern "C" REX_FUNC(__imp__sub_823A63B8);
extern "C" REX_FUNC(sub_823A63B8) {
  const uint32_t handle = ctx.r3.u32;
  if (g_open.load(std::memory_order_relaxed) > 0 && handle && handle != kInvalidHandle) {
    bool last = false, ours = false;
    {
      std::lock_guard lock(g_mutex);
      auto slot = std::find(g_handles.begin(), g_handles.end(), handle);
      if (slot != g_handles.end()) {
        *slot = 0;
        ours = true;
        last = g_open.fetch_sub(1) == 1;
      }
    }
    // The intro chains several videos and opens the next one right after closing
    // the last (within a millisecond): give it a moment, or a frame could be
    // presented stretched in between.
    if (ours && last) {
      std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        std::lock_guard lock(g_mutex);
        if (g_open.load() == 0) tb2::SetVideoPlaying(false);
      }).detach();
    }
  }
  [[clang::musttail]] return __imp__sub_823A63B8(ctx, base);
}
