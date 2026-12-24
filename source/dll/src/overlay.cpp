#include "overlay.h"

#include "log.h"
#include "link_menu.h"

#include <d3d12.h>
#include <dxgi1_4.h>

#include <atomic>

#include "imgui.h"
#include "backends/imgui_impl_dx12.h"

namespace vrp {
namespace {

constexpr int kMaxBuffers = 8;
constexpr int kSrvSlots = 64;

SRWLOCK g_queue_lock = SRWLOCK_INIT;
struct QueueOf {
    IUnknown* swapchain;
    ID3D12CommandQueue* queue;
};
QueueOf g_queues[8]{};

std::atomic<OverlayDraw> g_draw{nullptr};

struct State {
    bool ready = false;
    bool failed = false;
    IDXGISwapChain3* swapchain = nullptr; // not owned
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    UINT buffers = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    UINT rtv_size = 0;
    ID3D12DescriptorHeap* srv_heap = nullptr;
    UINT srv_size = 0;
    bool srv_used[kSrvSlots] = {};
    ID3D12CommandAllocator* allocator[kMaxBuffers] = {};
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    UINT64 fence_value = 0;
    UINT64 buffer_fence[kMaxBuffers] = {};
    HANDLE event = nullptr;
    ULONGLONG last_ms = 0;
};
State g;

int alloc_srv() noexcept
{
    for (int i = 0; i < kSrvSlots; ++i) {
        if (!g.srv_used[i]) {
            g.srv_used[i] = true;
            return i;
        }
    }
    return -1;
}

D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu(int slot) noexcept
{
    D3D12_CPU_DESCRIPTOR_HANDLE h = g.srv_heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(slot) * g.srv_size;
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu(int slot) noexcept
{
    D3D12_GPU_DESCRIPTOR_HANDLE h = g.srv_heap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(slot) * g.srv_size;
    return h;
}

void imgui_alloc(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
{
    const int slot = alloc_srv();
    *cpu = srv_cpu(slot < 0 ? 0 : slot);
    *gpu = srv_gpu(slot < 0 ? 0 : slot);
}

void imgui_free(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE)
{
    const SIZE_T start = g.srv_heap->GetCPUDescriptorHandleForHeapStart().ptr;
    const int slot = int((cpu.ptr - start) / g.srv_size);
    if (slot >= 0 && slot < kSrvSlots)
        g.srv_used[slot] = false;
}

void wait_idle() noexcept
{
    if (!g.queue || !g.fence)
        return;
    const UINT64 value = ++g.fence_value;
    g.queue->Signal(g.fence, value);
    if (g.fence->GetCompletedValue() < value) {
        g.fence->SetEventOnCompletion(value, g.event);
        WaitForSingleObject(g.event, 2000);
    }
}

ID3D12CommandQueue* queue_of(IUnknown* swapchain) noexcept
{
    ID3D12CommandQueue* q = nullptr;
    AcquireSRWLockShared(&g_queue_lock);
    for (const auto& e : g_queues)
        if (e.swapchain == swapchain)
            q = e.queue;
    ReleaseSRWLockShared(&g_queue_lock);
    return q;
}

bool init(IDXGISwapChain* swapchain) noexcept
{
    g.failed = true; // until it worked
    if (FAILED(swapchain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&g.swapchain))))
        return false;
    g.swapchain->Release(); // keep a plain pointer: the game owns the swap chain
    g.queue = queue_of(swapchain);
    if (!g.queue) {
        log_line("overlay: the swap chain's queue is unknown");
        return false;
    }
    if (FAILED(swapchain->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&g.device)))) {
        log_line("overlay: the swap chain has no D3D12 device");
        return false;
    }
    DXGI_SWAP_CHAIN_DESC desc{};
    swapchain->GetDesc(&desc);
    g.buffers = desc.BufferCount < kMaxBuffers ? desc.BufferCount : kMaxBuffers;
    g.format = desc.BufferDesc.Format;

