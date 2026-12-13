#include "notes/NotesIpc.h"

#include "core/ipc/MessageBridge.h"
#include "notes/NotesSettings.h"
#include "notes/NotesStore.h"
#include "notes/ReminderService.h"
#include "ui/NotesWindow.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tools3000::notes {
namespace {

using nlohmann::json;

constexpr std::size_t kMaxTitleLength = 512;
constexpr std::size_t kMaxContentLength = 1024 * 1024;
constexpr std::size_t kMaxIdLength = 64;
constexpr int kMaxRemindBeforeMinutes = 7 * 24 * 60;

json noteJson(const NoteItem& note) {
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

json todoJson(const TodoItem& todo) {
    return {
        {"id", todo.id},
        {"title", todo.title},
        {"tags", todo.tags},
        {"dueAt", todo.dueAt},
        {"remindBeforeMinutes", todo.remindBeforeMinutes},
        {"done", todo.done},
        {"createdAt", todo.createdAt},
        {"updatedAt", todo.updatedAt},
    };
}

json snapshotJson() {
    auto& store = NotesStore::instance();
    const auto settings = store.settings();
    json notes = json::array();
    for (const auto& note : store.notes()) {
        notes.push_back(noteJson(note));
    }
    json todos = json::array();
    for (const auto& todo : store.todos()) {
        todos.push_back(todoJson(todo));
    }
    return {
        {"notes", notes},
        {"todos", todos},
        {"settings", {
            {"remindersEnabled", settings.remindersEnabled},
            {"defaultRemindBeforeMinutes", settings.defaultRemindBeforeMinutes},
        }},
    };
}

void pushChanged() {
    tools3000::core::MessageBridge::instance().pushEvent("notes:changed", snapshotJson());
}

bool isValidId(const json& value) {
    return value.is_string() && value.get_ref<const std::string&>().size() <= kMaxIdLength;
}

std::string readTitle(const json& params) {
    if (!params.contains("title") || !params["title"].is_string()) {
        return {};
    }
    return params["title"].get<std::string>().substr(0, kMaxTitleLength);
}

constexpr std::size_t kMaxTags = 32;
constexpr std::size_t kMaxTagLength = 48;

std::vector<std::string> readTags(const json& params) {
    std::vector<std::string> tags;
    if (!params.contains("tags") || !params["tags"].is_array()) {
        return tags;
    }
    for (const auto& item : params["tags"]) {
        if (!item.is_string()) continue;
        auto tag = item.get<std::string>();
        if (tag.empty() || tag.size() > kMaxTagLength) continue;
        if (std::find(tags.begin(), tags.end(), tag) != tags.end()) continue;
        tags.push_back(std::move(tag));
        if (tags.size() >= kMaxTags) break;
    }
    return tags;
}

}  // namespace

void registerNotesHandlers() {
    auto& mb = tools3000::core::MessageBridge::instance();

    mb.registerHostHandler("notes.getState", [](const json&) -> json {
        return snapshotJson();
    });

    mb.registerHostHandler("notes.upsertNote", [](const json& params) -> json {
        if (!params.is_object()) {
            return {{"success", false}, {"error", "invalid payload"}};
        }
        if (params.contains("id") && !isValidId(params["id"])) {
            return {{"success", false}, {"error", "invalid note id"}};
        }
        if (params.contains("content") &&
            (!params["content"].is_string() ||
             params["content"].get_ref<const std::string&>().size() > kMaxContentLength)) {
            return {{"success", false}, {"error", "note content too large"}};
        }
        NoteItem note;
        note.id = params.value("id", std::string{});
        note.title = readTitle(params);
        note.content = params.value("content", std::string{});
        note.color = params.value("color", std::string{});
        note.tags = readTags(params);
        note.pinned = params.value("pinned", false);
        note.favorite = params.value("favorite", false);
        note.archived = params.value("archived", false);
        const std::string id = NotesStore::instance().upsertNote(note);
        if (id.empty()) {
            return {{"success", false}, {"error", "failed to save note"}};
        }
        pushChanged();
        return {{"success", true}, {"id", id}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.deleteNote", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("id") || !isValidId(params["id"])) {
            return {{"success", false}, {"error", "invalid note id"}};
        }
        const bool ok = NotesStore::instance().deleteNote(params["id"].get<std::string>());
        if (ok) {
            pushChanged();
        }
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.upsertTodo", [](const json& params) -> json {
        if (!params.is_object()) {
            return {{"success", false}, {"error", "invalid payload"}};
        }
        if (params.contains("id") && !isValidId(params["id"])) {
            return {{"success", false}, {"error", "invalid todo id"}};
        }
        if (params.contains("dueAt") &&
            (!params["dueAt"].is_number_integer() || params["dueAt"].get<std::int64_t>() < 0)) {
            return {{"success", false}, {"error", "invalid dueAt"}};
        }
        TodoItem todo;
        todo.id = params.value("id", std::string{});
        todo.title = readTitle(params);
        todo.tags = readTags(params);
        todo.dueAt = params.value("dueAt", std::int64_t{0});
        todo.remindBeforeMinutes = std::clamp(
            params.value("remindBeforeMinutes", 10), 0, kMaxRemindBeforeMinutes);
        todo.important = params.value("important", false);
        todo.done = params.value("done", false);
        const std::string id = NotesStore::instance().upsertTodo(todo);
        if (id.empty()) {
            return {{"success", false}, {"error", "failed to save todo"}};
        }
        pushChanged();
        return {{"success", true}, {"id", id}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.setTodoDone", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("id") || !isValidId(params["id"]) ||
            !params.contains("done") || !params["done"].is_boolean()) {
            return {{"success", false}, {"error", "invalid payload"}};
        }
        const bool ok = NotesStore::instance().setTodoDone(
            params["id"].get<std::string>(), params["done"].get<bool>());
        if (ok) {
            pushChanged();
        }
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.deleteTodo", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("id") || !isValidId(params["id"])) {
            return {{"success", false}, {"error", "invalid todo id"}};
        }
        const bool ok = NotesStore::instance().deleteTodo(params["id"].get<std::string>());
        if (ok) {
            pushChanged();
        }
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.updateSettings", [](const json& params) -> json {
        if (!params.is_object()) {
            return {{"success", false}, {"error", "invalid payload"}};
        }
        auto settings = NotesStore::instance().settings();
        if (params.contains("remindersEnabled")) {
            if (!params["remindersEnabled"].is_boolean()) {
                return {{"success", false}, {"error", "invalid remindersEnabled"}};
            }
            settings.remindersEnabled = params["remindersEnabled"].get<bool>();
        }
        if (params.contains("defaultRemindBeforeMinutes")) {
            if (!params["defaultRemindBeforeMinutes"].is_number_integer()) {
                return {{"success", false}, {"error", "invalid defaultRemindBeforeMinutes"}};
            }
            settings.defaultRemindBeforeMinutes = std::clamp(
                params["defaultRemindBeforeMinutes"].get<int>(), 0, kMaxRemindBeforeMinutes);
        }
        const bool ok = NotesStore::instance().updateSettings(settings);
        if (ok) {
            pushChanged();
        }
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.setNoteFlags", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("id") || !isValidId(params["id"])) {
            return {{"success", false}, {"error", "invalid note id"}};
        }
        std::optional<bool> favorite;
        std::optional<bool> archived;
        std::optional<std::int64_t> deletedAt;
        if (params.contains("favorite")) {
            if (!params["favorite"].is_boolean()) {
                return {{"success", false}, {"error", "invalid favorite"}};
            }
            favorite = params["favorite"].get<bool>();
        }
        if (params.contains("archived")) {
            if (!params["archived"].is_boolean()) {
                return {{"success", false}, {"error", "invalid archived"}};
            }
            archived = params["archived"].get<bool>();
        }
        if (params.contains("deletedAt")) {
            if (!params["deletedAt"].is_number_integer() ||
                params["deletedAt"].get<std::int64_t>() < 0) {
                return {{"success", false}, {"error", "invalid deletedAt"}};
            }
            deletedAt = params["deletedAt"].get<std::int64_t>();
        }
        const bool ok = NotesStore::instance().setNoteFlags(
            params["id"].get<std::string>(), favorite, archived, deletedAt);
        if (ok) {
            pushChanged();
        }
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.updateNoteLayout", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("id") || !isValidId(params["id"])) {
            return {{"success", false}, {"error", "invalid note id"}};
        }
        if (params.contains("x") && !params["x"].is_number_integer()) {
            return {{"success", false}, {"error", "invalid x"}};
        }
        if (params.contains("y") && !params["y"].is_number_integer()) {
            return {{"success", false}, {"error", "invalid y"}};
        }
        if (params.contains("width") && !params["width"].is_number_integer()) {
            return {{"success", false}, {"error", "invalid width"}};
        }
        if (params.contains("height") && !params["height"].is_number_integer()) {
            return {{"success", false}, {"error", "invalid height"}};
        }
        const std::string side = params.value("dockSide", std::string{"right"});
        if (side != "left" && side != "right") {
            return {{"success", false}, {"error", "invalid dockSide"}};
        }
        const bool ok = NotesStore::instance().setNoteLayout(
            params["id"].get<std::string>(),
            params.value("x", -1),
            params.value("y", -1),
            params.value("width", 0),
            params.value("height", 0),
            params.value("docked", false),
            side,
            params.value("dockSlot", 0),
            params.value("collapsed", false));
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.listSnapshots", [](const json&) -> json {
        json items = json::array();
        for (const auto& snapshot : NotesStore::instance().snapshots()) {
            items.push_back({
                {"name", snapshot.name},
                {"createdAt", snapshot.createdAt},
                {"noteCount", snapshot.noteCount},
                {"todoCount", snapshot.todoCount},
            });
        }
        return {{"success", true}, {"snapshots", items}};
    });

    mb.registerHostHandler("notes.restoreSnapshot", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("name") || !params["name"].is_string()) {
            return {{"success", false}, {"error", "invalid snapshot name"}};
        }
        const bool ok = NotesStore::instance().restoreSnapshot(params["name"].get<std::string>());
        if (ok) {
            pushChanged();
        }
        return {{"success", ok}, {"state", snapshotJson()}};
    });

    mb.registerHostHandler("notes.checkRemindersNow", [](const json&) -> json {
        ReminderService::instance().checkNow();
        return {{"success", true}, {"state", snapshotJson()}};
    });

    // ── 显示形态：普通窗口 / 桌面固定便签 / 屏幕右缘自动隐藏停靠 ──────────
    mb.registerHostHandler("notes.getDisplayMode", [](const json&) -> json {
        return {{"success", true},
                {"mode", tools3000::ui::NotesWindow::displayModeKey(
                             tools3000::ui::NotesWindow::instance().displayMode())}};
    });

    mb.registerHostHandler("notes.setDisplayMode", [](const json& params) -> json {
        if (!params.is_object() || !params.contains("mode") || !params["mode"].is_string()) {
            return {{"success", false}, {"error", "invalid display mode"}};
        }
        if (!isNotesModuleEnabled()) {
            return {{"success", false}, {"error", "notes module disabled"}};
        }
        const auto mode = tools3000::ui::NotesWindow::parseDisplayMode(
            params["mode"].get<std::string>());
        const bool ok = tools3000::ui::NotesWindow::instance().applyDisplayMode(
            mode, GetModuleHandleW(nullptr));
        return {{"success", ok},
                {"mode", tools3000::ui::NotesWindow::displayModeKey(mode)}};
    });

    // ── 停靠圆球：查询状态 / 手动展开（悬停与点击均可触发） ──────────────
    mb.registerHostHandler("notes.getDockState", [](const json&) -> json {
        return {{"success", true},
                {"collapsed", tools3000::ui::NotesWindow::instance().isDockCollapsed()}};
    });

    mb.registerHostHandler("notes.expandDock", [](const json&) -> json {
        if (!isNotesModuleEnabled()) {
            return {{"success", false}, {"error", "notes module disabled"}};
        }
        tools3000::ui::NotesWindow::instance().expandDock();
        return {{"success", true}};
    });
}

}  // namespace tools3000::notes
