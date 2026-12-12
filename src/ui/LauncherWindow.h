#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// LauncherWindow — 全局启动器（WebView2 宿主）
//
// 职责:
//   1. Alt+Space 呼出的轻量程序面板：固定程序图标板 / 可选搜索、计算与网页打开；
//   2. 失去焦点或 Esc 立即隐藏，不占任务栏，不打断当前工作；
//   3. 仅放行 launcher.* 与只读通用方法，延续最小权限消息白名单。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_LAUNCHERWINDOW_H
#define TOOLS3000_UI_LAUNCHERWINDOW_H

#include "ui/WebViewEnvironmentManager.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>

struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Environment;

namespace tools3000::ui {

class LauncherWindow {
public:
    static LauncherWindow& instance();

    void show(HINSTANCE hInstance);
    void hide();
    void toggle(HINSTANCE hInstance);
    bool isVisible() const;

    void destroy();

private:
    LauncherWindow() = default;
    ~LauncherWindow() = default;
    LauncherWindow(const LauncherWindow&) = delete;
    LauncherWindow& operator=(const LauncherWindow&) = delete;

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool ensureWindow(HINSTANCE hInstance);
    void initWebView();
    void updateBounds();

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

#endif  // TOOLS3000_UI_LAUNCHERWINDOW_H
