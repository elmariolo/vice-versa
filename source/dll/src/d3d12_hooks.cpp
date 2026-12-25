#include "d3d12_hooks.h"

#include "log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_4.h>

#include <MinHook.h>

#include "app_buttons.h"
#include "link.h"
#include "overlay.h"
#include "real_phone_control.h"
#include "game_menu.h" // the game's phone menu, for the phone link

#include <atomic>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace vrp {
namespace {

// Function table positions (checked against the Windows SDK headers).
constexpr int kDevCreateCommandAllocator = 9;
constexpr int kDevCreateCommandList = 12;
constexpr int kDevGetDescriptorHandleIncrementSize = 15;
constexpr int kDevCreateRenderTargetView = 20;
constexpr int kListOMSetRenderTargets = 46;
constexpr int kList7Barrier = 80;
constexpr int kListGetType = 8; // ID3D12CommandList::GetType
constexpr int kResGetDesc = 10;
constexpr int kSwapPresent = 8;
constexpr int kSwap1Present1 = 22;
constexpr int kFactoryCreateSwapChain = 10;
constexpr int kFactory2CreateSwapChainForHwnd = 15;

void* vfunc(void* object, int index) noexcept
{
    return (*reinterpret_cast<void***>(object))[index];
}

// GetDesc returns a struct: call it the way MSVC does (hidden result pointer),
// so this works the same whichever compiler builds the DLL.
D3D12_RESOURCE_DESC resource_desc(ID3D12Resource* resource) noexcept
{
    using Fn = D3D12_RESOURCE_DESC*(STDMETHODCALLTYPE*)(ID3D12Resource*, D3D12_RESOURCE_DESC*);
    D3D12_RESOURCE_DESC desc{};
    reinterpret_cast<Fn>(vfunc(resource, kResGetDesc))(resource, &desc);
    return desc;
}

// Size of the in-game phone's screen target.
constexpr uint32_t kPhoneWidth = 512, kPhoneHeight = 1024;

// ---------------------------------------------------------------------------
// State

SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<uint64_t, ID3D12Resource*> g_rtv;   // RTV descriptor -> resource
std::unordered_set<ID3D12Resource*> g_phone_targets;    // resources that are the phone's screen
UINT g_rtv_increment = 0u;

std::atomic<ID3D12Device*> g_device{nullptr};
std::atomic<bool> g_swapchain_seen{false};
std::atomic<uint32_t> g_frame{100u};
std::atomic<uint32_t> g_phone_frame{0u};
std::atomic<uint32_t> g_phone_binds{0u};
std::atomic<uint32_t> g_phone_barriers{0u};
std::atomic<bool> g_phone_seen{false};
ULONGLONG g_started = 0u;

// ---------------------------------------------------------------------------
// Menu capture (from the add-on's capture_and_paint): the GPU copies the
// game's phone screen into a readback buffer right after the game drew it;
// the present thread reads it 8 frames later and gives it to the link.

constexpr UINT kPitch = (kPictureW * 4 + 255) & ~255u;
constexpr int kPictures = 16;       // one copy per frame; 16 frames in flight at most
constexpr uint32_t kCaptureDelay = 8; // frames to wait before reading a copy (no fence, as the add-on)

SRWLOCK g_buffers_lock = SRWLOCK_INIT;
ID3D12Resource* g_capture[kPictures] = {};
const uint8_t* g_capture_data[kPictures] = {};
std::atomic<uint32_t> g_capture_frame[kPictures];
std::atomic<bool> g_buffers_ready{false};
std::atomic<bool> g_watch{false};    // the game's phone is on screen: copy its menu
std::atomic<uint32_t> g_captures{0u};
std::atomic<uint32_t> g_second_copies{0u}; // copies of a frame that already had one
std::atomic<DXGI_FORMAT> g_copy_format{DXGI_FORMAT_UNKNOWN};

// The real phone's pictures (from the add-on): upload buffers that the CPU
// fills from the link's shared memory, and the GPU copies onto the phone.
ID3D12Resource* g_upload[kPictures] = {};
uint8_t* g_upload_data[kPictures] = {};
std::atomic<int> g_newest{-1};       // the newest complete picture
std::atomic<uint32_t> g_made{0u};
std::atomic<uint32_t> g_painted{0u};
std::atomic<bool> g_fresh{false};    // the real phone was turned on: forget the old picture
std::atomic<bool> g_android{false};  // paint the real phone
std::atomic<HWND> g_hwnd{nullptr};   // the game's window (from its swap chain)
HANDLE g_present_event = nullptr;
SRWLOCK g_pictures_lock = SRWLOCK_INIT; // held to write into a picture

void draw_pointer(uint8_t* out, uint32_t pointer) noexcept
{
    const int cx = int(pointer & 0xfff), cy = int(pointer >> 12 & 0xfff);
    const uint32_t inner = pointer >> 30 & 1 ? 0xff008cffu : 0xffffffffu; // orange while pressed
    for (int y = (cy - 10 > 0 ? cy - 10 : 0); y <= (cy + 10 < kPictureH - 1 ? cy + 10 : kPictureH - 1); ++y)
        for (int x = (cx - 10 > 0 ? cx - 10 : 0); x <= (cx + 10 < kPictureW - 1 ? cx + 10 : kPictureW - 1); ++x) {
            const int d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            if (d <= 100)
                reinterpret_cast<uint32_t*>(out + size_t(y) * kPitch)[x] = d <= 49 ? inner : 0xff000000u;
        }
}

// Shown while no phone is linked.
bool draw_notice(uint8_t* out) noexcept
{
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), kPictureW, -kPictureH, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    HDC dc = CreateCompatibleDC(nullptr);
    uint8_t* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    HFONT font = CreateFontA(-34, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             ANTIALIASED_QUALITY, 0, "Segoe UI");
    if (pixels) {
        SelectObject(dc, bitmap);
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(230, 230, 230));
        RECT area{40, 340, kPictureW - 40, kPictureH};
        DrawTextA(dc, "No phone is linked.\n\nStart the phone link program, and look at its window.", -1,
                  &area, DT_CENTER | DT_WORDBREAK);
        GdiFlush();
        for (size_t i = 3; i < kPictureBytes; i += 4)
            pixels[i] = 255; // gray text: the color order does not matter
        for (int y = 0; y < kPictureH; ++y)
            std::memcpy(out + size_t(y) * kPitch, pixels + size_t(y) * kPictureW * 4, size_t(kPictureW) * 4);
    }
    DeleteDC(dc);
    DeleteObject(font);
    if (bitmap)
        DeleteObject(bitmap);
    return pixels != nullptr;
}

