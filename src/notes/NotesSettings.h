#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesSettings.h — 内置模块「随笔与待办」已下线
//
// 该功能已从产品中移除，所有入口（侧栏、托盘、Alt+N、Slint 侧笺面板）均已删除。
// 保留 isNotesModuleEnabled() 作为编译期恒 false 的安全闸门，供遗留调用点早退。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_NOTES_NOTESSETTINGS_H
#define TOOLS3000_NOTES_NOTESSETTINGS_H

namespace tools3000::notes {

/// 随笔与待办已从产品中移除：无论历史配置中是否残留 true，一律返回 false。
inline bool isNotesModuleEnabled() {
    return false;
}

}  // namespace tools3000::notes

#endif  // TOOLS3000_NOTES_NOTESSETTINGS_H
