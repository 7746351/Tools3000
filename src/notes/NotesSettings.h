#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesSettings.h — 内置模块「随笔与待办」开关的单一事实源
//
// 配置键 /notes/moduleEnabled 由「功能模块」页写入；托盘菜单、全局热键、
// 到期提醒与窗口入口均实时读取，关闭后所有入口立即静默失效，无需重启。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_NOTES_NOTESSETTINGS_H
#define TOOLS3000_NOTES_NOTESSETTINGS_H

#include "core/config/ConfigManager.h"

namespace tools3000::notes {

/// 默认关闭：Slint 侧笺（随笔与待办）实现体验未达预期，本轮全局禁用。
/// 用户可在「功能模块」页手动重新开启。
inline bool isNotesModuleEnabled() {
    return tools3000::core::ConfigManager::instance().get<bool>("/notes/moduleEnabled", false);
}

inline void setNotesModuleEnabled(bool enabled) {
    tools3000::core::ConfigManager::instance().set<bool>("/notes/moduleEnabled", enabled);
}

}  // namespace tools3000::notes

#endif  // TOOLS3000_NOTES_NOTESSETTINGS_H
