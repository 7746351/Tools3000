#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesWindow — 随笔与待办独立管理窗口（WebView2 宿主）
//
// 职责:
//   1. 独立顶层窗口承载 #/notes 前端页面，与设置中心互不干扰；
//   2. 复用 WebViewEnvironmentManager 共享浏览器进程，闲置可整体回收；
//   3. 仅放行 notes.* / 主题与通用只读方法，延续最小权限消息白名单。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_NOTESWINDOW_H
#define TOOLS3000_UI_NOTESWINDOW_H

#include "ui/WebViewEnvironmentManager.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>

struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Environment;

namespace tools3000::ui {

class NotesWindow {
public:
    static NotesWindow& instance();

    /// 创建并显示窗口（已创建则直接前置）
    void show(HINSTANCE hInstance);

    /// 隐藏窗口（保留 WebView 与状态）
    void hide();

    bool isVisible() const;

    /// 销毁窗口与 WebView 控制器
    void destroy();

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

    HWND m_hwnd = nullptr;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_webView;
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_environment;
    WebViewEnvironmentManager::SurfaceLease m_envLease;
    std::atomic<bool> m_webViewReady{false};
    std::atomic<bool> m_surfaceLeaseHeld{false};
    std::atomic<std::uint64_t> m_generation{0};
};

}  // namespace tools3000::ui

#endif  // TOOLS3000_UI_NOTESWINDOW_H
