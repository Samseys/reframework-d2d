#include <algorithm>
#include <cmath>
#include <functional>

#include "imgui_internal.h"

#include "ImGuiState.hpp"

#include "GlyphCache.hpp"

using Microsoft::WRL::ComPtr;

size_t GlyphCache::KeyHash::operator()(const Key& k) const {
    auto h = std::hash<const void*>{}(k.face);
    h = h * 31 + std::hash<float>{}(k.em_size);
    h = h * 31 + k.index;
    h = h * 31 + k.subpixel;
    return h;
}

GlyphCache& GlyphCache::get() {
    static GlyphCache cache{};
    return cache;
}

void GlyphCache::draw(IDWriteFactory3* dwrite, const ShapedText& text, ImDrawList* drawlist, float x, float y, ImU32 color) {
    m_dwrite = dwrite;

    for (const auto& sg : text.glyphs) {
        const float origin_x = x + sg.x;
        const float origin_y = std::round(y + sg.baseline) - sg.rise;

        const float pixel_x = std::floor(origin_x);
        const int subpixel = std::clamp((int)((origin_x - pixel_x) * SUBPIXEL_STEPS), 0, SUBPIXEL_STEPS - 1);

        const auto& g = glyph(sg.face, sg.em_size, sg.index, subpixel, sg.measuring_mode);
        if (g.page < 0) {
            continue;
        }

        const ImVec2 p0{pixel_x + g.left, std::round(origin_y) + g.top};
        const ImVec2 p1{p0.x + g.width, p0.y + g.height};
        drawlist->AddImage(m_pages[g.page]->GetTexRef(), p0, p1, g.uv0, g.uv1, color);
        m_page_last_drawn[g.page] = ImGui::GetFrameCount();
    }
}

const GlyphCache::Glyph& GlyphCache::glyph(
    IDWriteFontFace* face, float em_size, uint16_t index, int subpixel, DWRITE_MEASURING_MODE measuring_mode) {
    const Key key{face, em_size, index, (uint8_t)subpixel};
    if (auto it = m_glyphs.find(key); it != m_glyphs.end()) {
        return it->second;
    }

    Glyph g{};

    // Render the glyph alone, with its origin at the sub-pixel position inside pixel (0, 0).
    FLOAT advance = 0.0f;
    DWRITE_GLYPH_OFFSET offset{};
    DWRITE_GLYPH_RUN single{};
    single.fontFace = face;
    single.fontEmSize = em_size;
    single.glyphCount = 1;
    single.glyphIndices = &index;
    single.glyphAdvances = &advance;
    single.glyphOffsets = &offset;

    // Direct2D's mode for this size, but always one that gives a grayscale bitmap.
    DWRITE_RENDERING_MODE1 mode = DWRITE_RENDERING_MODE1_NATURAL_SYMMETRIC;
    DWRITE_GRID_FIT_MODE grid_fit = DWRITE_GRID_FIT_MODE_DEFAULT;
    ComPtr<IDWriteFontFace3> face3{};
    if (SUCCEEDED(face->QueryInterface(IID_PPV_ARGS(&face3)))) {
        face3->GetRecommendedRenderingMode(em_size, 96.0f, 96.0f, nullptr, FALSE, DWRITE_OUTLINE_THRESHOLD_ANTIALIASED, measuring_mode,
            nullptr, &mode, &grid_fit);
    }
    if (mode == DWRITE_RENDERING_MODE1_DEFAULT || mode == DWRITE_RENDERING_MODE1_OUTLINE || mode == DWRITE_RENDERING_MODE1_ALIASED) {
        mode = DWRITE_RENDERING_MODE1_NATURAL_SYMMETRIC;
    }
    ComPtr<IDWriteGlyphRunAnalysis> analysis{};
    RECT bounds{};
    if (SUCCEEDED(m_dwrite->CreateGlyphRunAnalysis(&single, nullptr, mode, measuring_mode, grid_fit, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
            (float)subpixel / SUBPIXEL_STEPS, 0.0f, &analysis)) &&
        SUCCEEDED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &bounds))) {
        const int w = bounds.right - bounds.left;
        const int h = bounds.bottom - bounds.top;
        std::vector<unsigned char> alpha((size_t)std::max(w, 0) * std::max(h, 0));
        int page{}, x{}, y{};

        if (w > 0 && h > 0 &&
            SUCCEEDED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &bounds, alpha.data(), (UINT32)alpha.size())) &&
            allocate(w, h, page, x, y)) {
            auto tex = m_pages[page];
            for (int row = 0; row < h; row++) {
                auto dst = (unsigned char*)tex->GetPixelsAt(x, y + row);
                for (int col = 0; col < w; col++) {
                    dst[col * 4 + 0] = 255;
                    dst[col * 4 + 1] = 255;
                    dst[col * 4 + 2] = 255;
                    dst[col * 4 + 3] = alpha[(size_t)row * w + col];
                }
            }
            ImTextureDataQueueUpload(tex, x, y, w, h);

            g.page = page;
            g.left = bounds.left;
            g.top = bounds.top;
            g.width = w;
            g.height = h;
            g.uv0 = {(float)x / PAGE_SIZE, (float)y / PAGE_SIZE};
            g.uv1 = {(float)(x + w) / PAGE_SIZE, (float)(y + h) / PAGE_SIZE};
        }
    }

    // After allocate(), which may release unused faces.
    if (std::none_of(m_faces.begin(), m_faces.end(), [face](const auto& f) { return f.Get() == face; })) {
        m_faces.emplace_back(face);
    }
    return m_glyphs.emplace(key, g).first->second;
}

