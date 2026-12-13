#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// LauncherUiFfi.h — Tools3000_LauncherUi.dll C ABI 函数指针表（延迟 LoadLibraryW 绑定）
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_LAUNCHERUIFFI_H
#define TOOLS3000_UI_LAUNCHERUIFFI_H

#include <windows.h>
#include <cstdint>

namespace tools3000::ui {

using T3kLauncherActionCallback = void (*)(void* userData, const char* actionJsonUtf8);

struct LauncherUiDllApi {
    using InitFn = int32_t (*)(const char*, T3kLauncherActionCallback, void*);
    using ShowFn = int32_t (*)(const char*);
    using VoidFn = void (*)();
    using SetJsonFn = void (*)(const char*);
    using IsVisibleFn = int32_t (*)();

    HMODULE module = nullptr;
    InitFn init = nullptr;
    VoidFn shutdown = nullptr;
    ShowFn show = nullptr;
    VoidFn hide = nullptr;
    VoidFn focus = nullptr;
    SetJsonFn setFavorites = nullptr;
    SetJsonFn setResults = nullptr;
    SetJsonFn notify = nullptr;
    IsVisibleFn isVisible = nullptr;

    bool isLoaded() const noexcept {
        return module != nullptr && init != nullptr && shutdown != nullptr && show != nullptr &&
               hide != nullptr && focus != nullptr && setFavorites != nullptr &&
               setResults != nullptr && isVisible != nullptr;
    }

    bool load(const wchar_t* dllPath) noexcept {
        if (isLoaded()) return true;
        HMODULE handle = LoadLibraryW(dllPath);
        if (!handle) return false;
        auto resolve = [handle](const char* name) noexcept -> FARPROC {
            return GetProcAddress(handle, name);
        };
        init = reinterpret_cast<InitFn>(resolve("t3k_launcher_ui_init"));
        shutdown = reinterpret_cast<VoidFn>(resolve("t3k_launcher_ui_shutdown"));
        show = reinterpret_cast<ShowFn>(resolve("t3k_launcher_ui_show"));
        hide = reinterpret_cast<VoidFn>(resolve("t3k_launcher_ui_hide"));
        focus = reinterpret_cast<VoidFn>(resolve("t3k_launcher_ui_focus"));
        setFavorites = reinterpret_cast<SetJsonFn>(resolve("t3k_launcher_ui_set_favorites"));
        setResults = reinterpret_cast<SetJsonFn>(resolve("t3k_launcher_ui_set_results"));
        notify = reinterpret_cast<SetJsonFn>(resolve("t3k_launcher_ui_notify"));
        isVisible = reinterpret_cast<IsVisibleFn>(resolve("t3k_launcher_ui_is_visible"));

        if (!init || !shutdown || !show || !hide || !focus || !setFavorites || !setResults ||
            !isVisible) {
            FreeLibrary(handle);
            *this = LauncherUiDllApi{};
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
        *this = LauncherUiDllApi{};
    }
};

}  // namespace tools3000::ui

#endif  // TOOLS3000_UI_LAUNCHERUIFIX_H