// One picture per present at most, while the real phone shows.
DWORD WINAPI make_pictures(void*)
{
    int next = 0;
    uint32_t seen = 0, drawn = 0;
    bool notice = false, linked = false;
    for (;;) {
        WaitForSingleObject(g_present_event, INFINITE);
        if (g_fresh.exchange(false)) {
            seen = 0;
            notice = false;
        }
        AcquireSRWLockExclusive(&g_pictures_lock);
        uint8_t* const to = g_upload_data[next];
        Link* const link = real_phone_link();
        bool made = false;
        if (to) {
            const bool live = link && link->live();
            if (live != linked)
                log_line("phone link pictures %s", live ? "come in" : "stopped");
            linked = live;
            if (live) {
                notice = false;
                const uint32_t pointer = g_pointer.load();
                if (pointer != drawn)
                    seen = 0; // the same picture again, with the pointer in its new place
                if (link->read(seen, to, kPitch)) {
                    if (pointer)
                        draw_pointer(to, pointer);
                    drawn = pointer;
                    made = true;
                }
            } else {
                seen = 0;
                if (!notice && draw_notice(to)) {
                    notice = true;
                    made = true;
                }
            }
        }
        ReleaseSRWLockExclusive(&g_pictures_lock);
        if (made) {
            g_made.fetch_add(1u);
            g_newest.store(next, std::memory_order_release);
            next = (next + 1) % kPictures;
        }
    }
}

void create_buffers(ID3D12Device* device) noexcept
{
    static std::atomic<bool> once{false};
    if (once.exchange(true))
        return;
    D3D12_HEAP_PROPERTIES readback{};
    readback.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = UINT64(kPitch) * kPictureH;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    int made = 0;
    AcquireSRWLockExclusive(&g_buffers_lock);
    for (int i = 0; i < kPictures; ++i) {
        const D3D12_RANGE all{0, SIZE_T(desc.Width)};
        void* mapped = nullptr;
        const HRESULT hr = device->CreateCommittedResource(
            &readback, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            __uuidof(ID3D12Resource), reinterpret_cast<void**>(&g_capture[i]));
        if (FAILED(hr) || FAILED(g_capture[i]->Map(0, &all, &mapped))) {
            log_line("menu: cannot make readback buffer %d (0x%08lX)", i,
                     static_cast<unsigned long>(hr));
            break;
        }
        g_capture_data[i] = static_cast<const uint8_t*>(mapped);
        ++made;
    }
    D3D12_HEAP_PROPERTIES upload{};
    upload.Type = D3D12_HEAP_TYPE_UPLOAD;
    int uploads = 0;
    for (int i = 0; i < kPictures; ++i) {
        const D3D12_RANGE no_read{0, 0};
        void* mapped = nullptr;
        const HRESULT hr = device->CreateCommittedResource(
            &upload, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
            __uuidof(ID3D12Resource), reinterpret_cast<void**>(&g_upload[i]));
        if (FAILED(hr) || FAILED(g_upload[i]->Map(0, &no_read, &mapped))) {
            log_line("phone: cannot make picture buffer %d (0x%08lX)", i,
                     static_cast<unsigned long>(hr));
            break;
        }
        g_upload_data[i] = static_cast<uint8_t*>(mapped);
        ++uploads;
    }
    ReleaseSRWLockExclusive(&g_buffers_lock);
    if (made == kPictures) {
        g_buffers_ready.store(true, std::memory_order_release);
        log_line("menu: %d readback buffers ready", kPictures);
    }
    if (uploads == kPictures) {
        g_present_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE thread = CreateThread(nullptr, 0, make_pictures, nullptr, 0, nullptr);
        if (thread)
            CloseHandle(thread);
        log_line("phone: %d picture buffers ready", kPictures);
    }
}