// Shelf packing with a 1 px gap. When all pages are full, the least recently drawn one is reused.
bool GlyphCache::allocate(int w, int h, int& page, int& x, int& y) {
    if (w + 1 > PAGE_SIZE || h + 1 > PAGE_SIZE) {
        return false;
    }

    if (m_pages.empty()) {
        add_page();
    }
    if (m_shelf_x + w + 1 > PAGE_SIZE) {
        m_shelf_x = 0;
        m_shelf_y += m_shelf_height + 1;
        m_shelf_height = 0;
    }
    if (m_shelf_y + h + 1 > PAGE_SIZE) {
        if ((int)m_pages.size() < MAX_PAGES) {
            add_page();
        } else {
            reuse_oldest_page();
        }
    }

    page = m_current_page;
    x = m_shelf_x + 1;
    y = m_shelf_y + 1;
    m_shelf_x += w + 1;
    m_shelf_height = std::max(m_shelf_height, h);
    return true;
}

void GlyphCache::add_page() {
    m_pages.push_back(nullptr);
    m_page_last_drawn.push_back(0);
    start_page((int)m_pages.size() - 1);
}

void GlyphCache::reuse_oldest_page() {
    const auto oldest = (int)(std::min_element(m_page_last_drawn.begin(), m_page_last_drawn.end()) - m_page_last_drawn.begin());

    // Glyphs with no bitmap (page -1) go too, or they'd pile up with every new font and size.
    std::erase_if(m_glyphs, [oldest](const auto& entry) { return entry.second.page == oldest || entry.second.page < 0; });
    std::erase_if(m_faces, [this](const auto& face) {
        return std::none_of(m_glyphs.begin(), m_glyphs.end(), [&face](const auto& entry) { return entry.first.face == face.Get(); });
    });

    // Submitted frames keep the old glyphs, but ones drawn earlier this frame wouldn't: give it a new texture.
    if (m_page_last_drawn[oldest] == ImGui::GetFrameCount()) {
        ImGuiState::get().retire_texture(m_pages[oldest]);
        m_pages[oldest] = nullptr;
    }

    start_page(oldest);
}

// No clear needed: glyphs overwrite their rect and the gaps are never sampled.
void GlyphCache::start_page(int page) {
    if (m_pages[page] == nullptr) {
        auto tex = IM_NEW(ImTextureData)();
        tex->Create(ImTextureFormat_RGBA32, PAGE_SIZE, PAGE_SIZE);
        ImGui::RegisterUserTexture(tex);
        m_pages[page] = tex;
    }
    m_page_last_drawn[page] = ImGui::GetFrameCount();

    m_current_page = page;
    m_shelf_x = 0;
    m_shelf_y = 0;
    m_shelf_height = 0;
}
