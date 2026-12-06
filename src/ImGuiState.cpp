#include "imgui_internal.h"

#include "ImGuiState.hpp"

ImGuiState::Lock::Lock(ImGuiState& state)
    : m_lock{state.m_mutex} {
    ImGui::SetCurrentContext(state.m_context);
}

ImGuiState& ImGuiState::get() {
    static ImGuiState state{};
    return state;
}

ImGuiState::ImGuiState() {
    std::scoped_lock _{m_mutex};

    auto previous = ImGui::GetCurrentContext();
    m_context = ImGui::CreateContext();
    ImGui::SetCurrentContext(m_context);

    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;

    // ImGui needs a font to start a frame; text comes from the glyph cache.
    io.Fonts->AddFontDefault();

    // Finer than the default 0.30 px, which shows corners on large circles.
    ImGui::GetStyle().CircleTessellationMaxError = 0.10f;

    ImGui::SetCurrentContext(previous);
}

void ImGuiState::retire_texture(ImTextureData* tex) {
    std::scoped_lock _{m_retire_mutex};
    m_to_retire.push_back(tex);
}

void ImGuiState::free_destroyed_textures() {
    {
        std::scoped_lock _{m_retire_mutex};
        for (auto tex : m_to_retire) {
            tex->WantDestroyNextFrame = true;
            m_retired.push_back(tex);
        }
        m_to_retire.clear();
    }

    std::erase_if(m_retired, [](ImTextureData* tex) {
        if (tex->Status != ImTextureStatus_Destroyed) {
            return false;
        }

        // Also out of the texture list the last frame built: the backend's shutdown on a device reset walks it.
        ImGui::UnregisterUserTexture(tex);
        ImGui::GetPlatformIO().Textures.find_erase(tex);
        IM_DELETE(tex);
        return true;
    });
}