GameMenu* game_menu() noexcept
{
    return open_menu();
}

using BarrierFnFwd = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList7*, UINT32,
                                             const D3D12_BARRIER_GROUP*);

// Copies the menu the game just drew to a readback buffer. Only barriers and
// a copy, as the add-on: no pipeline or binding changes. The texture is read
// in GENERIC_READ, the layout the game moves it to (a runner closed with
// COPY_SOURCE). It ends as a render target again, as the game expects.
// Mirrors the game's own barrier: our first barrier starts where the game's
// starts (its sync, access and subresources), and our last one ends there, so
// the game's barrier still finds the texture exactly as it expects.
void capture_and_paint(ID3D12GraphicsCommandList7* list, const D3D12_TEXTURE_BARRIER& game_barrier,
                       BarrierFnFwd barrier, bool copy_menu, bool paint) noexcept
{
    ID3D12Resource* const screen = game_barrier.pResource;
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    const int slot = int(frame % kPictures);
    ID3D12Resource* const to = g_capture[slot];
    // Some screens close the target twice in a frame (a video: first the empty
    // screen, then the picture on it). Copy every time, as the add-on did: the
    // last copy of the frame, the finished screen, stays in the slot.
    if (copy_menu && !to)
        copy_menu = false;
    if (copy_menu && g_capture_frame[slot].load(std::memory_order_relaxed) == frame)
        g_second_copies.fetch_add(1u, std::memory_order_relaxed);
    const int newest = paint ? g_newest.load(std::memory_order_acquire) : -1;
    if (!copy_menu && newest < 0)
        return;
    if (g_copy_format.load() == DXGI_FORMAT_UNKNOWN) {
        const D3D12_RESOURCE_DESC d = resource_desc(screen);
        g_copy_format = d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM
                                                                  : d.Format;
        log_line("menu: first copy of the game's phone menu, format %u",
                 static_cast<unsigned>(g_copy_format.load()));
    }
    D3D12_TEXTURE_BARRIER b{};
    b.SyncBefore = game_barrier.SyncBefore;
    b.AccessBefore = game_barrier.AccessBefore;
    b.LayoutBefore = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
    b.pResource = screen;
    b.Subresources = game_barrier.Subresources;
    b.Flags = D3D12_TEXTURE_BARRIER_FLAG_NONE;
    D3D12_BARRIER_GROUP group{};
    group.Type = D3D12_BARRIER_TYPE_TEXTURE;
    group.NumBarriers = 1;
    group.pTextureBarriers = &b;
    const auto move = [&](D3D12_BARRIER_SYNC sync, D3D12_BARRIER_ACCESS access,
                          D3D12_BARRIER_LAYOUT layout) {
        b.SyncAfter = sync;
        b.AccessAfter = access;
        b.LayoutAfter = layout;
        barrier(list, 1, &group);
        b.SyncBefore = sync;
        b.AccessBefore = access;
        b.LayoutBefore = layout;
    };
    D3D12_TEXTURE_COPY_LOCATION game{};
    game.pResource = screen;
    game.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    game.SubresourceIndex = 0;
    if (copy_menu) {
    move(D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_GENERIC_READ);
    D3D12_TEXTURE_COPY_LOCATION copy{};
    copy.pResource = to;
    copy.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    copy.PlacedFootprint.Offset = 0;
    copy.PlacedFootprint.Footprint.Format = g_copy_format.load();
    copy.PlacedFootprint.Footprint.Width = kPictureW;
    copy.PlacedFootprint.Footprint.Height = kPictureH;
    copy.PlacedFootprint.Footprint.Depth = 1;
    copy.PlacedFootprint.Footprint.RowPitch = kPitch;
    list->CopyTextureRegion(&copy, 0, 0, 0, &game, nullptr);
    g_capture_frame[slot].store(frame, std::memory_order_release);
    g_captures.fetch_add(1u, std::memory_order_relaxed);
    }

    if (newest >= 0 && g_upload[newest]) {
        // The real phone's picture over it, as the add-on's paint().
        move(D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = g_upload[newest];
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        from.PlacedFootprint.Footprint.Width = kPictureW;
        from.PlacedFootprint.Footprint.Height = kPictureH;
        from.PlacedFootprint.Footprint.Depth = 1;
        from.PlacedFootprint.Footprint.RowPitch = kPitch;
        list->CopyTextureRegion(&game, 0, 0, 0, &from, nullptr);
        g_painted.fetch_add(1u, std::memory_order_relaxed);
    }

    // Back to where the game's barrier begins.
    move(game_barrier.SyncBefore, game_barrier.AccessBefore, D3D12_BARRIER_LAYOUT_RENDER_TARGET);
}

// Present thread: publishes the copy made kCaptureDelay frames ago, and the
// phone's state, for the link.
void publish_menu(uint32_t frame, bool open) noexcept
{
    GameMenu* const menu = game_menu();
    if (!menu)
        return;
    menu->visible = open ? 1u : 0u;
    menu->alive = GetTickCount64();
    if (!open || !g_buffers_ready.load(std::memory_order_acquire))
        return;
    static uint32_t last = 0u;
    const uint32_t from = frame - kCaptureDelay;
    const int slot = int(from % kPictures);
    if (from == last || g_capture_frame[slot].load(std::memory_order_acquire) != from)
        return; // that frame did not draw the phone
    AcquireSRWLockShared(&g_buffers_lock);
    const uint8_t* const data = g_capture_data[slot];
    if (data) {
        uint8_t* const out = menu->next();
        for (int y = 0; y < kPictureH; ++y)
            std::memcpy(out + size_t(y) * kPictureW * 4, data + size_t(y) * kPitch,
                        size_t(kPictureW) * 4);
        menu->publish();
        last = from;
    }
    ReleaseSRWLockShared(&g_buffers_lock);
    static bool told = false;
    if (data && !told) {
        told = true;
        log_line("menu: the game's phone menu goes to the phone link");
    }
}

// ---------------------------------------------------------------------------
// Originals

using CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
using CreateFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
using CreateRtvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*,
                                            const D3D12_RENDER_TARGET_VIEW_DESC*,
                                            D3D12_CPU_DESCRIPTOR_HANDLE);
using OMSetFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT,
                                        const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL,
                                        const D3D12_CPU_DESCRIPTOR_HANDLE*);
using BarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList7*, UINT32,
                                          const D3D12_BARRIER_GROUP*);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT,
                                              const DXGI_PRESENT_PARAMETERS*);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*,
                                                     DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainHwndFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);

CreateDeviceFn o_create_device = nullptr;
CreateFactoryFn o_create_factory = nullptr;
CreateFactoryFn o_create_factory1 = nullptr;
CreateFactory2Fn o_create_factory2 = nullptr;
CreateRtvFn o_create_rtv = nullptr;
OMSetFn o_om_set = nullptr;
BarrierFn o_barrier = nullptr;

bool hook_at(void* target, void* detour, void** original, const char* name) noexcept
{
    if (!target)
        return false;
    MH_STATUS st = MH_CreateHook(target, detour, original);
    if (st == MH_ERROR_ALREADY_CREATED)
        return true;
    if (st == MH_OK)
        st = MH_EnableHook(target);
    if (st != MH_OK) {
        log_line("render: cannot hook %s (%s)", name, MH_StatusToString(st));
        return false;
    }
    log_line("render: hooked %s", name);
    return true;
}

// ---------------------------------------------------------------------------
// Device-side detours

bool is_phone_desc(const D3D12_RESOURCE_DESC& d) noexcept
{
    const bool rgba = d.Format >= DXGI_FORMAT_R8G8B8A8_TYPELESS &&
                      d.Format <= DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.SampleDesc.Count == 1 &&
           d.DepthOrArraySize == 1 && d.MipLevels == 1 && rgba &&
           d.Width == kPhoneWidth && d.Height == kPhoneHeight;
}

void STDMETHODCALLTYPE det_create_rtv(ID3D12Device* device, ID3D12Resource* resource,
                                      const D3D12_RENDER_TARGET_VIEW_DESC* desc,
                                      D3D12_CPU_DESCRIPTOR_HANDLE handle)
{
    o_create_rtv(device, resource, desc, handle);
    if (!resource) {
        AcquireSRWLockExclusive(&g_lock);
        g_rtv.erase(handle.ptr);
        ReleaseSRWLockExclusive(&g_lock);
        return;
    }
    const D3D12_RESOURCE_DESC d = resource_desc(resource);
    const bool phone = is_phone_desc(d);
    AcquireSRWLockExclusive(&g_lock);
    g_rtv[handle.ptr] = resource;
    if (phone)
        g_phone_targets.insert(resource);
    else
        g_phone_targets.erase(resource); // a new texture where the phone's screen was
    ReleaseSRWLockExclusive(&g_lock);

    // Log every portrait target once per size and format (another runner
    // may use another size for the phone).
    if (d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Width >= 256u &&
        d.Height * 10u >= d.Width * 15u) {
        static uint64_t told[32]{};
        static int told_count = 0;
        const uint64_t key = (d.Width << 40) ^ (static_cast<uint64_t>(d.Height) << 16) ^ d.Format;
        bool seen = false;
        for (int i = 0; i < told_count; ++i)
            seen = seen || told[i] == key;
        if (!seen && told_count < 32) {
            told[told_count++] = key;
            log_line("render: portrait target %llux%u format %u, %u mips%s",
                     static_cast<unsigned long long>(d.Width), d.Height, d.Format, d.MipLevels,
                     phone ? ": the phone's screen" : "");
        }
    }
    if (phone && !g_phone_seen.exchange(true))
        log_line("render: the phone's screen target exists");
    if (phone)
        create_buffers(device);
}

