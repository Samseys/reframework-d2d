#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <vector>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl.h>

#include "D3D12CommandContext.hpp"

#include "D2DPainter.hpp"

// Draws d2d commands with ImGui into an offscreen texture and blends it over the back buffer.
class D3D12Renderer {
public:
    enum class RTV : int {
        // One per swapchain buffer, as many as DXGI allows: frame generation can use more than the usual 2 or 3.
        BACKBUFFER_0,
        D2D = DXGI_MAX_SWAP_CHAIN_BUFFERS,
        COUNT,
    };

    // SRV 0 is the offscreen texture, ImGui allocates the rest. Overflow is shared once they run out.
    static constexpr int SRV_COUNT = 4096;
    enum class SRV : int { D2D, Overflow };

    D3D12Renderer(IDXGISwapChain* swapchain_, ID3D12Device* device_, ID3D12CommandQueue* cmd_queue_);
    virtual ~D3D12Renderer();

    void render(std::function<void(D2DPainter&)> draw_fn, bool update_d2d);

    auto& get_d2d() { return m_d2d; }

private:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    struct Vert {
        float x, y;
        float u, v;
        unsigned int color;
    };

    ComPtr<IDXGISwapChain3> m_swapchain{};
    ComPtr<ID3D12Device> m_device{};
    ComPtr<ID3D12CommandQueue> m_cmd_queue{};

    ComPtr<ID3D12DescriptorHeap> m_rtv_heap{};
    ComPtr<ID3D12DescriptorHeap> m_srv_heap{};
    ComPtr<ID3D12Resource> m_rts[(int)RTV::COUNT]{};

    ComPtr<ID3D12RootSignature> m_root_signature{};
    ComPtr<ID3D12PipelineState> m_pipeline_state{};

    struct RenderResources {
        ComPtr<ID3D12Resource> vert_buffer{};
    };

    uint32_t m_frames_in_flight{1};
    std::vector<std::unique_ptr<D3D12CommandContext>> m_cmd_contexts{};
    std::vector<std::unique_ptr<RenderResources>> m_render_resources{};

    int m_width{};
    int m_height{};

    std::unique_ptr<D2DPainter> m_d2d{};

    bool m_imgui_initialized{};
    bool m_has_drawn{};
    std::vector<int> m_free_srvs{};
    std::chrono::steady_clock::time_point m_last_imgui_frame{std::chrono::steady_clock::now()};

    void init_imgui();
    void draw_d2d(ID3D12GraphicsCommandList* cmd_list, const std::function<void(D2DPainter&)>& draw_fn);

    auto& get_rt(RTV rtv) { return m_rts[(int)rtv]; }

    D3D12_CPU_DESCRIPTOR_HANDLE get_cpu_rtv(RTV rtv) {
        return {m_rtv_heap->GetCPUDescriptorHandleForHeapStart().ptr +
                (int)rtv * m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV)};
    }

    D3D12_CPU_DESCRIPTOR_HANDLE get_cpu_srv(int index) {
        return {m_srv_heap->GetCPUDescriptorHandleForHeapStart().ptr +
                index * m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)};
    }

    D3D12_GPU_DESCRIPTOR_HANDLE get_gpu_srv(int index) {
        return {m_srv_heap->GetGPUDescriptorHandleForHeapStart().ptr +
                index * m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)};
    }

    D3D12_CPU_DESCRIPTOR_HANDLE get_cpu_srv(SRV srv) { return get_cpu_srv((int)srv); }
    D3D12_GPU_DESCRIPTOR_HANDLE get_gpu_srv(SRV srv) { return get_gpu_srv((int)srv); }
};
