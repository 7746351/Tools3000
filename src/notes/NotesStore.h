#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesStore — 随笔与待办的本地持久化数据层
//
// 设计约束:
//   1. 单文件 notes.json 存放于配置目录（与 config.json 同级），原子替换写盘；
//   2. 全部读写受互斥锁保护，提醒线程与 IPC 线程可并发访问；
//   3. 提醒去重字段 remindedForDueAt 持久化，重启后不会重复轰炸同一条待办。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_NOTES_NOTESSTORE_H
#define TOOLS3000_NOTES_NOTESSTORE_H

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace tools3000::notes {

struct NoteItem {
    std::string id;
    std::string title;
    std::string content;
    std::string color;
    bool pinned = false;
    std::int64_t createdAt = 0;  // Unix 秒
    std::int64_t updatedAt = 0;  // Unix 秒
};

struct TodoItem {
    std::string id;
    std::string title;
    std::int64_t dueAt = 0;              // Unix 秒，0 表示无截止时间
    int remindBeforeMinutes = 10;        // 提前提醒分钟数
    bool done = false;
    std::int64_t createdAt = 0;
    std::int64_t updatedAt = 0;
    std::int64_t remindedForDueAt = 0;   // 已提醒过的 dueAt，用于去重
};

struct NotesSettings {
    bool remindersEnabled = true;
    int defaultRemindBeforeMinutes = 10;
};

class NotesStore {
public:
    static NotesStore& instance();

    /// 绑定配置目录并载入 notes.json（重复调用只重新载入）
    void initialize(const std::filesystem::path& configDir);

    /// 原始快照（深拷贝，调用方安全持有）
    std::vector<NoteItem> notes() const;
    std::vector<TodoItem> todos() const;
    NotesSettings settings() const;

    /// 新增或更新（id 为空时新建），返回最终 id；失败返回空串
    std::string upsertNote(const NoteItem& note);
    bool deleteNote(const std::string& id);

    std::string upsertTodo(const TodoItem& todo);
    bool deleteTodo(const std::string& id);
    bool setTodoDone(const std::string& id, bool done);

    bool updateSettings(const NotesSettings& settings);

    /// 标记某条待办已针对指定 dueAt 提醒过（持久化，防重启重复提醒）
    bool markReminderSent(const std::string& id, std::int64_t dueAt);

    /// 当前 Unix 秒
    static std::int64_t nowSeconds();

private:
    NotesStore() = default;
    ~NotesStore() = default;
    NotesStore(const NotesStore&) = delete;
    NotesStore& operator=(const NotesStore&) = delete;

    void loadLocked();
    bool saveLocked();
    static std::string generateId();

    mutable std::mutex m_mutex;
    std::filesystem::path m_filePath;
    std::vector<NoteItem> m_notes;
    std::vector<TodoItem> m_todos;
    NotesSettings m_settings;
    std::uint64_t m_idCounter = 0;
};

}  // namespace tools3000::notes

#endif  // TOOLS3000_NOTES_NOTESSTORE_H