bool phone_handle(D3D12_CPU_DESCRIPTOR_HANDLE h) noexcept
{
    const auto it = g_rtv.find(h.ptr);
    return it != g_rtv.end() && g_phone_targets.count(it->second) != 0u;
}

void STDMETHODCALLTYPE det_om_set(ID3D12GraphicsCommandList* list, UINT count,
                                  const D3D12_CPU_DESCRIPTOR_HANDLE* handles, BOOL single,
                                  const D3D12_CPU_DESCRIPTOR_HANDLE* depth)
{
    if (handles && count && g_phone_seen.load(std::memory_order_relaxed)) {
        bool phone = false;
        AcquireSRWLockShared(&g_lock);
        for (UINT i = 0; i < count && !phone; ++i) {
            D3D12_CPU_DESCRIPTOR_HANDLE h = single ? handles[0] : handles[i];
            if (single)
                h.ptr += static_cast<SIZE_T>(i) * g_rtv_increment;
            phone = phone_handle(h);
        }
        ReleaseSRWLockShared(&g_lock);
        if (phone) {
            g_phone_frame.store(g_frame.load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_phone_binds.fetch_add(1u, std::memory_order_relaxed);
        }
    }
    o_om_set(list, count, handles, single, depth);
}

void STDMETHODCALLTYPE det_barrier(ID3D12GraphicsCommandList7* list, UINT32 count,
                                   const D3D12_BARRIER_GROUP* groups)
{
    if (groups) {
        AcquireSRWLockShared(&g_lock);
        for (UINT32 g = 0; g < count; ++g) {
            if (groups[g].Type != D3D12_BARRIER_TYPE_TEXTURE)
                continue;
            for (UINT32 i = 0; i < groups[g].NumBarriers; ++i) {
                const D3D12_TEXTURE_BARRIER& b = groups[g].pTextureBarriers[i];
                if (b.LayoutBefore != D3D12_BARRIER_LAYOUT_RENDER_TARGET ||
                    b.LayoutAfter == D3D12_BARRIER_LAYOUT_RENDER_TARGET ||
                    b.SyncBefore == D3D12_BARRIER_SYNC_SPLIT ||
                    b.AccessBefore == D3D12_BARRIER_ACCESS_NO_ACCESS)
                    continue;
                // Its view may have been made before the hooks (a launcher that loads the DLL
                // late): then the texture's size and format say it is the phone's screen.
                if (g_phone_targets.count(b.pResource) == 0u) {
                    if (!b.pResource || !is_phone_desc(resource_desc(b.pResource)))
                        continue;
                    static std::atomic<bool> told_late{false};
                    if (!told_late.exchange(true))
                        log_line("render: the phone's screen found by its barrier (its view was made "
                                 "before the hooks)");
                    g_phone_seen.store(true, std::memory_order_relaxed);
                }
                // The game drew the phone's screen this frame: the phone is out.
                g_phone_frame.store(g_frame.load(std::memory_order_relaxed), std::memory_order_relaxed);
                g_phone_barriers.fetch_add(1u, std::memory_order_relaxed);
                static std::atomic<bool> told{false};
                if (!told.exchange(true))
                    log_line("render: first barrier after the game drew the phone's screen "
                             "(layout %d -> %d)",
                             static_cast<int>(b.LayoutBefore), static_cast<int>(b.LayoutAfter));
                // What the game does here, once per kind (to understand other screens).
                using TypeFn = D3D12_COMMAND_LIST_TYPE(STDMETHODCALLTYPE*)(void*);
                const D3D12_COMMAND_LIST_TYPE type =
                    reinterpret_cast<TypeFn>(vfunc(list, kListGetType))(list);
                {
                    static uint64_t kinds[32]{};
                    static std::atomic<int> kind_count{0};
                    const uint64_t key = (uint64_t(type) << 56) ^ (uint64_t(b.SyncBefore) << 32) ^
                                         (uint64_t(b.AccessBefore) << 8) ^ uint64_t(b.LayoutAfter) ^
                                         (uint64_t(b.Subresources.IndexOrFirstMipLevel) << 20);
                    bool seen = false;
                    const int n = kind_count.load();
                    for (int k = 0; k < n; ++k)
                        seen = seen || kinds[k] == key;
                    if (!seen && n < 32) {
                        kinds[n] = key;
                        kind_count = n + 1;
                        log_line("render: phone screen barrier: list type %d, sync 0x%X, access "
                                 "0x%X, layout %d -> %d, subresource 0x%X, flags 0x%X",
                                 static_cast<int>(type), static_cast<unsigned>(b.SyncBefore),
                                 static_cast<unsigned>(b.AccessBefore),
                                 static_cast<int>(b.LayoutBefore), static_cast<int>(b.LayoutAfter),
                                 b.Subresources.IndexOrFirstMipLevel,
                                 static_cast<unsigned>(b.Flags));
                    }
                }
                // The game can free the phone's screen and make another texture at the same
                // address (it closes the phone, it opens the camera): a copy of 512x1024 from
                // it would be an invalid command, and the game's command list would fail.
                // So the texture is checked again before every copy.
                const bool still_phone = is_phone_desc(resource_desc(b.pResource));
                if (!still_phone) {
                    static std::atomic<uint32_t> told_other{0u};
                    if (told_other.fetch_add(1u) < 5u) {
                        const D3D12_RESOURCE_DESC d = resource_desc(b.pResource);
                        log_line("render: the phone's screen address now holds another texture (%llux%u format %u): "
                                 "not copied",
                                 static_cast<unsigned long long>(d.Width), d.Height, static_cast<unsigned>(d.Format));
                    }
                }
                if (still_phone && type == D3D12_COMMAND_LIST_TYPE_DIRECT && g_watch.load(std::memory_order_relaxed) &&
                    g_buffers_ready.load(std::memory_order_acquire))
                    capture_and_paint(list, b, o_barrier, true,
                                      g_android.load(std::memory_order_relaxed));
            }
        }
        ReleaseSRWLockShared(&g_lock);
    }
    o_barrier(list, count, groups);
}

// Gets the command list functions from a throwaway list of the game's device.
void hook_device(ID3D12Device* device) noexcept
{
    ID3D12Device* expected = nullptr;
    if (!g_device.compare_exchange_strong(expected, device))
        return; // the first device only
    log_line("render: the game's D3D12 device is 0x%p", static_cast<void*>(device));
    using IncFn = UINT(STDMETHODCALLTYPE*)(ID3D12Device*, D3D12_DESCRIPTOR_HEAP_TYPE);
    g_rtv_increment = reinterpret_cast<IncFn>(vfunc(device, kDevGetDescriptorHandleIncrementSize))(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    hook_at(vfunc(device, kDevCreateRenderTargetView), reinterpret_cast<void*>(&det_create_rtv),
            reinterpret_cast<void**>(&o_create_rtv), "CreateRenderTargetView");

    using AllocFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, D3D12_COMMAND_LIST_TYPE, REFIID,
                                                void**);
    using ListFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, D3D12_COMMAND_LIST_TYPE,
                                               ID3D12CommandAllocator*, ID3D12PipelineState*,
                                               REFIID, void**);
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    HRESULT hr = reinterpret_cast<AllocFn>(vfunc(device, kDevCreateCommandAllocator))(
        device, D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
        reinterpret_cast<void**>(&allocator));
    if (SUCCEEDED(hr))
        hr = reinterpret_cast<ListFn>(vfunc(device, kDevCreateCommandList))(
            device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
            __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list));
    if (FAILED(hr) || !list) {
        log_line("render: cannot make a command list to find its functions (0x%08lX)",
                 static_cast<unsigned long>(hr));
    } else {
        hook_at(vfunc(list, kListOMSetRenderTargets), reinterpret_cast<void*>(&det_om_set),
                reinterpret_cast<void**>(&o_om_set), "OMSetRenderTargets");
        ID3D12GraphicsCommandList7* list7 = nullptr;
        if (SUCCEEDED(list->QueryInterface(__uuidof(ID3D12GraphicsCommandList7),
                                           reinterpret_cast<void**>(&list7))) &&
            list7) {
            hook_at(vfunc(list7, kList7Barrier), reinterpret_cast<void*>(&det_barrier),
                    reinterpret_cast<void**>(&o_barrier), "Barrier (enhanced barriers)");
            list7->Release();
        } else {
            log_line("render: the runtime has no ID3D12GraphicsCommandList7 (no enhanced barriers)");
        }
        list->Close();
        list->Release();
    }
    if (allocator)
        allocator->Release();
}

