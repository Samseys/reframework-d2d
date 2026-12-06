#include <algorithm>
#include <exception>
#include <stdexcept>

#include "imgui_impl_dx12.h"
#include "reframework/API.hpp"

#include "ImGuiState.hpp"

#include "D3D12Renderer.hpp"

D3D12Renderer::D3D12Renderer(IDXGISwapChain* swapchain_, ID3D12Device* device_, ID3D12CommandQueue* cmd_queue_)
    : m_swapchain{(IDXGISwapChain3*)swapchain_}
    , m_device{device_}
    , m_cmd_queue{cmd_queue_} {

    // Create RTV descriptor heap
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc = {};
    rtv_desc.NumDescriptors = DXGI_MAX_SWAP_CHAIN_BUFFERS;
    rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

    if (FAILED(m_device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&m_rtv_heap)))) {
        throw std::runtime_error{"Failed to create RTV descriptor heap"};
    }

    // Create SRV descriptor heap
    D3D12_DESCRIPTOR_HEAP_DESC srv_desc = {};
    srv_desc.NumDescriptors = SRV_COUNT;
    srv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    if (FAILED(m_device->CreateDescriptorHeap(&srv_desc, IID_PPV_ARGS(&m_srv_heap)))) {
        throw std::runtime_error{"Failed to create SRV descriptor heap"};
    }

    // Create back buffer RTVs
    DXGI_SWAP_CHAIN_DESC swapchain_desc{};

    if (FAILED(m_swapchain->GetDesc(&swapchain_desc))) {
        throw std::runtime_error{"Failed to get swapchain description"};
    }

    if (swapchain_desc.BufferCount > DXGI_MAX_SWAP_CHAIN_BUFFERS) {
        throw std::runtime_error{"Swapchain has more buffers than DXGI allows"};
    }

    for (int i = 0; i < swapchain_desc.BufferCount; i++) {
        // Create a command context for each back buffer.
        // We create one for each because the GPU could be doing work on one while we're recording commands on another,
        // before we submit them to the command queue. If we did not do this, we would run into some race conditions.
        auto cmd_context = std::make_unique<D3D12CommandContext>(m_device.Get());

        if (cmd_context->is_setup()) {
            m_cmd_contexts.push_back(std::move(cmd_context));
        } else {
            throw std::runtime_error{"Failed to create command context"};
        }

        if (SUCCEEDED(m_swapchain->GetBuffer((UINT)i, IID_PPV_ARGS(&m_backbuffers[i])))) {
            m_device->CreateRenderTargetView(m_backbuffers[i].Get(), nullptr, get_cpu_rtv(i));
        }
    }

    m_frames_in_flight = m_cmd_contexts.size();

    auto backbuffer_desc = m_backbuffers[0]->GetDesc();

    m_width = backbuffer_desc.Width;
    m_height = backbuffer_desc.Height;

    m_d2d = std::make_unique<D2DPainter>(m_width, m_height);

    init_imgui(backbuffer_desc.Format);
}

D3D12Renderer::~D3D12Renderer() {
    // Give the command contexts priority cleanup before everything else
    // so any command lists can finish executing before destroying everything
    for (auto& cmd_context : m_cmd_contexts) {
        cmd_context->reset();
    }

    m_cmd_contexts.clear();

    if (m_imgui_initialized) {
        // Only the GPU copies of ImGui's textures go; the next renderer uploads them again.
        auto lock = ImGuiState::get().lock();
        ImGui_ImplDX12_Shutdown();
        ImGuiState::get().free_destroyed_textures();
    }
}

