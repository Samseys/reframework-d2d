#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>

#include <dwrite.h>
#include <dwrite_3.h>
#include <wrl.h>

#include "ShapedText.hpp"

class D2DFont {
public:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    D2DFont(ComPtr<IDWriteFactory5> dwrite, const std::string& family, int size, bool bold, bool italic);
    D2DFont(ComPtr<IDWriteFactory5> dwrite, std::filesystem::path filepath, const std::string& family, int size, bool bold, bool italic);

    // Cached. Called from the game thread (measure) and the render thread (draw).
    std::shared_ptr<const ShapedText> shape(const std::string& text);
    std::tuple<float, float> measure(const std::string& text);

    // Render thread, once per update. Each font keeps the text of the current and the previous update.
    static void start_update() { s_update.fetch_add(1); }

private:
    ComPtr<IDWriteFactory5> m_dwrite{};
    ComPtr<IDWriteFontFile> m_fontFile{};
    ComPtr<IDWriteFontCollection1> m_fontCollection{};
    ComPtr<IDWriteTextFormat> m_format{};
    using ShapedCache = std::unordered_map<std::string, std::shared_ptr<const ShapedText>>;

    // A fixed-size cache misses on every string once a script draws more strings than it holds, so the cache follows
    // the updates instead: text not drawn or measured for two updates is dropped.
    static inline std::atomic<uint64_t> s_update{};

    std::mutex m_shaped_mutex{}; // guards the members below
    uint64_t m_shaped_update{};
    ShapedCache m_shaped{};
    ShapedCache m_shaped_previous{};

    // Call with m_shaped_mutex held.
    void move_to_current_update();
};