// The launcher may make its device before the DLL is loaded, or in a way that does not go
// through D3D12CreateDevice: the swap chain's queue then gives it.
void hook_device_from_queue(IUnknown* object) noexcept
{
    if (!object || g_device.load())
        return;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(object->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) ||
        !queue)
        return;
    ID3D12Device* device = nullptr;
    if (SUCCEEDED(queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&device))) &&
        device) {
        log_line("render: the device comes from the swap chain's queue (it was not made through "
                 "D3D12CreateDevice after the DLL loaded)");
        hook_device(device);
        device->Release();
    }
    queue->Release();
}

HRESULT WINAPI det_create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid,
                                 void** out)
{
    const HRESULT hr = o_create_device(adapter, level, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        ID3D12Device* device = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(
                __uuidof(ID3D12Device), reinterpret_cast<void**>(&device))) &&
            device) {
            hook_device(device);
            device->Release();
        }
    }
    return hr;
}

// ---------------------------------------------------------------------------
// Swap chain

void on_present() noexcept
{
    const uint32_t frame = g_frame.fetch_add(1u, std::memory_order_relaxed) + 1u;
    static bool open = false;
    const bool now_open = frame - g_phone_frame.load(std::memory_order_relaxed) < 30u;
    if (now_open != open) {
        open = now_open;
        log_line("render: frame %u: the phone's screen %s", frame, open ? "starts" : "stops");
    }
    g_watch.store(open, std::memory_order_relaxed);
    const PhoneFrame phone = real_phone_frame(frame, open, g_hwnd.load(), game_menu());
    if (phone.fresh) {
        g_newest = -1;
        g_fresh = true;
    }
    g_android.store(phone.android, std::memory_order_relaxed);
    publish_menu(frame, open);
    // Pictures are made only while somebody can see them.
    if (phone.android && g_present_event)
        SetEvent(g_present_event);
    static ULONGLONG report = 0u;
    const ULONGLONG t = GetTickCount64();
    if (open && t >= report) {
        report = t + 10000u;
        log_line("render: phone screen binds %u, barriers %u, menu copies %u (%u second in a frame), "
                 "real phone pictures %u painted %u (last 10 s)",
                 g_phone_binds.exchange(0u), g_phone_barriers.exchange(0u), g_captures.exchange(0u),
                 g_second_copies.exchange(0u),
                 g_made.exchange(0u), g_painted.exchange(0u));
    }
}

