#include "ui/SlintNotesHost.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/i18n/UiI18n.h"
#include "core/logger/Logger.h"
#include "core/utils/DpiUtils.h"
#include "core/utils/WinUtils.h"
#include "notes/NotesStore.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

namespace tools3000::ui {
namespace {

using nlohmann::json;
using tools3000::notes::NoteItem;
using tools3000::notes::NotesSettings;
using tools3000::notes::NotesStore;
using tools3000::notes::TodoItem;

constexpr const wchar_t* kNotesUiDllName = L"Tools3000_NotesUi.dll";
constexpr const char* kThemeConfigKey = "/notes/theme";
constexpr const char* kShowLinesConfigKey = "/notes/showLines";
constexpr const char* kEntryTopConfigKey = "/notes/entryTop";
constexpr std::size_t kMaxTitleLength = 512;
constexpr std::size_t kMaxContentLength = 1024 * 1024;
constexpr int kNoteWidthDip = 300;
constexpr int kNoteHeightDip = 360;

std::string clampText(const std::string& value, std::size_t limit) {
    if (value.size() <= limit) return value;
    std::string truncated = value.substr(0, limit);
    while (!truncated.empty() && (static_cast<unsigned char>(truncated.back()) & 0xC0) == 0x80) {
        truncated.pop_back();
    }
    return truncated;
}

json noteToPayload(const NoteItem& note) {
    return {
        {"id", note.id},
        {"title", note.title},
        {"content", note.content},
        {"tags", note.tags},
        {"favorite", note.favorite},
        {"archived", note.archived},
        {"deletedAt", note.deletedAt},
        {"docked", note.docked},
        {"dockSide", note.dockSide},
        {"dockSlot", note.dockSlot},
        {"collapsed", note.collapsed},
        {"x", note.x},
        {"y", note.y},
        {"width", note.width},
        {"height", note.height},
        {"createdAt", note.createdAt},
        {"updatedAt", note.updatedAt},
    };
}

json todoToPayload(const TodoItem& todo) {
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
    };
}

}  // namespace

SlintNotesHost& SlintNotesHost::instance() {
    static SlintNotesHost host;
    return host;
}

std::filesystem::path SlintNotesHost::resolveDllPath() {
    const auto exeDir = tools3000::core::WinUtils::getExeDirectory();
    std::error_code ec;

    const auto besideExe = exeDir / kNotesUiDllName;
    if (std::filesystem::is_regular_file(besideExe, ec)) {
        return besideExe;
    }

#if defined(_M_ARM64)
    constexpr const wchar_t* kTargetTriple = L"aarch64-pc-windows-msvc";
#else
    constexpr const wchar_t* kTargetTriple = L"x86_64-pc-windows-msvc";
#endif
    std::filesystem::path cursor = exeDir;
    for (int depth = 0; depth < 5; ++depth) {
        const auto release = cursor / L"src" / L"notes_ui" / L"target" / kTargetTriple /
                             L"release" / kNotesUiDllName;
        if (std::filesystem::is_regular_file(release, ec)) {
            return release;
        }
        const auto debug = cursor / L"src" / L"notes_ui" / L"target" / kTargetTriple /
                           L"debug" / kNotesUiDllName;
        if (std::filesystem::is_regular_file(debug, ec)) {
            return debug;
        }
        if (!cursor.has_parent_path() || cursor.parent_path() == cursor) {
            break;
        }
        cursor = cursor.parent_path();
    }
    return {};
}

bool SlintNotesHost::isDllAvailable() {
    return !resolveDllPath().empty();
}

bool SlintNotesHost::ensureLoaded() {
    if (m_initialized && m_api.isLoaded()) {
        return true;
    }
    const auto dllPath = resolveDllPath();
    if (dllPath.empty()) {
        LOG_WARN("SlintNotesHost: {} not found", "Tools3000_NotesUi.dll");
        return false;
    }
    if (!m_api.load(dllPath.c_str())) {
        LOG_ERROR("SlintNotesHost: LoadLibraryW failed for {}",
                  tools3000::core::WinUtils::wstringToUtf8(dllPath.wstring()));
        return false;
    }
    const std::string appDir = tools3000::core::WinUtils::wstringToUtf8(
        tools3000::core::WinUtils::getExeDirectory().wstring());
    if (m_api.init(appDir.c_str(), &SlintNotesHost::onActionTrampoline, this) != 1) {
        LOG_ERROR("SlintNotesHost: t3k_notes_ui_init failed");
        m_api.unload();
        return false;
    }
    m_initialized = true;
    return true;
}

void SlintNotesHost::onActionTrampoline(void* userData, const char* actionJsonUtf8) {
    auto* self = static_cast<SlintNotesHost*>(userData);
    if (!self || !actionJsonUtf8) {
        return;
    }
    const std::string action(actionJsonUtf8);
    tools3000::core::MainThreadDispatcher::instance().post(
        [self, action]() { self->handleActionOnMainThread(action); });
}

