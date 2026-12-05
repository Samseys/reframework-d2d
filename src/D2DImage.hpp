#pragma once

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

private:
    uint32_t m_width{};
    uint32_t m_height{};
    std::vector<uint8_t> m_pixels{}; // RGBA, until the texture is created
    ImTextureData* m_texture{};
};
