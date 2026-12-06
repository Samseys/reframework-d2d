#include <cstring>
#include <stdexcept>

#include "imgui_internal.h"

#include "ImGuiState.hpp"

#include "D2DImage.hpp"

D2DImage::D2DImage(ComPtr<IWICImagingFactory> wic, std::filesystem::path filepath) {
    ComPtr<IWICBitmapDecoder> decoder{};

    if (FAILED(wic->CreateDecoderFromFilename(filepath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))) {
        throw std::runtime_error{"Failed to create WIC decoder"};
    }

    ComPtr<IWICBitmapFrameDecode> frame{};

    if (FAILED(decoder->GetFrame(0, &frame))) {
        throw std::runtime_error{"Failed to get frame from WIC decoder"};
    }

    ComPtr<IWICFormatConverter> converter{};

    if (FAILED(wic->CreateFormatConverter(&converter))) {
        throw std::runtime_error{"Failed to create WIC format converter"};
    }

    // Straight (not premultiplied) alpha: ImGui blends with SRC_ALPHA / INV_SRC_ALPHA.
    if (FAILED(converter->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0f, WICBitmapPaletteTypeMedianCut))) {
        throw std::runtime_error{"Failed to initialize WIC format converter"};
    }

    UINT width{}, height{};

    if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0) {
        throw std::runtime_error{"Failed to get image size"};
    }

    m_width = width;
    m_height = height;
    m_pixels.resize((size_t)width * height * 4);

    if (FAILED(converter->CopyPixels(nullptr, width * 4, (UINT)m_pixels.size(), m_pixels.data()))) {
        throw std::runtime_error{"Failed to copy pixels from WIC"};
    }

    s_live_bytes += bytes();
    ++s_live_count;
}

D2DImage::~D2DImage() {
    s_live_bytes -= bytes();
    --s_live_count;

    if (m_texture != nullptr) {
        ImGuiState::get().retire_texture(m_texture);
    }
}

ImTextureRef D2DImage::texture() {
    if (m_texture == nullptr) {
        m_texture = IM_NEW(ImTextureData)();
        m_texture->Create(ImTextureFormat_RGBA32, (int)m_width, (int)m_height);
        std::memcpy(m_texture->GetPixels(), m_pixels.data(), m_pixels.size());
        m_pixels = {};
        ImGui::RegisterUserTexture(m_texture);
    }

    return m_texture->GetTexRef();
}
