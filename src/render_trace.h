// thebigs2 - render call tracing (build with -DTB2_RENDER_TRACE=ON).
//
// Every recompiled function in the traced ranges (the XDK D3D library and
// the engine's renderlib) is wrapped by generated code that calls
// TB2TraceHit. Press F8 (or `kill -USR2 <pid>` on Linux) to record the next
// frame(s): call counts, callers and the exact call sequence, written to
// <user data>/traces/.
#pragma once

#include <cstdint>
#include <filesystem>

struct TB2TraceEntry {
  uint32_t address;
  uint32_t range;
};

extern const uint32_t tb2_trace_count;
extern const TB2TraceEntry tb2_trace_entries[];
extern const char* const tb2_trace_range_names[];

void TB2TraceHit(uint32_t index, uint64_t lr);

// Sets where traces are written and installs SIGUSR2 (Linux).
void TB2TraceInit(const std::filesystem::path& out_dir);

// Records the next frame(s): tb2.bind_render_trace (F8), handled in main.cpp.
void TB2TraceArm();

// The table index of a traced function, UINT32_MAX if it isn't one. For hooks
// in the traced ranges, which the generator doesn't wrap (see trace_hook.h).
uint32_t TB2TraceIndex(uint32_t address);
