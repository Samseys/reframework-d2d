#include <algorithm>
#include <exception>
#include <stdexcept>

#include <d3dcompiler.h>

#include "imgui_impl_dx12.h"
#include "reframework/API.hpp"

#include "D3D12Shaders.hpp"
#include "ImGuiState.hpp"

#include "D3D12Renderer.hpp"

D3D12Renderer::D3D12Renderer(IDXGISwapChain* swapchain_, ID3D12Device* device_, ID3D12CommandQueue* cmd_queue_)
    : m_swapchain{(IDXGISwapChain3*)swapchain_}
    , m_device{device_}
    , m_cmd_queue{cmd_queue_} {

    // Create RTV descriptor heap
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc = {};
    rtv_desc.NumDescriptors = (int)RTV::COUNT;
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

        if (SUCCEEDED(m_swapchain->GetBuffer((UINT)i, IID_PPV_ARGS(&m_rts[i])))) {
            m_device->CreateRenderTargetView(m_rts[i].Get(), nullptr, get_cpu_rtv((RTV)i));
        }
    }

    m_frames_in_flight = m_cmd_contexts.size();

    // Create offscreen render target
    auto& backbuffer = get_rt(RTV::BACKBUFFER_0);
    auto backbuffer_desc = backbuffer->GetDesc();

    m_width = backbuffer_desc.Width;
    m_height = backbuffer_desc.Height;

    D3D12_RESOURCE_DESC d2d_desc{};
    d2d_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d2d_desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    d2d_desc.Width = backbuffer_desc.Width;
    d2d_desc.Height = backbuffer_desc.Height;
    d2d_desc.DepthOrArraySize = 1;
    d2d_desc.MipLevels = 1;
    d2d_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d2d_desc.SampleDesc.Count = 1;
    d2d_desc.SampleDesc.Quality = 0;
    d2d_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    D3D12_HEAP_PROPERTIES d2d_heap_props = {};
    d2d_heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
    d2d_heap_props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    d2d_heap_props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

    D3D12_CLEAR_VALUE clear_value{};
    clear_value.Format = d2d_desc.Format;

    if (FAILED(m_device->CreateCommittedResource(&d2d_heap_props, D3D12_HEAP_FLAG_NONE, &d2d_desc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &clear_value, IID_PPV_ARGS(&m_rts[(int)RTV::D2D])))) {
        throw std::runtime_error{"Failed to create D2D render target"};
    }

    m_device->CreateRenderTargetView(m_rts[(int)RTV::D2D].Get(), nullptr, get_cpu_rtv(RTV::D2D));
    m_device->CreateShaderResourceView(m_rts[(int)RTV::D2D].Get(), nullptr, get_cpu_srv(SRV::D2D));

    m_d2d = std::make_unique<D2DPainter>(m_width, m_height);

    // Create root signature.
    D3D12_DESCRIPTOR_RANGE desc_range{};
    desc_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    desc_range.NumDescriptors = 1;
    desc_range.BaseShaderRegister = 0;
    desc_range.RegisterSpace = 0;
    desc_range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER root_params[2]{};
    root_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    root_params[0].Constants.ShaderRegister = 0;
    root_params[0].Constants.RegisterSpace = 0;
    root_params[0].Constants.Num32BitValues = 16;
    root_params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    root_params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    root_params[1].DescriptorTable.NumDescriptorRanges = 1;
    root_params[1].DescriptorTable.pDescriptorRanges = &desc_range;
    root_params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler_desc{};
    sampler_desc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler_desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler_desc.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler_desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler_desc.MipLODBias = 0.0f;
    sampler_desc.MaxAnisotropy = 0;
    sampler_desc.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler_desc.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    sampler_desc.MinLOD = 0.0f;
    sampler_desc.MaxLOD = 0.0f;
    sampler_desc.ShaderRegister = 0;
    sampler_desc.RegisterSpace = 0;

    D3D12_ROOT_SIGNATURE_DESC sig_desc{};
    sig_desc.NumParameters = 2;
    sig_desc.pParameters = root_params;
    sig_desc.NumStaticSamplers = 1;
    sig_desc.pStaticSamplers = &sampler_desc;
    sig_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                     D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

    ComPtr<ID3DBlob> blob{};
    if (FAILED(D3D12SerializeRootSignature(&sig_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr))) {
        throw std::runtime_error{"Failed to serialize root signature"};
    }

    if (FAILED(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&m_root_signature)))) {
        throw std::runtime_error{"Failed to create root signature"};
    }

    // Create pipeline state object.
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc{};
    pso_desc.NodeMask = 1;
    pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso_desc.pRootSignature = m_root_signature.Get();
    pso_desc.SampleMask = UINT_MAX;
    pso_desc.NumRenderTargets = 1;
    pso_desc.RTVFormats[0] = backbuffer_desc.Format;
    pso_desc.SampleDesc.Count = 1;
    pso_desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

    ComPtr<ID3DBlob> vertshader_blob{};
    ComPtr<ID3DBlob> pixshader_blob{};

    if (FAILED(D3DCompile(
            D3D12_VERT_SHADER, strlen(D3D12_VERT_SHADER), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vertshader_blob, nullptr))) {
        throw std::runtime_error{"Failed to compile vertex shader"};
    }

    if (FAILED(D3DCompile(
            D3D12_PIX_SHADER, strlen(D3D12_PIX_SHADER), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &pixshader_blob, nullptr))) {
        throw std::runtime_error{"Failed to compile pixel shader"};
    }

    pso_desc.VS = {vertshader_blob->GetBufferPointer(), vertshader_blob->GetBufferSize()};
    pso_desc.PS = {pixshader_blob->GetBufferPointer(), pixshader_blob->GetBufferSize()};

    static D3D12_INPUT_ELEMENT_DESC input_layout[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    pso_desc.InputLayout = {input_layout, 3};

    auto& blend = pso_desc.BlendState;
    blend.AlphaToCoverageEnable = false;
    blend.IndependentBlendEnable = false;
    blend.RenderTarget[0].BlendEnable = true;
    blend.RenderTarget[0].LogicOpEnable = false;
    blend.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    blend.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    auto& raster = pso_desc.RasterizerState;
    raster.FillMode = D3D12_FILL_MODE_SOLID;
    raster.CullMode = D3D12_CULL_MODE_NONE;
    raster.FrontCounterClockwise = false;
    raster.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
    raster.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    raster.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    raster.DepthClipEnable = true;
    raster.MultisampleEnable = false;
    raster.AntialiasedLineEnable = false;
    raster.ForcedSampleCount = 0;
    raster.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

    auto& depth = pso_desc.DepthStencilState;
    depth.DepthEnable = false;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    depth.StencilEnable = false;
    depth.FrontFace.StencilFailOp = depth.FrontFace.StencilDepthFailOp = depth.FrontFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
    depth.FrontFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    depth.BackFace = depth.FrontFace;

    if (FAILED(m_device->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&m_pipeline_state)))) {
        throw std::runtime_error{"Failed to create pipeline state"};
    }

    for (auto i = 0; i < m_frames_in_flight; i++) {
        auto resources = std::make_unique<RenderResources>();
        auto& vert_buffer = resources->vert_buffer;

        D3D12_HEAP_PROPERTIES vertbuf_heap_props{};
        vertbuf_heap_props.Type = D3D12_HEAP_TYPE_UPLOAD;
        vertbuf_heap_props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        vertbuf_heap_props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

        D3D12_RESOURCE_DESC vertbuf_desc{};
        vertbuf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        vertbuf_desc.Width = sizeof(Vert) * 6;
        vertbuf_desc.Height = 1;
        vertbuf_desc.DepthOrArraySize = 1;
        vertbuf_desc.MipLevels = 1;
        vertbuf_desc.Format = DXGI_FORMAT_UNKNOWN;
        vertbuf_desc.SampleDesc.Count = 1;
        vertbuf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        vertbuf_desc.Flags = D3D12_RESOURCE_FLAG_NONE;

        if (FAILED(m_device->CreateCommittedResource(&vertbuf_heap_props, D3D12_HEAP_FLAG_NONE, &vertbuf_desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&vert_buffer)))) {
            throw std::runtime_error{"Failed to create vertex buffer"};
        }

        // Upload the verticies.
        D3D12_RANGE range{};
        Vert* verts{};

        if (FAILED(vert_buffer->Map(0, &range, (void**)&verts))) {
            throw std::runtime_error{"Failed to map vertex buffer"};
        }

        auto w = (float)m_width;
        auto h = (float)m_height;

        // First triangle (top-left of screen).
        verts[0] = {0.0f, 0.0f, 0.0f, 0.0f, 0xFFFFFFFF};
        verts[1] = {w, 0.0f, 1.0f, 0.0f, 0xFFFFFFFF};
        verts[2] = {0.0f, h, 0.0f, 1.0f, 0xFFFFFFFF};

        // Second triangle (bottom-right of screen).
        verts[3] = {w, 0.0f, 1.0f, 0.0f, 0xFFFFFFFF};
        verts[4] = {w, h, 1.0f, 1.0f, 0xFFFFFFFF};
        verts[5] = {0.0f, h, 0.0f, 1.0f, 0xFFFFFFFF};

        vert_buffer->Unmap(0, &range);
        m_render_resources.push_back(std::move(resources));
    }

    init_imgui();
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