void D3D12Renderer::init_imgui(DXGI_FORMAT rtv_format) {
    for (int i = SRV_COUNT - 1; i > (int)SRV::Overflow; i--) {
        m_free_srvs.push_back(i);
    }

    auto lock = ImGuiState::get().lock();

    ImGui_ImplDX12_InitInfo info{};
    info.Device = m_device.Get();
    info.CommandQueue = m_cmd_queue.Get();
    info.NumFramesInFlight = (int)m_frames_in_flight;
    info.RTVFormat = rtv_format;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.UserData = this;
    info.SrvDescriptorHeap = m_srv_heap.Get();
    // Must not throw: ImGui's backend calls it.
    info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* out_cpu,
                                    D3D12_GPU_DESCRIPTOR_HANDLE* out_gpu) {
        auto self = (D3D12Renderer*)info->UserData;
        auto index = (int)SRV::Overflow;
        if (self->m_free_srvs.empty()) {
            reframework::API::get()->log_error("[reframework-d2d-imgui] Out of texture descriptors: too many images, some will draw wrong");
        } else {
            index = self->m_free_srvs.back();
            self->m_free_srvs.pop_back();
        }
        *out_cpu = self->get_cpu_srv(index);
        *out_gpu = self->get_gpu_srv(index);
    };
    info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
        auto self = (D3D12Renderer*)info->UserData;
        auto start = self->m_srv_heap->GetCPUDescriptorHandleForHeapStart().ptr;
        auto increment = self->m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto index = (int)((cpu.ptr - start) / increment);
        if (index != (int)SRV::Overflow) {
            self->m_free_srvs.push_back(index);
        }
    };

    if (!ImGui_ImplDX12_Init(&info)) {
        throw std::runtime_error{"Failed to initialize ImGui's D3D12 backend"};
    }

    // Fail here, not with an assert on the first frame. The destructor won't run, so shut down first.
    if (!ImGui_ImplDX12_CreateDeviceObjects()) {
        ImGui_ImplDX12_Shutdown();
        throw std::runtime_error{"Failed to create ImGui's D3D12 objects (shader compile?)"};
    }
    m_imgui_initialized = true;
}

void D3D12Renderer::draw_d2d(const std::function<void(D2DPainter&)>& draw_fn) {
    auto now = std::chrono::steady_clock::now();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {(float)m_width, (float)m_height};
    io.DeltaTime = std::max(std::chrono::duration<float>(now - m_last_imgui_frame).count(), 0.0001f);
    m_last_imgui_frame = now;

    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();

    m_d2d->begin(ImGui::GetBackgroundDrawList());
    try {
        draw_fn(*m_d2d);
    } catch (...) {
        // Keep ImGui's frames balanced.
        m_d2d->end();
        ImGui::EndFrame();
        throw;
    }
    m_d2d->end();

    ImGui::Render();
}

void D3D12Renderer::render(std::function<void(D2DPainter&)> draw_fn, bool update_d2d) {
    auto bb_index = m_swapchain->GetCurrentBackBufferIndex();
    auto& cmd_context = m_cmd_contexts[bb_index % m_cmd_contexts.size()];
    auto& cmd_list = cmd_context->begin();

    // If recording throws, discard the list so the next frame starts clean.
    struct AbandonOnThrow {
        D3D12CommandContext& context;
        int exceptions_before{std::uncaught_exceptions()};
        ~AbandonOnThrow() {
            if (std::uncaught_exceptions() > exceptions_before) {
                context.abandon();
            }
        }
    } abandon_on_throw{*cmd_context};

    auto lock = ImGuiState::get().lock();

    if (update_d2d && draw_fn) {
        draw_d2d(draw_fn);
        m_has_drawn = true;
    }

    // Between updates the last draw data is drawn again: it stays valid until the next ImGui frame. ImGui destroys a
    // texture only after as many unused ImGui frames as there are frames in flight, and every ImGui frame is drawn at
    // least once, so no frame still on the GPU can be using it.
    auto draw_data = ImGui::GetDrawData();
    if (!m_has_drawn || draw_data == nullptr) {
        cmd_context->end(m_cmd_queue.Get());
        return;
    }

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = m_backbuffers[bb_index].Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd_list->ResourceBarrier(1, &barrier);

    auto rtv = get_cpu_rtv(bb_index);
    cmd_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd_list->SetDescriptorHeaps(1, m_srv_heap.GetAddressOf());

    ImGui_ImplDX12_RenderDrawData(draw_data, cmd_list.Get());

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmd_list->ResourceBarrier(1, &barrier);

    ImGuiState::get().free_destroyed_textures();

    // end(...) calls Close() on the command list.
    cmd_context->end(m_cmd_queue.Get());
}
