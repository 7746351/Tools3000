#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// SlintLauncherWindow.h — 原生 Rust/Slint 启动器宿主控制器（零 WebView2）
//
//   1. 按需延迟 LoadLibraryW("Tools3000_LauncherUi.dll")，DLL 缺失时由调用方回退 WebView2；
//   2. 复用既有 LauncherService IPC（收藏读写、程序启动、搜索、文件选择），不新增数据源；
//   3. 窗口显隐、置顶、失焦收起、外部文件拖入全部由 DLL 内 winit/Win32 层接管；
//   4. 动作回调一律切回主线程执行，杜绝在 Slint 线程触碰 IPC/COM。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_SLINTLAUNCHERWINDOW_H
#define TOOLS3000_UI_SLINTLAUNCHERWINDOW_H

#include "ui/LauncherUiFfi.h"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <string>

namespace tools3000::ui {

class SlintLauncherWindow final {
public:
    static SlintLauncherWindow& instance();

    static bool isDllAvailable();
    static std::filesystem::path resolveDllPath();

    void toggle(HINSTANCE hInstance = nullptr);
    void show(HINSTANCE hInstance = nullptr);
    void hide();
    void focus();
    bool isVisible() const noexcept;
    void destroy();

private:
    SlintLauncherWindow() = default;
    ~SlintLauncherWindow();
    SlintLauncherWindow(const SlintLauncherWindow&) = delete;
    SlintLauncherWindow& operator=(const SlintLauncherWindow&) = delete;

    bool ensureLoaded();
    void handleActionOnMainThread(const std::string& actionJson);
    void pushFavorites();
    void pushSearchResults(const std::string& query);
    void pickAndAdd();
    std::string resolveShortcut() const;
    static void onActionTrampoline(void* userData, const char* actionJsonUtf8);

    LauncherUiDllApi m_api;
    bool m_initialized = false;
    std::atomic<bool> m_visible{false};
    bool m_pickInProgress = false;
    unsigned long long m_suppressBlurUntil = 0;
    std::string m_language;
};

}  // namespace tools3000::ui

#endif  // TOOLS3000_UI_SLINTLAUNCHERWINDOW_H
