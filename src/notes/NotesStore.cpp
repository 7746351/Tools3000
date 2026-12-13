#include "notes/NotesStore.h"
#include "core/utils/WinUtils.h"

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
#include <string_view>

namespace tools3000::notes {
namespace {

constexpr int kSchemaVersion = 2;
constexpr int kMaxRemindBeforeMinutes = 7 * 24 * 60;
constexpr std::size_t kMaxTagsPerItem = 32;
constexpr std::size_t kMaxTagLength = 48;
constexpr int kMaxSnapshots = 14;
constexpr std::int64_t kSnapshotIntervalSeconds = 5 * 60;
constexpr std::string_view kSnapshotPrefix = "notes-";
constexpr std::string_view kSnapshotSuffix = ".json";

std::vector<std::string> tagsFromJson(const nlohmann::json& value) {
    std::vector<std::string> tags;
    if (!value.is_array()) {
        return tags;
    }
    for (const auto& item : value) {
        if (!item.is_string()) continue;
        auto tag = item.get<std::string>();
        if (tag.empty() || tag.size() > kMaxTagLength) continue;
        if (std::find(tags.begin(), tags.end(), tag) != tags.end()) continue;
        tags.push_back(std::move(tag));
        if (tags.size() >= kMaxTagsPerItem) break;
    }
    return tags;
}

nlohmann::json noteToJson(const NoteItem& note) {
    return {
        {"id", note.id},
        {"title", note.title},
        {"content", note.content},
        {"color", note.color},
        {"tags", note.tags},
        {"pinned", note.pinned},
        {"favorite", note.favorite},
        {"archived", note.archived},
        {"deletedAt", note.deletedAt},
        {"createdAt", note.createdAt},
        {"updatedAt", note.updatedAt},
        {"docked", note.docked},
        {"dockSide", note.dockSide},
        {"dockSlot", note.dockSlot},
        {"collapsed", note.collapsed},
        {"x", note.x},
        {"y", note.y},
        {"width", note.width},
        {"height", note.height},
    };
}

nlohmann::json todoToJson(const TodoItem& todo) {
    return {
        {"id", todo.id},
        {"title", todo.title},
        {"tags", todo.tags},
        {"dueAt", todo.dueAt},
        {"remindBeforeMinutes", todo.remindBeforeMinutes},
        {"important", todo.important},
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
    if (value.contains("tags")) {
        note.tags = tagsFromJson(value["tags"]);
    }
    note.pinned = value.value("pinned", false);
    note.favorite = value.value("favorite", false);
    note.archived = value.value("archived", false);
    note.deletedAt = value.value("deletedAt", std::int64_t{0});
    note.createdAt = value.value("createdAt", std::int64_t{0});
    note.updatedAt = value.value("updatedAt", std::int64_t{0});
    note.docked = value.value("docked", false);
    note.dockSide = value.value("dockSide", std::string{"right"});
    note.dockSlot = value.value("dockSlot", 0);
    note.collapsed = value.value("collapsed", false);
    note.x = value.value("x", -1);
    note.y = value.value("y", -1);
    note.width = value.value("width", 0);
    note.height = value.value("height", 0);
    return note;
}

TodoItem todoFromJson(const nlohmann::json& value) {
    TodoItem todo;
    todo.id = value.value("id", std::string{});
    todo.title = value.value("title", std::string{});
    if (value.contains("tags")) {
        todo.tags = tagsFromJson(value["tags"]);
    }
    todo.dueAt = value.value("dueAt", std::int64_t{0});
    todo.remindBeforeMinutes = std::clamp(
        value.value("remindBeforeMinutes", 10), 0, kMaxRemindBeforeMinutes);
    todo.done = value.value("done", false);
    todo.important = value.value("important", false);
    todo.createdAt = value.value("createdAt", std::int64_t{0});
    todo.updatedAt = value.value("updatedAt", std::int64_t{0});
    todo.remindedForDueAt = value.value("remindedForDueAt", std::int64_t{0});
    return todo;
}

bool isSafeSnapshotName(const std::string& name) {
    if (name.size() <= kSnapshotPrefix.size() + kSnapshotSuffix.size()) return false;
    if (name.rfind(kSnapshotPrefix, 0) != 0) return false;
    if (name.compare(name.size() - kSnapshotSuffix.size(), kSnapshotSuffix.size(), kSnapshotSuffix) != 0) {
        return false;
    }
    for (char ch : name) {
        const bool allowed = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') ||
                             (ch >= 'A' && ch <= 'Z') || ch == '-' || ch == '_' || ch == '.';
        if (!allowed) return false;
    }
    return true;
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
    m_configDir = configDir;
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

std::filesystem::path NotesStore::snapshotDirectoryLocked() const {
    return m_configDir / L"snapshots";
}

void NotesStore::pruneSnapshotsLocked() const {
    std::error_code ec;
    const auto dir = snapshotDirectoryLocked();
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const auto name = tools3000::core::WinUtils::pathToUtf8(entry.path().filename());
        if (isSafeSnapshotName(name)) {
            names.push_back(name);
        }
    }
    if (names.size() <= static_cast<std::size_t>(kMaxSnapshots)) {
        return;
    }
    // 文件名内嵌零填充 epoch 秒，字典序即时间序
    std::sort(names.begin(), names.end());
    const auto excess = names.size() - static_cast<std::size_t>(kMaxSnapshots);
    for (std::size_t i = 0; i < excess; ++i) {
        std::filesystem::remove(dir / names[i], ec);
    }
}

void NotesStore::createSnapshotLocked() {
    if (m_configDir.empty()) return;
    std::error_code ec;
    if (!std::filesystem::exists(m_filePath, ec)) return;
    const auto dir = snapshotDirectoryLocked();
    std::filesystem::create_directories(dir, ec);
    if (ec) return;
    const auto stamp = nowSeconds();
    auto name = std::format("{}{:010d}{}", kSnapshotPrefix, stamp, kSnapshotSuffix);
    auto target = dir / name;
    for (int attempt = 1; attempt < 10 && std::filesystem::exists(target, ec); ++attempt) {
        name = std::format("{}{:010d}-{}{}", kSnapshotPrefix, stamp, attempt, kSnapshotSuffix);
        target = dir / name;
    }
    std::filesystem::copy_file(m_filePath, target,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        return;
    }
    pruneSnapshotsLocked();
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

    const auto now = nowSeconds();
    if (now - m_lastSnapshotAt >= kSnapshotIntervalSeconds) {
        createSnapshotLocked();
        m_lastSnapshotAt = now;
    }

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
        if (lhs.favorite != rhs.favorite) return lhs.favorite;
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
        existing.tags = note.tags;
        existing.pinned = note.pinned;
        existing.favorite = note.favorite;
        existing.archived = note.archived;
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

bool NotesStore::setNoteFlags(const std::string& id,
                              std::optional<bool> favorite,
                              std::optional<bool> archived,
                              std::optional<std::int64_t> deletedAt) {
    std::lock_guard lock(m_mutex);
    for (auto& note : m_notes) {
        if (note.id != id) continue;
        if (favorite.has_value()) note.favorite = *favorite;
        if (archived.has_value()) note.archived = *archived;
        if (deletedAt.has_value()) note.deletedAt = *deletedAt;
        note.updatedAt = nowSeconds();
        return saveLocked();
    }
    return false;
}

bool NotesStore::setNoteLayout(const std::string& id,
                               int x,
                               int y,
                               int width,
                               int height,
                               bool docked,
                               const std::string& dockSide,
                               int dockSlot,
                               bool collapsed) {
    std::lock_guard lock(m_mutex);
    for (auto& note : m_notes) {
        if (note.id != id) continue;
        note.x = x;
        note.y = y;
        note.width = std::max(width, 0);
        note.height = std::max(height, 0);
        note.docked = docked;
        note.dockSide = dockSide.empty() ? std::string{"right"} : dockSide;
        note.dockSlot = std::max(dockSlot, 0);
        note.collapsed = collapsed;
        return saveLocked();
    }
    return false;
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
        existing.tags = todo.tags;
        existing.dueAt = todo.dueAt;
        existing.remindBeforeMinutes = std::clamp(todo.remindBeforeMinutes, 0, kMaxRemindBeforeMinutes);
        existing.important = todo.important;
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

std::vector<NotesSnapshotInfo> NotesStore::snapshots() const {
    std::lock_guard lock(m_mutex);
    std::vector<NotesSnapshotInfo> result;
    if (m_configDir.empty()) return result;
    std::error_code ec;
    const auto dir = snapshotDirectoryLocked();
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const auto name = tools3000::core::WinUtils::pathToUtf8(entry.path().filename());
        if (!isSafeSnapshotName(name)) continue;
        NotesSnapshotInfo info;
        info.name = name;
        // 文件名格式 notes-<10 位 epoch>[ -n ].json
        const auto stampText = name.substr(kSnapshotPrefix.size(),
                                           std::min<std::size_t>(10, name.size() - kSnapshotPrefix.size()));
        try {
            info.createdAt = std::stoll(stampText);
        } catch (...) {
            info.createdAt = 0;
        }
        try {
            std::ifstream input(entry.path(), std::ios::binary);
            nlohmann::json root;
            input >> root;
            if (root.contains("notes") && root["notes"].is_array()) {
                info.noteCount = static_cast<int>(root["notes"].size());
            }
            if (root.contains("todos") && root["todos"].is_array()) {
                info.todoCount = static_cast<int>(root["todos"].size());
            }
        } catch (...) {
            // 无法解析的快照仍列出，恢复时会再次校验
        }
        result.push_back(std::move(info));
    }
    std::sort(result.begin(), result.end(), [](const NotesSnapshotInfo& lhs, const NotesSnapshotInfo& rhs) {
        return lhs.createdAt > rhs.createdAt;
    });
    return result;
}

bool NotesStore::restoreSnapshot(const std::string& name) {
    if (!isSafeSnapshotName(name) || m_configDir.empty()) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    const auto path = snapshotDirectoryLocked() / name;
    nlohmann::json root;
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input.is_open()) return false;
        input >> root;
    } catch (...) {
        return false;
    }
    if (!root.is_object()) return false;
    if (!root.contains("notes") || !root["notes"].is_array()) return false;

    std::vector<NoteItem> notes;
    std::vector<TodoItem> todos;
    NotesSettings settings = m_settings;
    if (root.contains("settings") && root["settings"].is_object()) {
        const auto& node = root["settings"];
        settings.remindersEnabled = node.value("remindersEnabled", true);
        settings.defaultRemindBeforeMinutes = std::clamp(
            node.value("defaultRemindBeforeMinutes", 10), 0, kMaxRemindBeforeMinutes);
    }
    for (const auto& item : root["notes"]) {
        if (!item.is_object()) continue;
        auto note = noteFromJson(item);
        if (!note.id.empty()) notes.push_back(std::move(note));
    }
    if (root.contains("todos") && root["todos"].is_array()) {
        for (const auto& item : root["todos"]) {
            if (!item.is_object()) continue;
            auto todo = todoFromJson(item);
            if (!todo.id.empty()) todos.push_back(std::move(todo));
        }
    }

    m_notes = std::move(notes);
    m_todos = std::move(todos);
    m_settings = settings;
    // 恢复前先把当前数据留档，避免误恢复后无法回退
    createSnapshotLocked();
    m_lastSnapshotAt = nowSeconds();
    return saveLocked();
}

}  // namespace tools3000::notes
