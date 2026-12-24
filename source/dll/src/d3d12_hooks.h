// Direct3D 12 hooks that replace what the ReShade add-on got from ReShade:
// the device, the command list calls the phone's screen goes through, and
// the swap chain's Present.
#pragma once
#include <windows.h>
#include <cstdint>

namespace vrp {

// Call as early as possible (before the game creates its device).
bool d3d12_hooks_install() noexcept;

// Called by the worker thread now and then: logs if no device was seen.
void d3d12_hooks_check() noexcept;

// The game's window, from its swap chain (null before it exists).
HWND d3d12_game_window() noexcept;

struct RenderStatus {
    bool device_seen;
    bool swapchain_seen;
    bool phone_target_seen;
    bool phone_visible;   // the phone's screen was drawn in the last 30 frames
    uint32_t frame;
};
RenderStatus d3d12_status() noexcept;

} // namespace vrp