bool SlintNotesHost::show(HINSTANCE /*hInstance*/) {
    if (!ensureLoaded()) {
        return false;
    }
    m_visible.store(true, std::memory_order_release);
    pushState(true);
    return true;
}

void SlintNotesHost::hide() {
    m_visible.store(false, std::memory_order_release);
    if (m_api.isLoaded()) {
        m_api.setPanelVisible(0);
    }
}

void SlintNotesHost::toggle() {
    if (!ensureLoaded()) {
        return;
    }
    // 首次 toggle 前必须先把 EntryUi + NotesStore 状态推到 Slint 侧，
    // 否则 Rust runtime 里 entryVisible=false 时 EntryUi 不会被创建，
    // 用户会看到"面板出来了但边缘胶囊永远不见"的 SideNote 形态破相。
    static std::atomic<bool> s_seeded{false};
    if (!s_seeded.exchange(true)) {
        pushState(true);  // entry 常驻 + 按当前 m_visible 决定 panel 是否显示
    }
    const int visible = m_api.togglePanel();
    m_visible.store(visible != 0, std::memory_order_release);
}

void SlintNotesHost::destroy() {
    m_visible.store(false, std::memory_order_release);
    if (m_api.isLoaded()) {
        // 只通知 Slint 线程退出，不 FreeLibrary：避免事件循环线程仍在收尾时卸载代码
        m_api.shutdown();
    }
    m_initialized = false;
}

