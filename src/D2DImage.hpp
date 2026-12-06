#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <tuple>
#include <vector>

#include <wincodec.h>
#include <wrl.h>

#include "imgui.h"

class D2DImage {
public:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    D2DImage(ComPtr<IWICImagingFactory> wic, std::filesystem::path filepath);
    ~D2DImage();

    // Created on first draw, on the render thread, which owns the ImGuiState lock.
    ImTextureRef texture();

    auto size() const { return std::make_tuple(m_width, m_height); }

    // Approximate memory: the RGBA pixels in RAM (ours before the upload, ImGui's copy after) plus the GPU texture.
    int64_t bytes() const { return (int64_t)m_width * m_height * 8; }

    // Every image alive, which Lua's collector can't see. Images can die on the render thread, hence atomic.
    static inline std::atomic<int64_t> s_live_bytes{};
    static inline std::atomic<int> s_live_count{};

private:
    uint32_t m_width{};
    uint32_t m_height{};
    std::vector<uint8_t> m_pixels{}; // RGBA, until the texture is created
    ImTextureData* m_texture{};
};