    D3D12_DESCRIPTOR_HEAP_DESC rtv{};
    rtv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv.NumDescriptors = kMaxBuffers;
    D3D12_DESCRIPTOR_HEAP_DESC srv{};
    srv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv.NumDescriptors = kSrvSlots;
    srv.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(g.device->CreateDescriptorHeap(&rtv, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g.rtv_heap))) ||
        FAILED(g.device->CreateDescriptorHeap(&srv, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g.srv_heap)))) {
        log_line("overlay: cannot make descriptor heaps");
        return false;
    }
    g.rtv_size = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g.srv_size = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (UINT i = 0; i < g.buffers; ++i)
        if (FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                    reinterpret_cast<void**>(&g.allocator[i])))) {
            log_line("overlay: cannot make command allocators");
            return false;
        }
    if (FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator[0], nullptr,
                                           __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&g.list))) ||
        FAILED(g.list->Close()) ||
        FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&g.fence)))) {
        log_line("overlay: cannot make the command list or fence");
        return false;
    }
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    {
        // The menu's font: Saira from the DLL's resources, sized for the screen.
        // Basic Latin and Latin-1 (á, é, ñ, ¿).
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&init), &self);
        const HRSRC found = FindResourceW(self, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(10)); // RT_RCDATA
        const HGLOBAL data = found ? LoadResource(self, found) : nullptr;
        float size = float(desc.BufferDesc.Height) / 1080.0f * 30.0f;
        size = size < 18.0f ? 18.0f : size > 64.0f ? 64.0f : size;
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false; // the DLL's resource stays
        if (!data || !io.Fonts->AddFontFromMemoryTTF(LockResource(data), int(SizeofResource(self, found)), size,
                                                     &config, io.Fonts->GetGlyphRangesDefault()))
            io.Fonts->AddFontDefault();
    }
    link_menu_style(float(desc.BufferDesc.Height) / 1080.0f);
    ImGui_ImplDX12_InitInfo info;
    info.Device = g.device;
    info.CommandQueue = g.queue;
    info.NumFramesInFlight = int(g.buffers);
    info.RTVFormat = g.format;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = g.srv_heap;
    info.SrvDescriptorAllocFn = &imgui_alloc;
    info.SrvDescriptorFreeFn = &imgui_free;
    if (!ImGui_ImplDX12_Init(&info)) {
        log_line("overlay: ImGui D3D12 init failed");
        return false;
    }
    g.ready = true;
    g.failed = false;
    log_line("overlay: ready (%u buffers, format %u)", g.buffers, static_cast<unsigned>(g.format));
    return true;
}

} // namespace

void overlay_remember_queue(IUnknown* swapchain, IUnknown* queue) noexcept
{
    if (!swapchain || !queue)
        return;
    ID3D12CommandQueue* q = nullptr;
    if (FAILED(queue->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&q))) || !q)
        return;
    q->Release(); // the game keeps it alive as long as its swap chain
    AcquireSRWLockExclusive(&g_queue_lock);
    for (auto& e : g_queues) {
        if (!e.swapchain || e.swapchain == swapchain) {
            e = {swapchain, q};
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_queue_lock);
}

void overlay_set_draw(OverlayDraw draw) noexcept
{
    g_draw = draw;
}

void overlay_present(IDXGISwapChain* swapchain) noexcept
{
    const OverlayDraw draw = g_draw.load();
    if (!draw || g.failed)
        return;
    if (!g.ready) {
        if (!init(swapchain))
            return;
    }
    if (reinterpret_cast<IUnknown*>(g.swapchain) != reinterpret_cast<IUnknown*>(swapchain)) {
        IDXGISwapChain3* other = nullptr;
        if (FAILED(swapchain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&other))))
            return;
        other->Release();
        if (other != g.swapchain)
            return; // another swap chain: the overlay stays on the game's
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    swapchain->GetDesc(&desc);
    const float width = float(desc.BufferDesc.Width), height = float(desc.BufferDesc.Height);
    if (width < 1 || height < 1)
        return;

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(width, height);
    const ULONGLONG now = GetTickCount64();
    io.DeltaTime = g.last_ms ? float(now - g.last_ms) / 1000.0f : 1.0f / 60.0f;
    if (io.DeltaTime <= 0)
        io.DeltaTime = 1.0f / 1000.0f;
    g.last_ms = now;
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    draw(width, height);
    link_menu_draw(width, height);
    ImGui::Render();
    ImDrawData* const data = ImGui::GetDrawData();
    if (!data || data->TotalVtxCount == 0)
        return; // nothing to draw: no GPU work at all

    const UINT index = g.swapchain->GetCurrentBackBufferIndex() % g.buffers;
    if (g.buffer_fence[index] && g.fence->GetCompletedValue() < g.buffer_fence[index]) {
        g.fence->SetEventOnCompletion(g.buffer_fence[index], g.event);
        WaitForSingleObject(g.event, 1000);
    }
    ID3D12Resource* back = nullptr;
    if (FAILED(swapchain->GetBuffer(index, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&back))) || !back)
        return;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.rtv_heap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += SIZE_T(index) * g.rtv_size;
    g.device->CreateRenderTargetView(back, nullptr, rtv);

    g.allocator[index]->Reset();
    g.list->Reset(g.allocator[index], nullptr);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = back;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    g.list->ResourceBarrier(1, &barrier);
    g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ID3D12DescriptorHeap* heaps[] = {g.srv_heap};
    g.list->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(data, g.list);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    g.list->ResourceBarrier(1, &barrier);
    if (FAILED(g.list->Close())) {
        static bool told = false;
        if (!told) {
            told = true;
            log_line("overlay: our command list did not close; the overlay stops");
        }
        g.failed = true;
        back->Release();
        return;
    }
    ID3D12CommandList* lists[] = {g.list};
    g.queue->ExecuteCommandLists(1, lists);
    g.buffer_fence[index] = ++g.fence_value;
    g.queue->Signal(g.fence, g.fence_value);
    back->Release(); // the swap chain keeps it
    static bool told = false;
    if (!told) {
        told = true;
        log_line("overlay: first frame drawn");
    }
}