// Each function that is hooked gets its own detour and its own original: a
// runner can have more than one DXGI implementation (two factories with
// different CreateSwapChain functions were seen), and calling another
// implementation's original would break the game.
constexpr int kSlots = 4;

void hook_swapchain(IUnknown* object) noexcept;

template <int N>
struct PresentSlot {
    static inline PresentFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE detour(IDXGISwapChain* swapchain, UINT interval, UINT flags)
    {
        static bool told = false;
        if (!told) {
            told = true;
            log_line("render: Present %d works", N);
        }
        if (!(flags & DXGI_PRESENT_TEST)) {
            on_present();
            overlay_present(swapchain);
        }
        return original(swapchain, interval, flags);
    }
};

template <int N>
struct Present1Slot {
    static inline Present1Fn original = nullptr;
    static HRESULT STDMETHODCALLTYPE detour(IDXGISwapChain1* swapchain, UINT interval, UINT flags,
                                            const DXGI_PRESENT_PARAMETERS* params)
    {
        static bool told = false;
        if (!told) {
            told = true;
            log_line("render: Present1 %d works", N);
        }
        if (!(flags & DXGI_PRESENT_TEST)) {
            on_present();
            overlay_present(swapchain);
        }
        return original(swapchain, interval, flags, params);
    }
};

template <int N>
struct CreateSwapChainSlot {
    static inline CreateSwapChainFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE detour(IDXGIFactory* factory, IUnknown* device,
                                            DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out)
    {
        log_line("render: CreateSwapChain %d called", N);
        hook_device_from_queue(device);
        if (desc && desc->OutputWindow)
            g_hwnd = desc->OutputWindow;
        const HRESULT hr = original(factory, device, desc, out);
        log_line("render: CreateSwapChain %d returned 0x%08lX", N, static_cast<unsigned long>(hr));
        if (SUCCEEDED(hr) && out) {
            overlay_remember_queue(*out, device); // for D3D12 the "device" is the queue
            hook_swapchain(*out);
        }
        return hr;
    }
};

template <int N>
struct CreateSwapChainHwndSlot {
    static inline CreateSwapChainHwndFn original = nullptr;
    static HRESULT STDMETHODCALLTYPE detour(IDXGIFactory2* factory, IUnknown* device, HWND window,
                                            const DXGI_SWAP_CHAIN_DESC1* desc,
                                            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* full,
                                            IDXGIOutput* output, IDXGISwapChain1** out)
    {
        log_line("render: CreateSwapChainForHwnd %d called", N);
        hook_device_from_queue(device);
        if (window)
            g_hwnd = window;
        const HRESULT hr = original(factory, device, window, desc, full, output, out);
        log_line("render: CreateSwapChainForHwnd %d returned 0x%08lX", N,
                 static_cast<unsigned long>(hr));
        if (SUCCEEDED(hr) && out) {
            overlay_remember_queue(*out, device); // for D3D12 the "device" is the queue
            hook_swapchain(*out);
        }
        return hr;
    }
};

// Hooks `target` with the first free slot of the family (or does nothing if
// one slot already has it).
template <template <int> class Slot>
bool hook_family(void* target, const char* name) noexcept
{
    static void* targets[kSlots]{};
    if (!target)
        return false;
    for (int i = 0; i < kSlots; ++i) {
        if (targets[i] == target)
            return true;
    }
    void* detours[kSlots] = {reinterpret_cast<void*>(&Slot<0>::detour),
                             reinterpret_cast<void*>(&Slot<1>::detour),
                             reinterpret_cast<void*>(&Slot<2>::detour),
                             reinterpret_cast<void*>(&Slot<3>::detour)};
    void** originals[kSlots] = {reinterpret_cast<void**>(&Slot<0>::original),
                                reinterpret_cast<void**>(&Slot<1>::original),
                                reinterpret_cast<void**>(&Slot<2>::original),
                                reinterpret_cast<void**>(&Slot<3>::original)};
    for (int i = 0; i < kSlots; ++i) {
        if (targets[i] == nullptr) {
            char label[64];
            wsprintfA(label, "%s (%d)", name, i);
            if (!hook_at(target, detours[i], originals[i], label))
                return false;
            targets[i] = target;
            return true;
        }
    }
    log_line("render: no free slot for another %s", name);
    return false;
}

