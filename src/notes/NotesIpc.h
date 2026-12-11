#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesIpc — 随笔/待办的 C++ ↔ 前端消息处理器注册
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_NOTES_NOTESIPC_H
#define TOOLS3000_NOTES_NOTESIPC_H

namespace tools3000::notes {

/// 注册全部 notes.* 宿主处理器（进程内仅需调用一次）
void registerNotesHandlers();

}  // namespace tools3000::notes

#endif  // TOOLS3000_NOTES_NOTESIPC_H
