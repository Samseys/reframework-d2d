#pragma once

#include <mutex>
#include <vector>

#include "imgui.h"

// The plugin's private ImGui context. It outlives the renderer, so images and glyphs survive a device reset.
// Only the render thread takes lock(); the game thread retires textures through a queue instead.
class ImGuiState {
public:
    class Lock {
    public:
        explicit Lock(ImGuiState& state);

    private:
        std::unique_lock<std::mutex> m_lock;
    };

    static ImGuiState& get();

    Lock lock() { return Lock{*this}; }

    // Destroyed once frames in flight are done. Any thread, without lock().
    void retire_texture(ImTextureData* tex);

    // Call with lock() held.
    void free_destroyed_textures();

private:
    ImGuiState();

    std::mutex m_mutex{};
    ImGuiContext* m_context{};

    std::mutex m_retire_mutex{};
    std::vector<ImTextureData*> m_to_retire{};
    std::vector<ImTextureData*> m_retired{};
};
