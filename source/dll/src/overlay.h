// Draws over the game's final picture with Dear ImGui (Direct3D 12), right
// before the game presents it. Replaces ReShade's overlay for the cards, and
// later the link menu.
#pragma once
#include <cstdint>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

struct ID3D12CommandQueue;

struct IDXGISwapChain;
struct IUnknown;

namespace vrp {

// The queue a swap chain presents with (from CreateSwapChain*).
void overlay_remember_queue(IUnknown* swapchain, IUnknown* queue) noexcept;

// The queue of the game that the overlay draws with (null before the overlay is ready).
ID3D12CommandQueue* overlay_queue() noexcept;

// From Present, before the original: draws the overlay if it has something.
void overlay_present(IDXGISwapChain* swapchain) noexcept;

// A picture for the overlay (RGBA, straight alpha). id 0: failed.
struct OverlayTexture {
    uint64_t id = 0; // ImTextureID (GPU descriptor handle)
    int slot = -1;
    void* resource = nullptr;
};
OverlayTexture overlay_make_texture(int w, int h, const uint32_t* pixels) noexcept;
void overlay_free_texture(OverlayTexture& texture) noexcept; // waits for the GPU (rare)

// What the overlay draws each frame, called inside an ImGui frame.
using OverlayDraw = void (*)(float width, float height);
void overlay_set_draw(OverlayDraw draw) noexcept;

} // namespace vrp