void D3D12Renderer::init_imgui() {
    for (int i = SRV_COUNT - 1; i > (int)SRV::Overflow; i--) {
        m_free_srvs.push_back(i);
    }

    auto lock = ImGuiState::get().lock();

    ImGui_ImplDX12_InitInfo info{};
    info.Device = m_device.Get();
    info.CommandQueue = m_cmd_queue.Get();
    info.NumFramesInFlight = (int)m_frames_in_flight;
    info.RTVFormat = get_rt(RTV::D2D)->GetDesc().Format;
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

void D3D12Renderer::draw_d2d(ID3D12GraphicsCommandList* cmd_list, const std::function<void(D2DPainter&)>& draw_fn) {
    auto lock = ImGuiState::get().lock();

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

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = get_rt(RTV::D2D).Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd_list->ResourceBarrier(1, &barrier);

    // Straight alpha blended onto transparent black leaves premultiplied colors, as the composite expects.
    const float clear_color[4]{0.0f, 0.0f, 0.0f, 0.0f};
    auto rtv = get_cpu_rtv(RTV::D2D);
    cmd_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd_list->ClearRenderTargetView(rtv, clear_color, 0, nullptr);
    cmd_list->SetDescriptorHeaps(1, m_srv_heap.GetAddressOf());

    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cmd_list);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd_list->ResourceBarrier(1, &barrier);

    ImGuiState::get().free_destroyed_textures();
}

