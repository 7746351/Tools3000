#include "notes/NotesStore.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <format>

namespace tools3000::notes {
namespace {

constexpr int kSchemaVersion = 1;
constexpr int kMaxRemindBeforeMinutes = 7 * 24 * 60;

nlohmann::json noteToJson(const NoteItem& note) {
    return {
        {"id", note.id},
        {"title", note.title},
        {"content", note.content},
        {"color", note.color},
        {"pinned", note.pinned},
        {"createdAt", note.createdAt},
        {"updatedAt", note.updatedAt},
    };
}

nlohmann::json todoToJson(const TodoItem& todo) {
    return {
        {"id", todo.id},
        {"title", todo.title},
        {"dueAt", todo.dueAt},
        {"remindBeforeMinutes", todo.remindBeforeMinutes},
        {"done", todo.done},
        {"createdAt", todo.createdAt},
        {"updatedAt", todo.updatedAt},
        {"remindedForDueAt", todo.remindedForDueAt},
    };
}

NoteItem noteFromJson(const nlohmann::json& value) {
    NoteItem note;
    note.id = value.value("id", std::string{});
    note.title = value.value("title", std::string{});
    note.content = value.value("content", std::string{});
    note.color = value.value("color", std::string{});
    note.pinned = value.value("pinned", false);
    note.createdAt = value.value("createdAt", std::int64_t{0});
    note.updatedAt = value.value("updatedAt", std::int64_t{0});
    return note;
}

TodoItem todoFromJson(const nlohmann::json& value) {
    TodoItem todo;
    todo.id = value.value("id", std::string{});
    todo.title = value.value("title", std::string{});
    todo.dueAt = value.value("dueAt", std::int64_t{0});
    todo.remindBeforeMinutes = std::clamp(
        value.value("remindBeforeMinutes", 10), 0, kMaxRemindBeforeMinutes);
    todo.done = value.value("done", false);
    todo.createdAt = value.value("createdAt", std::int64_t{0});
    todo.updatedAt = value.value("updatedAt", std::int64_t{0});
    todo.remindedForDueAt = value.value("remindedForDueAt", std::int64_t{0});
    return todo;
}

}  // namespace

NotesStore& NotesStore::instance() {
    static NotesStore store;
    return store;
}

std::int64_t NotesStore::nowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string NotesStore::generateId() {
    static std::atomic<std::uint64_t> counter{0};
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    return std::format("{:x}-{:x}", static_cast<std::uint64_t>(millis),
                       counter.fetch_add(1, std::memory_order_relaxed));
}

void NotesStore::initialize(const std::filesystem::path& configDir) {
    std::lock_guard lock(m_mutex);
    m_filePath = configDir / L"notes.json";
    loadLocked();
}

void NotesStore::loadLocked() {
    m_notes.clear();
    m_todos.clear();
    m_settings = NotesSettings{};
    std::ifstream input(m_filePath, std::ios::binary);
    if (!input.is_open()) {
        return;
    }
    try {
        nlohmann::json root;
        input >> root;
        if (!root.is_object()) {
            return;
        }
        if (root.contains("settings") && root["settings"].is_object()) {
            const auto& settings = root["settings"];
            m_settings.remindersEnabled = settings.value("remindersEnabled", true);
            m_settings.defaultRemindBeforeMinutes = std::clamp(
                settings.value("defaultRemindBeforeMinutes", 10), 0, kMaxRemindBeforeMinutes);
        }
        if (root.contains("notes") && root["notes"].is_array()) {
            for (const auto& item : root["notes"]) {
                if (!item.is_object()) continue;
                auto note = noteFromJson(item);
                if (!note.id.empty()) {
                    m_notes.push_back(std::move(note));
                }
            }
        }
        if (root.contains("todos") && root["todos"].is_array()) {
            for (const auto& item : root["todos"]) {
                if (!item.is_object()) continue;
                auto todo = todoFromJson(item);
                if (!todo.id.empty()) {
                    m_todos.push_back(std::move(todo));
                }
            }
        }
    } catch (...) {
        // 配置损坏时保持空数据，绝不阻塞主流程；下次保存会覆盖为合法结构
        m_notes.clear();
        m_todos.clear();
        m_settings = NotesSettings{};
    }
}

bool NotesStore::saveLocked() {
    if (m_filePath.empty()) {
        return false;
    }
    nlohmann::json root;
    root["version"] = kSchemaVersion;
    root["settings"] = {
        {"remindersEnabled", m_settings.remindersEnabled},
        {"defaultRemindBeforeMinutes", m_settings.defaultRemindBeforeMinutes},
    };
    root["notes"] = nlohmann::json::array();
    for (const auto& note : m_notes) {
        root["notes"].push_back(noteToJson(note));
    }
    root["todos"] = nlohmann::json::array();
    for (const auto& todo : m_todos) {
        root["todos"].push_back(todoToJson(todo));
    }

    std::error_code ec;
    std::filesystem::create_directories(m_filePath.parent_path(), ec);
    const auto tempPath = m_filePath.wstring() + L".tmp";
    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            return false;
        }
        output << root.dump(2);
        output.flush();
        if (!output.good()) {
            return false;
        }
    }
    return MoveFileExW(tempPath.c_str(), m_filePath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::vector<NoteItem> NotesStore::notes() const {
    std::lock_guard lock(m_mutex);
    auto result = m_notes;
    std::stable_sort(result.begin(), result.end(), [](const NoteItem& lhs, const NoteItem& rhs) {
        if (lhs.pinned != rhs.pinned) return lhs.pinned;
        return lhs.updatedAt > rhs.updatedAt;
    });
    return result;
}

std::vector<TodoItem> NotesStore::todos() const {
    std::lock_guard lock(m_mutex);
    auto result = m_todos;
    std::stable_sort(result.begin(), result.end(), [](const TodoItem& lhs, const TodoItem& rhs) {
        if (lhs.done != rhs.done) return !lhs.done;
        const bool lhsHasDue = lhs.dueAt > 0;
        const bool rhsHasDue = rhs.dueAt > 0;
        if (lhsHasDue != rhsHasDue) return lhsHasDue;
        if (lhsHasDue && lhs.dueAt != rhs.dueAt) return lhs.dueAt < rhs.dueAt;
        return lhs.updatedAt > rhs.updatedAt;
    });
    return result;
}

NotesSettings NotesStore::settings() const {
    std::lock_guard lock(m_mutex);
    return m_settings;
}

std::string NotesStore::upsertNote(const NoteItem& note) {
    std::lock_guard lock(m_mutex);
    const auto now = nowSeconds();
    if (note.id.empty()) {
        NoteItem created = note;
        created.id = generateId();
        created.createdAt = now;
        created.updatedAt = now;
        m_notes.push_back(std::move(created));
        if (!saveLocked()) {
            return {};
        }
        return m_notes.back().id;
    }
    for (auto& existing : m_notes) {
        if (existing.id != note.id) continue;
        existing.title = note.title;
        existing.content = note.content;
        existing.color = note.color;
        existing.pinned = note.pinned;
        existing.updatedAt = now;
        if (!saveLocked()) {
            return {};
        }
        return existing.id;
    }
    return {};
}

bool NotesStore::deleteNote(const std::string& id) {
    std::lock_guard lock(m_mutex);
    const auto removed = std::erase_if(m_notes, [&](const NoteItem& note) { return note.id == id; });
    if (removed == 0) {
        return false;
    }
    return saveLocked();
}

std::string NotesStore::upsertTodo(const TodoItem& todo) {
    std::lock_guard lock(m_mutex);
    const auto now = nowSeconds();
    if (todo.id.empty()) {
        TodoItem created = todo;
        created.id = generateId();
        created.createdAt = now;
        created.updatedAt = now;
        created.remindedForDueAt = 0;
        m_todos.push_back(std::move(created));
        if (!saveLocked()) {
            return {};
        }
        return m_todos.back().id;
    }
    for (auto& existing : m_todos) {
        if (existing.id != todo.id) continue;
        if (existing.dueAt != todo.dueAt) {
            existing.remindedForDueAt = 0;
        }
        existing.title = todo.title;
        existing.dueAt = todo.dueAt;
        existing.remindBeforeMinutes = std::clamp(todo.remindBeforeMinutes, 0, kMaxRemindBeforeMinutes);
        existing.done = todo.done;
        existing.updatedAt = now;
        if (!saveLocked()) {
            return {};
        }
        return existing.id;
    }
    return {};
}

bool NotesStore::deleteTodo(const std::string& id) {
    std::lock_guard lock(m_mutex);
    const auto removed = std::erase_if(m_todos, [&](const TodoItem& todo) { return todo.id == id; });
    if (removed == 0) {
        return false;
    }
    return saveLocked();
}

bool NotesStore::setTodoDone(const std::string& id, bool done) {
    std::lock_guard lock(m_mutex);
    for (auto& todo : m_todos) {
        if (todo.id != id) continue;
        todo.done = done;
        todo.updatedAt = nowSeconds();
        return saveLocked();
    }
    return false;
}

bool NotesStore::updateSettings(const NotesSettings& settings) {
    std::lock_guard lock(m_mutex);
    m_settings.remindersEnabled = settings.remindersEnabled;
    m_settings.defaultRemindBeforeMinutes = std::clamp(
        settings.defaultRemindBeforeMinutes, 0, kMaxRemindBeforeMinutes);
    return saveLocked();
}

bool NotesStore::markReminderSent(const std::string& id, std::int64_t dueAt) {
    std::lock_guard lock(m_mutex);
    for (auto& todo : m_todos) {
        if (todo.id != id) continue;
        todo.remindedForDueAt = dueAt;
        return saveLocked();
    }
    return false;
}

}  // namespace tools3000::notes