std::string SlintNotesHost::buildStateJson(bool entryVisible) const {
    auto& store = NotesStore::instance();
    auto& config = tools3000::core::ConfigManager::instance();

    json notes = json::array();
    for (const auto& note : store.notes()) {
        notes.push_back(noteToPayload(note));
    }
    json todos = json::array();
    for (const auto& todo : store.todos()) {
        todos.push_back(todoToPayload(todo));
    }

    const NotesSettings settings = store.settings();
    const HMONITOR monitor = tools3000::core::dpi::activeMonitor();
    const float scale = tools3000::core::dpi::scaleForDpi(
        tools3000::core::dpi::effectiveDpiForMonitor(monitor));

    const json payload = {
        {"lang", tools3000::core::UiI18n::getEffectiveLanguageTag()},
        {"theme", config.get<std::string>(kThemeConfigKey, "graphite")},
        {"scale", static_cast<double>(scale > 0.2f ? scale : 1.0f)},
        {"entryVisible", entryVisible},
        {"panelVisible", m_visible.load(std::memory_order_acquire)},
        {"entryTop", config.get<int>(kEntryTopConfigKey, -1)},
        {"tab", 0},
        {"settings",
         {
             {"remindersEnabled", settings.remindersEnabled},
             {"defaultRemindBeforeMinutes", settings.defaultRemindBeforeMinutes},
             {"showLines", config.get<bool>(kShowLinesConfigKey, true)},
         }},
        {"notes", notes},
        {"todos", todos},
    };
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

void SlintNotesHost::pushState(bool entryVisible) {
    if (!m_api.isLoaded()) {
        return;
    }
    const std::string payload = buildStateJson(entryVisible);
    if (m_api.applyState(payload.c_str()) != 1) {
        LOG_WARN("SlintNotesHost: apply_state rejected ({} bytes)", payload.size());
    }
}

void SlintNotesHost::handleActionOnMainThread(const std::string& actionJson) {
    auto parsed = json::parse(actionJson, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        LOG_WARN("SlintNotesHost: invalid action payload");
        return;
    }
    const std::string action = parsed.value("action", std::string{});
    auto& store = NotesStore::instance();
    auto& config = tools3000::core::ConfigManager::instance();

    if (action == "panel_visibility") {
        m_visible.store(parsed.value("visible", false), std::memory_order_release);
        return;
    }
    if (action == "entry_moved") {
        config.set<int>(kEntryTopConfigKey, parsed.value("top", -1));
        return;
    }
    if (action == "set_theme") {
        const std::string theme = parsed.value("theme", std::string{"graphite"});
        if (theme == "graphite" || theme == "cloud" || theme == "rain" || theme == "amber") {
            config.set<std::string>(kThemeConfigKey, theme);
        }
        return;
    }
    if (action == "set_setting") {
        if (parsed.contains("showLines") && parsed["showLines"].is_boolean()) {
            config.set<bool>(kShowLinesConfigKey, parsed["showLines"].get<bool>());
        }
        NotesSettings settings = store.settings();
        bool changed = false;
        if (parsed.contains("remindersEnabled") && parsed["remindersEnabled"].is_boolean()) {
            settings.remindersEnabled = parsed["remindersEnabled"].get<bool>();
            changed = true;
        }
        if (parsed.contains("defaultRemindBeforeMinutes") &&
            parsed["defaultRemindBeforeMinutes"].is_number_integer()) {
            settings.defaultRemindBeforeMinutes =
                parsed["defaultRemindBeforeMinutes"].get<int>();
            changed = true;
        }
        if (changed) {
            store.updateSettings(settings);
        }
        return;
    }
    if (action == "create_note") {
        const HMONITOR monitor = tools3000::core::dpi::activeMonitor();
        const RECT work = tools3000::core::dpi::workArea(monitor);
        const float scale = tools3000::core::dpi::scaleForDpi(
            tools3000::core::dpi::effectiveDpiForMonitor(monitor));
        const int width = tools3000::core::dpi::scaleMetric(kNoteWidthDip, scale);
        const int height = tools3000::core::dpi::scaleMetric(kNoteHeightDip, scale);
        const int offset = static_cast<int>(store.notes().size() % 6) *
                           tools3000::core::dpi::scaleMetric(24, scale);
        NoteItem note;
        note.width = width;
        note.height = height;
        note.x = static_cast<int>(work.right) - width - tools3000::core::dpi::scaleMetric(360, scale);
        note.y = static_cast<int>(work.top) + tools3000::core::dpi::scaleMetric(120, scale) + offset;
        store.upsertNote(note);
        pushState(m_visible.load(std::memory_order_acquire));
        return;
    }
    if (action == "update_note") {
        const std::string id = parsed.value("id", std::string{});
        if (id.empty()) return;
        const auto notes = store.notes();
        const auto it = std::find_if(notes.begin(), notes.end(),
                                     [&](const NoteItem& note) { return note.id == id; });
        if (it == notes.end()) return;
        NoteItem note = *it;
        note.title = clampText(parsed.value("title", note.title), kMaxTitleLength);
        note.content = clampText(parsed.value("content", note.content), kMaxContentLength);
        store.upsertNote(note);
        return;
    }
    if (action == "delete_note") {
        const std::string id = parsed.value("id", std::string{});
        if (id.empty()) return;
        store.setNoteFlags(id, std::nullopt, std::nullopt, NotesStore::nowSeconds());
        pushState(m_visible.load(std::memory_order_acquire));
        return;
    }
    if (action == "toggle_favorite") {
        const std::string id = parsed.value("id", std::string{});
        if (id.empty()) return;
        store.setNoteFlags(id, parsed.value("favorite", false), std::nullopt, std::nullopt);
        return;
    }
    if (action == "note_layout") {
        const std::string id = parsed.value("id", std::string{});
        if (id.empty()) return;
        store.setNoteLayout(id,
                            parsed.value("x", -1),
                            parsed.value("y", -1),
                            parsed.value("w", 0),
                            parsed.value("h", 0),
                            parsed.value("docked", false),
                            parsed.value("dockSide", std::string{"right"}),
                            parsed.value("dockSlot", 0),
                            parsed.value("collapsed", false));
        return;
    }
    if (action == "add_todo") {
        TodoItem todo;
        todo.title = clampText(parsed.value("title", std::string{}), kMaxTitleLength);
        if (todo.title.empty()) return;
        todo.dueAt = parsed.value("dueAt", std::int64_t{0});
        todo.remindBeforeMinutes = std::clamp(
            parsed.value("remindBeforeMinutes", 10), 0, 7 * 24 * 60);
        todo.important = parsed.value("important", false);
        store.upsertTodo(todo);
        pushState(m_visible.load(std::memory_order_acquire));
        return;
    }
    if (action == "update_todo" || action == "set_todo_done") {
        const std::string id = parsed.value("id", std::string{});
        if (id.empty()) return;
        if (action == "set_todo_done") {
            store.setTodoDone(id, parsed.value("done", false));
            return;
        }
        const auto todos = store.todos();
        const auto it = std::find_if(todos.begin(), todos.end(),
                                     [&](const TodoItem& todo) { return todo.id == id; });
        if (it == todos.end()) return;
        TodoItem todo = *it;
        todo.title = clampText(parsed.value("title", todo.title), kMaxTitleLength);
        todo.dueAt = parsed.value("dueAt", todo.dueAt);
        todo.remindBeforeMinutes = std::clamp(
            parsed.value("remindBeforeMinutes", todo.remindBeforeMinutes), 0, 7 * 24 * 60);
        todo.important = parsed.value("important", todo.important);
        todo.done = parsed.value("done", todo.done);
        if (parsed.contains("tags") && parsed["tags"].is_array()) {
            todo.tags.clear();
            for (const auto& tag : parsed["tags"]) {
                if (tag.is_string()) todo.tags.push_back(tag.get<std::string>());
            }
        }
        store.upsertTodo(todo);
        return;
    }
    if (action == "delete_todo") {
        const std::string id = parsed.value("id", std::string{});
        if (id.empty()) return;
        store.deleteTodo(id);
        pushState(m_visible.load(std::memory_order_acquire));
        return;
    }
}

}  // namespace tools3000::ui
