#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <dwrite_3.h>
#include <wrl.h>

#include "imgui.h"

#include "ShapedText.hpp"

// Rasterizes glyphs with DirectWrite into atlas pages and draws them as textured quads.
// Render thread only, with the ImGuiState lock held.
class GlyphCache {
public:
    static GlyphCache& get();

    void draw(IDWriteFactory3* dwrite, const ShapedText& text, ImDrawList* drawlist, float x, float y, ImU32 color);

private:
    static constexpr int PAGE_SIZE = 1024;
    static constexpr int MAX_PAGES = 4; // 16 MB
    static constexpr int SUBPIXEL_STEPS = 4;

    struct Key {
        IDWriteFontFace* face{}; // includes the font's bold/oblique simulation
        float em_size{};
        uint16_t index{};
        uint8_t subpixel{};

        bool operator==(const Key&) const = default;
    };

    struct KeyHash {
        size_t operator()(const Key& k) const;
    };

    struct Glyph {
        int page{-1}; // -1: nothing to draw (a space, or too large for a page)
        int left{};   // bitmap position relative to the glyph's pixel-aligned origin
        int top{};
        int width{};
        int height{};
        ImVec2 uv0{};
        ImVec2 uv1{};
    };

    GlyphCache() = default;

    const Glyph& glyph(IDWriteFontFace* face, float em_size, uint16_t index, int subpixel, DWRITE_MEASURING_MODE measuring_mode);
    bool allocate(int w, int h, int& page, int& x, int& y);
    void add_page();
    void reuse_oldest_page();
    void start_page(int page);

    Microsoft::WRL::ComPtr<IDWriteFactory3> m_dwrite{};

    std::unordered_map<Key, Glyph, KeyHash> m_glyphs{};
    std::vector<Microsoft::WRL::ComPtr<IDWriteFontFace>> m_faces{}; // keeps the faces in the keys alive
    std::vector<ImTextureData*> m_pages{};
    std::vector<int> m_page_last_drawn{}; // ImGui frame number, per page
    int m_current_page{-1};               // the page new glyphs are packed into
    int m_shelf_x{};
    int m_shelf_y{};
    int m_shelf_height{};
};