void hook_swapchain(IUnknown* object) noexcept
{
    IDXGISwapChain1* swapchain = nullptr;
    if (!object || FAILED(object->QueryInterface(__uuidof(IDXGISwapChain1),
                                                 reinterpret_cast<void**>(&swapchain))) ||
        !swapchain)
        return;
    if (!g_swapchain_seen.exchange(true))
        log_line("render: the game's swap chain is 0x%p", static_cast<void*>(swapchain));
    hook_family<PresentSlot>(vfunc(swapchain, kSwapPresent), "Present");
    hook_family<Present1Slot>(vfunc(swapchain, kSwap1Present1), "Present1");
    swapchain->Release();
}

void hook_factory(void* object) noexcept
{
    if (!object)
        return;
    IUnknown* unknown = static_cast<IUnknown*>(object);
    IDXGIFactory* factory = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(__uuidof(IDXGIFactory),
                                          reinterpret_cast<void**>(&factory))) &&
        factory) {
        hook_family<CreateSwapChainSlot>(vfunc(factory, kFactoryCreateSwapChain),
                                         "CreateSwapChain");
        factory->Release();
    }
    IDXGIFactory2* factory2 = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(__uuidof(IDXGIFactory2),
                                          reinterpret_cast<void**>(&factory2))) &&
        factory2) {
        hook_family<CreateSwapChainHwndSlot>(vfunc(factory2, kFactory2CreateSwapChainForHwnd),
                                             "CreateSwapChainForHwnd");
        factory2->Release();
    }
}

HRESULT WINAPI det_create_factory(REFIID riid, void** out)
{
    const HRESULT hr = o_create_factory(riid, out);
    if (SUCCEEDED(hr) && out)
        hook_factory(*out);
    return hr;
}

HRESULT WINAPI det_create_factory1(REFIID riid, void** out)
{
    const HRESULT hr = o_create_factory1(riid, out);
    if (SUCCEEDED(hr) && out)
        hook_factory(*out);
    return hr;
}

HRESULT WINAPI det_create_factory2(UINT flags, REFIID riid, void** out)
{
    const HRESULT hr = o_create_factory2(flags, riid, out);
    if (SUCCEEDED(hr) && out)
        hook_factory(*out);
    return hr;
}

} // namespace

bool d3d12_hooks_install() noexcept
{
    g_started = GetTickCount64();
    const MH_STATUS init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) {
        log_line("render: MinHook init failed (%s)", MH_StatusToString(init));
        return false;
    }
    HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    bool ok = true;
    if (d3d12)
        ok &= hook_at(reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice")),
                      reinterpret_cast<void*>(&det_create_device),
                      reinterpret_cast<void**>(&o_create_device), "D3D12CreateDevice");
    if (dxgi) {
        hook_at(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory")),
                reinterpret_cast<void*>(&det_create_factory),
                reinterpret_cast<void**>(&o_create_factory), "CreateDXGIFactory");
        hook_at(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")),
                reinterpret_cast<void*>(&det_create_factory1),
                reinterpret_cast<void**>(&o_create_factory1), "CreateDXGIFactory1");
        hook_at(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory2")),
                reinterpret_cast<void*>(&det_create_factory2),
                reinterpret_cast<void**>(&o_create_factory2), "CreateDXGIFactory2");
    }
    return ok;
}

HWND d3d12_game_window() noexcept
{
    return g_hwnd.load();
}

void d3d12_hooks_check() noexcept
{
    static bool told_device = false, told_swap = false;
    const ULONGLONG t = GetTickCount64();
    if (!told_device && !g_device.load() && t - g_started > 60000u) {
        told_device = true;
        log_line("render: no D3D12 device was created after the DLL loaded; the game may have "
                 "made it earlier (the launcher loads the DLL too late?)");
    }
    if (!told_swap && g_device.load() && !g_swapchain_seen.load() && t - g_started > 60000u) {
        told_swap = true;
        log_line("render: a device but no swap chain was seen yet");
    }
}

RenderStatus d3d12_status() noexcept
{
    RenderStatus s{};
    s.device_seen = g_device.load() != nullptr;
    s.swapchain_seen = g_swapchain_seen.load();
    s.phone_target_seen = g_phone_seen.load();
    s.frame = g_frame.load();
    s.phone_visible = s.frame - g_phone_frame.load() < 30u;
    return s;
}

} // namespace vrp
