#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesWindow — 随笔与待办独立管理窗口（WebView2 宿主）
//
// 职责:
//   1. 独立顶层窗口承载 #/notes 前端页面，与设置中心互不干扰；
//   2. 复用 WebViewEnvironmentManager 共享浏览器进程，闲置可整体回收；
//   3. 仅放行 notes.* / 主题与通用只读方法，延续最小权限消息白名单；
//   4. 支持三种显示形态：普通窗口 / 桌面固定便签 / 屏幕右缘自动隐藏停靠。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_NOTESWINDOW_H
#define TOOLS3000_UI_NOTESWINDOW_H

#include "ui/WebViewEnvironmentManager.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <string_view>

struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Environment;

namespace tools3000::ui {

enum class NotesDisplayMode { Windowed = 0, Pin = 1, Dock = 2 };

class NotesWindow {
public:
    static NotesWindow& instance();

    /// 创建并显示窗口（已创建则恢复至配置中的显示形态）
    void show(HINSTANCE hInstance);

    /// 切换显隐（Alt+N 等快捷键用：Slint 侧 seed EntryUi + toggle panel；WebView2 回退侧做窗口级 toggle）
    void toggle(HINSTANCE hInstance);

    /// 隐藏窗口（保留 WebView 与状态）
    void hide();

    bool isVisible() const;

    /// 销毁窗口与 WebView 控制器
    void destroy();

    /// 当前显示形态
    NotesDisplayMode displayMode() const { return m_mode; }

    /// 切换显示形态：立即生效并持久化到 /notes/displayMode
    bool applyDisplayMode(NotesDisplayMode mode, HINSTANCE hInstance);

    /// 停靠态：把边缘圆球展开为面板
    void expandDock();
    /// 停靠态当前是否收起为圆球
    bool isDockCollapsed() const { return m_mode == NotesDisplayMode::Dock && !m_dockExpanded; }

    static NotesDisplayMode parseDisplayMode(std::string_view value);
    static const char* displayModeKey(NotesDisplayMode mode);

private:
    NotesWindow() = default;
    ~NotesWindow() = default;
    NotesWindow(const NotesWindow&) = delete;
    NotesWindow& operator=(const NotesWindow&) = delete;

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool ensureWindow(HINSTANCE hInstance);
    void initWebView();
    void updateBounds();
    void registerEventPusher();
    void unregisterEventPusher();

    void enterWindowedMode();
    void enterPinMode();
    void enterDockMode();
    void applyOverlayStyles(bool topmost);
    void loadPinBounds(RECT& bounds) const;
    void savePinBounds();
    void saveWindowedBounds();
    void startDockWatcher();
    void stopDockWatcher();
    void pollDockHover();
    void updateDockLayout(bool expanded);
    RECT dockRect(bool expanded) const;
    void loadDockLayout();
    void saveDockSize();
    void applyDockWindowRegion(bool collapsed);
    void pushDockState();
    void saveDisplayMode();

    HWND m_hwnd = nullptr;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_webView;
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_environment;
    WebViewEnvironmentManager::SurfaceLease m_envLease;
    std::atomic<bool> m_webViewReady{false};
    std::atomic<bool> m_surfaceLeaseHeld{false};
    std::atomic<std::uint64_t> m_generation{0};

    NotesDisplayMode m_mode = NotesDisplayMode::Windowed;
    RECT m_windowedBounds{};
    bool m_hasWindowedBounds = false;
    bool m_dockExpanded = false;
    int m_dockOutsideTicks = 0;
    int m_dockPanelWidth = 0;
    int m_dockPanelHeight = 0;
    int m_dockOrbTop = -1;  // <0 表示垂直居中
};

}  // namespace tools3000::ui

#endif  // TOOLS3000_UI_NOTESWINDOW_H
