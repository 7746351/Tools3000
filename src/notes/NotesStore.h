#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// NotesStore — 随笔与待办的本地持久化数据层
//
// 设计约束:
//   1. 单文件 notes.json 存放于配置目录（与 config.json 同级），原子替换写盘；
//   2. 全部读写受互斥锁保护，提醒线程与 IPC 线程可并发访问；
//   3. 提醒去重字段 remindedForDueAt 持久化，重启后不会重复轰炸同一条待办；
//   4. 自动快照写入 snapshots/ 子目录，最多保留 14 份，5 分钟节流，防止高频保存刷爆磁盘。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_NOTES_NOTESSTORE_H
#define TOOLS3000_NOTES_NOTESSTORE_H

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace tools3000::notes {

struct NoteItem {
    std::string id;
    std::string title;
    std::string content;
    std::string color;
    std::vector<std::string> tags;
    bool pinned = false;
    bool favorite = false;
    bool archived = false;
    std::int64_t deletedAt = 0;  // Unix 秒，>0 表示在回收站
    std::int64_t createdAt = 0;  // Unix 秒
    std::int64_t updatedAt = 0;  // Unix 秒

    // 侧笺桌面形态（物理像素；x/y < 0 表示尚未定位，宽高为展开态尺寸）
    bool docked = false;
    std::string dockSide = "right";  // right / left
    int dockSlot = 0;                // 贴边书签条排序槽位
    bool collapsed = false;          // 是否收起为书签条
    int x = -1;
    int y = -1;
    int width = 0;
    int height = 0;
};

struct TodoItem {
    std::string id;
    std::string title;
    std::vector<std::string> tags;
    std::int64_t dueAt = 0;              // Unix 秒，0 表示无截止时间
    int remindBeforeMinutes = 10;        // 提前提醒分钟数
    bool important = false;              // 重要标记（「重要」看板）
    bool done = false;
    std::int64_t createdAt = 0;
    std::int64_t updatedAt = 0;
    std::int64_t remindedForDueAt = 0;   // 已提醒过的 dueAt，用于去重
};

struct NotesSettings {
    bool remindersEnabled = true;
    int defaultRemindBeforeMinutes = 10;
};

/// 快照元信息（用于「历史版本」列表）
struct NotesSnapshotInfo {
    std::string name;
    std::int64_t createdAt = 0;  // Unix 秒
    int noteCount = 0;
    int todoCount = 0;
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

    /// 收藏 / 归档 / 移入或移出回收站（nullopt 表示该字段不变）
    bool setNoteFlags(const std::string& id,
                      std::optional<bool> favorite,
                      std::optional<bool> archived,
                      std::optional<std::int64_t> deletedAt);

    /// 仅更新桌面形态（位置/尺寸/停靠/收起），不触碰正文与标签
    bool setNoteLayout(const std::string& id,
                       int x,
                       int y,
                       int width,
                       int height,
                       bool docked,
                       const std::string& dockSide,
                       int dockSlot,
                       bool collapsed);

    std::string upsertTodo(const TodoItem& todo);
    bool deleteTodo(const std::string& id);
    bool setTodoDone(const std::string& id, bool done);

    bool updateSettings(const NotesSettings& settings);

    /// 标记某条待办已针对指定 dueAt 提醒过（持久化，防重启重复提醒）
    bool markReminderSent(const std::string& id, std::int64_t dueAt);

    /// 历史快照（按时间倒序）
    std::vector<NotesSnapshotInfo> snapshots() const;
    /// 用指定快照覆盖当前数据；恢复前会自动给现有数据留一份快照
    bool restoreSnapshot(const std::string& name);

    /// 当前 Unix 秒
    static std::int64_t nowSeconds();

private:
    NotesStore() = default;
    ~NotesStore() = default;
    NotesStore(const NotesStore&) = delete;
    NotesStore& operator=(const NotesStore&) = delete;

    void loadLocked();
    bool saveLocked();
    std::filesystem::path snapshotDirectoryLocked() const;
    void createSnapshotLocked();
    void pruneSnapshotsLocked() const;
    static std::string generateId();

    mutable std::mutex m_mutex;
    std::filesystem::path m_configDir;
    std::filesystem::path m_filePath;
    std::vector<NoteItem> m_notes;
    std::vector<TodoItem> m_todos;
    NotesSettings m_settings;
    std::uint64_t m_idCounter = 0;
    std::int64_t m_lastSnapshotAt = 0;
};

}  // namespace tools3000::notes

#endif  // TOOLS3000_NOTES_NOTESSTORE_H