void D3D12Renderer::render(std::function<void(D2DPainter&)> draw_fn, bool update_d2d) {
    auto& cmd_context = m_cmd_contexts[m_swapchain->GetCurrentBackBufferIndex() % m_cmd_contexts.size()];
    auto& resources = m_render_resources[m_swapchain->GetCurrentBackBufferIndex() % m_render_resources.size()];
    auto& cmd_list = cmd_context->begin();
    auto& vert_buffer = resources->vert_buffer;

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

    if (update_d2d && draw_fn) {
        draw_d2d(cmd_list.Get(), draw_fn);
        m_has_drawn = true;
    }

    if (!m_has_drawn) {
        // Nothing drawn yet, not even a clear.
        cmd_context->end(m_cmd_queue.Get());
        return;
    }

    auto L = 0.0f;
    auto R = (float)m_width;
    auto T = 0.0f;
    auto B = (float)m_height;
    float mvp[4][4]{
        {2.0f / (R - L), 0.0f, 0.0f, 0.0f},
        {0.0f, 2.0f / (T - B), 0.0f, 0.0f},
        {0.0f, 0.0f, 0.5f, 0.0f},
        {(R + L) / (L - R), (T + B) / (B - T), 0.5f, 1.0f},
    };

    D3D12_VIEWPORT vp{};
    vp.Width = m_width;
    vp.Height = m_height;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    vp.TopLeftX = vp.TopLeftY = 0;
    cmd_list->RSSetViewports(1, &vp);

    D3D12_RECT sr{};
    sr.left = 0;
    sr.top = 0;
    sr.right = m_width;
    sr.bottom = m_height;
    cmd_list->RSSetScissorRects(1, &sr);

    D3D12_VERTEX_BUFFER_VIEW vbv{};
    vbv.BufferLocation = vert_buffer->GetGPUVirtualAddress();
    vbv.SizeInBytes = sizeof(Vert) * 6;
    vbv.StrideInBytes = sizeof(Vert);
    cmd_list->IASetVertexBuffers(0, 1, &vbv);
    cmd_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd_list->SetPipelineState(m_pipeline_state.Get());
    cmd_list->SetGraphicsRootSignature(m_root_signature.Get());
    cmd_list->SetGraphicsRoot32BitConstants(0, 16, mvp, 0);

    const float blend_factor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    cmd_list->OMSetBlendFactor(blend_factor);

    // Draw to the back buffer.
    auto bb_index = m_swapchain->GetCurrentBackBufferIndex();
    D3D12_RESOURCE_BARRIER barrier{};
    D3D12_CPU_DESCRIPTOR_HANDLE rts[1]{};

    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = m_rts[bb_index].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;

    cmd_list->ResourceBarrier(1, &barrier);
    rts[0] = get_cpu_rtv((RTV)bb_index);
    cmd_list->OMSetRenderTargets(1, rts, FALSE, NULL);
    cmd_list->SetDescriptorHeaps(1, m_srv_heap.GetAddressOf());

    // draw.
    cmd_list->SetGraphicsRootDescriptorTable(1, get_gpu_srv(SRV::D2D));
    cmd_list->DrawInstanced(6, 1, 0, 0);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmd_list->ResourceBarrier(1, &barrier);

    // end(...) calls Close() on the command list.
    cmd_context->end(m_cmd_queue.Get());
}