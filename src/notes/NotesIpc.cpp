#include "notes/NotesIpc.h"

#include "core/ipc/MessageBridge.h"
#include "notes/NotesStore.h"
#include "notes/ReminderService.h"

#include <algorithm>
#include <cstdint>
#include <string>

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
        {"pinned", note.pinned},
        {"createdAt", note.createdAt},
        {"updatedAt", note.updatedAt},
    };
}

json todoJson(const TodoItem& todo) {
    return {
        {"id", todo.id},
        {"title", todo.title},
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
        note.pinned = params.value("pinned", false);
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
        todo.dueAt = params.value("dueAt", std::int64_t{0});
        todo.remindBeforeMinutes = std::clamp(
            params.value("remindBeforeMinutes", 10), 0, kMaxRemindBeforeMinutes);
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

    mb.registerHostHandler("notes.checkRemindersNow", [](const json&) -> json {
        ReminderService::instance().checkNow();
        return {{"success", true}, {"state", snapshotJson()}};
    });
}

}  // namespace tools3000::notes
