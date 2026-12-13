#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesUiFfi.h — Tools3000_NotesUi.dll C ABI 函数指针表（延迟 LoadLibraryW 绑定）
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_NOTESUIFFI_H
#define TOOLS3000_UI_NOTESUIFFI_H

#include <windows.h>
#include <cstdint>

namespace tools3000::ui {

using T3kNotesActionCallback = void (*)(void* userData, const char* actionJsonUtf8);

struct NotesUiDllApi {
    using InitFn = int32_t (*)(const char*, T3kNotesActionCallback, void*);
    using VoidFn = void (*)();
    using ApplyStateFn = int32_t (*)(const char*);
    using TogglePanelFn = int32_t (*)();
    using SetVisibleFn = void (*)(int32_t);
    using IsVisibleFn = int32_t (*)();

    HMODULE module = nullptr;
    InitFn init = nullptr;
    VoidFn shutdown = nullptr;
    ApplyStateFn applyState = nullptr;
    TogglePanelFn togglePanel = nullptr;
    SetVisibleFn setPanelVisible = nullptr;
    IsVisibleFn isPanelVisible = nullptr;

    bool isLoaded() const noexcept {
        return module != nullptr && init != nullptr && shutdown != nullptr &&
               applyState != nullptr && togglePanel != nullptr && setPanelVisible != nullptr &&
               isPanelVisible != nullptr;
    }

    bool load(const wchar_t* dllPath) noexcept {
        if (isLoaded()) return true;
        HMODULE handle = LoadLibraryW(dllPath);
        if (!handle) return false;
        auto resolve = [handle](const char* name) noexcept -> FARPROC {
            return GetProcAddress(handle, name);
        };
        init = reinterpret_cast<InitFn>(resolve("t3k_notes_ui_init"));
        shutdown = reinterpret_cast<VoidFn>(resolve("t3k_notes_ui_shutdown"));
        applyState = reinterpret_cast<ApplyStateFn>(resolve("t3k_notes_ui_apply_state"));
        togglePanel = reinterpret_cast<TogglePanelFn>(resolve("t3k_notes_ui_toggle_panel"));
        setPanelVisible =
            reinterpret_cast<SetVisibleFn>(resolve("t3k_notes_ui_set_panel_visible"));
        isPanelVisible = reinterpret_cast<IsVisibleFn>(resolve("t3k_notes_ui_is_panel_visible"));

        if (!init || !shutdown || !applyState || !togglePanel || !setPanelVisible ||
            !isPanelVisible) {
            FreeLibrary(handle);
            *this = NotesUiDllApi{};
            return false;
        }
        module = handle;
        return true;
    }

    void unload() noexcept {
        if (module) {
            if (shutdown) shutdown();
            FreeLibrary(module);
        }
        *this = NotesUiDllApi{};
    }
};

}  // namespace tools3000::ui

#endif  // TOOLS3000_UI_NOTESUIFFI_H
