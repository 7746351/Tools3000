#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// SlintNotesHost — 原生侧笺（SideNote 方案）宿主
//
//   * 一个进程内多窗口：屏幕边缘入口 + 待办/便签面板 + 每张便签一个工具窗口；
//   * 数据仍由 NotesStore 单一事实源持有，宿主只做 JSON 快照与命令落库；
//   * Tools3000_NotesUi.dll 缺失时由 NotesWindow 无缝回退 WebView2 版。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_UI_SLINTNOTESHOST_H
#define TOOLS3000_UI_SLINTNOTESHOST_H

#include "ui/NotesUiFfi.h"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <string>

namespace tools3000::ui {

class SlintNotesHost {
public:
    static SlintNotesHost& instance();

    /// DLL 是否存在（不做加载，供路由决策）
    static bool isDllAvailable();

    /// 已成功初始化并持有 Slint 窗口族
    bool isActive() const noexcept { return m_initialized; }

    /// 返回 false 表示 DLL 不可用，调用方应回退 WebView2
    bool show(HINSTANCE hInstance);
    void hide();
    void toggle();
    bool isVisible() const noexcept { return m_visible.load(std::memory_order_acquire); }
    void destroy();

private:
    SlintNotesHost() = default;
    ~SlintNotesHost() = default;
    SlintNotesHost(const SlintNotesHost&) = delete;
    SlintNotesHost& operator=(const SlintNotesHost&) = delete;

    static std::filesystem::path resolveDllPath();
    bool ensureLoaded();
    void pushState(bool entryVisible);
    std::string buildStateJson(bool entryVisible) const;
    void handleActionOnMainThread(const std::string& actionJson);
    static void onActionTrampoline(void* userData, const char* actionJsonUtf8);

    NotesUiDllApi m_api;
    bool m_initialized = false;
    std::atomic<bool> m_visible{false};
};

}  // namespace tools3000::ui

#endif  // TOOLS3000_UI_SLINTNOTESHOST_H
