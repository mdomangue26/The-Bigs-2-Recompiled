// thebigs2 - render trace support for the game's own hooks.
//
// The render trace build (-DTB2_RENDER_TRACE=ON) wraps every function in the
// traced ranges (D3D 0x823A6400-0x823DE000, renderlib 0x82460000-0x8249B800)
// except those hooked in src/: a second definition would not link. A hook in
// those ranges starts with TB2_TRACE_HOOKED(0xADDRESS) so its calls are still
// recorded (sub_823BA340, the frame marker, depends on it). Nothing in other
// builds.
#pragma once

#if defined(TB2_RENDER_TRACE)
#include <cstdint>

#include "render_trace.h"

#define TB2_TRACE_HOOKED(address)                                            \
  do {                                                                       \
    static const uint32_t tb2_trace_index_ = TB2TraceIndex(address);         \
    if (tb2_trace_index_ != UINT32_MAX) TB2TraceHit(tb2_trace_index_, ctx.lr); \
  } while (0)
#else
#define TB2_TRACE_HOOKED(address) ((void)0)
#endif