OverlayTexture overlay_make_texture(int w, int h, const uint32_t* pixels) noexcept
{
    OverlayTexture out{};
    if (!g.ready || w <= 0 || h <= 0 || !pixels)
        return out;
    const int slot = alloc_srv();
    if (slot < 0)
        return out;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = UINT64(w);
    desc.Height = UINT(h);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    ID3D12Resource* texture = nullptr;
    if (FAILED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&texture)))) {
        g.srv_used[slot] = false;
        return out;
    }
    const UINT pitch = (UINT(w) * 4 + 255u) & ~255u;
    D3D12_HEAP_PROPERTIES up_heap{};
    up_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC up{};
    up.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    up.Width = UINT64(pitch) * UINT(h);
    up.Height = 1;
    up.DepthOrArraySize = 1;
    up.MipLevels = 1;
    up.SampleDesc.Count = 1;
    up.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* upload = nullptr;
    void* mapped = nullptr;
    if (FAILED(g.device->CreateCommittedResource(&up_heap, D3D12_HEAP_FLAG_NONE, &up, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                 nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&upload))) ||
        FAILED(upload->Map(0, nullptr, &mapped))) {
        if (upload)
            upload->Release();
        texture->Release();
        g.srv_used[slot] = false;
        return out;
    }
    for (int y = 0; y < h; ++y)
        memcpy(static_cast<uint8_t*>(mapped) + size_t(y) * pitch, pixels + size_t(y) * size_t(w), size_t(w) * 4);
    upload->Unmap(0, nullptr);

    // A one-off copy on our list, then wait (cards are made rarely).
    wait_idle();
    g.allocator[0]->Reset();
    g.list->Reset(g.allocator[0], nullptr);
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = texture;
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = upload;
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    from.PlacedFootprint.Footprint.Width = UINT(w);
    from.PlacedFootprint.Footprint.Height = UINT(h);
    from.PlacedFootprint.Footprint.Depth = 1;
    from.PlacedFootprint.Footprint.RowPitch = pitch;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = texture;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    g.list->ResourceBarrier(1, &barrier);
    const bool closed = SUCCEEDED(g.list->Close());
    if (closed) {
        ID3D12CommandList* lists[] = {g.list};
        g.queue->ExecuteCommandLists(1, lists);
        wait_idle();
    }
    upload->Release();
    if (!closed) {
        texture->Release();
        g.srv_used[slot] = false;
        return out;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    g.device->CreateShaderResourceView(texture, &view, srv_cpu(slot));
    out.id = srv_gpu(slot).ptr;
    out.slot = slot;
    out.resource = texture;
    return out;
}

void overlay_free_texture(OverlayTexture& texture) noexcept
{
    if (texture.resource) {
        wait_idle(); // rare: a new card, or a new resolution
        static_cast<ID3D12Resource*>(texture.resource)->Release();
    }
    if (texture.slot >= 0 && texture.slot < kSrvSlots)
        g.srv_used[texture.slot] = false;
    texture = {};
}

ID3D12CommandQueue* overlay_queue() noexcept
{
    return g.ready ? g.queue : nullptr;
}

} // namespace vrp
