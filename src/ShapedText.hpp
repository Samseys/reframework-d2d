#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <dwrite_3.h>
#include <wrl.h>

// A laid-out string. Immutable, so both threads share it without locking.
struct ShapedText {
    struct Glyph {
        IDWriteFontFace* face{}; // kept alive by faces
        float em_size{};
        uint16_t index{};
        DWRITE_MEASURING_MODE measuring_mode{};
        float x{};        // the glyph's origin
        float baseline{}; // the baseline of its run
        float rise{};     // how far the glyph is raised above the baseline
    };

    float width{};
    float height{};
    std::vector<Glyph> glyphs{};
    std::vector<Microsoft::WRL::ComPtr<IDWriteFontFace>> faces{};

    static std::shared_ptr<const ShapedText> build(IDWriteTextLayout* layout);
};
