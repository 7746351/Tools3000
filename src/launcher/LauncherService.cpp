#include "launcher/LauncherService.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/ipc/MessageBridge.h"
#include "core/utils/WinUtils.h"
#include "search/InstalledAppIndex.h"
#include "search/SystemCommandCatalog.h"
#include "ui/LauncherWindow.h"
#include "ui/SlintLauncherWindow.h"

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string>

namespace tools3000::launcher {
namespace {

using tools3000::core::json;

constexpr const char* kFavoritesKey = "/launcher/favorites";
constexpr size_t kFavoritesLimit = 24;

bool isHttpUrl(const std::string& value) {
    return value.starts_with("http://") || value.starts_with("https://") ||
           value.starts_with("HTTP://") || value.starts_with("HTTPS://");
}

bool isCommandUri(const std::string& value) {
    return value.size() >= 6 &&
           (value[0] == 'c' || value[0] == 'C') &&
           (value[1] == 'm' || value[1] == 'M') &&
           (value[2] == 'd' || value[2] == 'D') &&
           value[3] == ':' && value[4] == '/' && value[5] == '/';
}

void hideLauncherAsync() {
    tools3000::core::MainThreadDispatcher::instance().post([]() {
        tools3000::ui::SlintLauncherWindow::instance().hide();
        tools3000::ui::LauncherWindow::instance().hide();
    });
}

json readFavorites() {
    const auto value = tools3000::core::ConfigManager::instance().get<json>(
        kFavoritesKey, json::array());
    json result = json::array();
    if (!value.is_array()) return result;
    for (const auto& item : value) {
        if (!item.is_object()) continue;
        const std::string path = item.value("path", "");
        if (path.empty()) continue;
        json normalized = {{"name", item.value("name", path)}, {"path", path}};
        // 图标在程序面板中的网格坐标（列/行），由前端拖拽后写回。
        for (const char* key : {"col", "row"}) {
            if (item.contains(key) && item[key].is_number_integer()) {
                const int coordinate = item[key].get<int>();
                if (coordinate >= 0 && coordinate <= 10000) normalized[key] = coordinate;
            }
        }
        result.push_back(std::move(normalized));
    }
    return result;
}

std::string displayNameForPath(const std::string& path) {
    const std::wstring wide = tools3000::core::WinUtils::utf8ToWstring(path);
    std::filesystem::path parsed(wide);
    std::wstring name = parsed.stem().wstring();
    if (name.empty()) name = parsed.filename().wstring();
    return tools3000::core::WinUtils::wstringToUtf8(name);
}

json favoritesWithIcons() {
    json items = json::array();
    for (const auto& item : readFavorites()) {
        const std::string path = item.value("path", "");
        const std::wstring wide = tools3000::core::WinUtils::utf8ToWstring(path);
        std::string icon;
        if (GetFileAttributesW(wide.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::wstring ext = std::filesystem::path(wide).extension().wstring();
            icon = tools3000::core::WinUtils::getFileTypeIconBase64(ext, false, wide, 256);
        }
        items.push_back({
            {"name", item.value("name", path)},
            {"path", path},
            {"icon", icon},
            {"col", item.value("col", -1)},
            {"row", item.value("row", -1)},
        });
    }
    return items;
}

}  // namespace

void registerLauncherIpc() {
    auto& bridge = tools3000::core::MessageBridge::instance();

    bridge.registerHostHandler("launcher.search", [](const json& params) -> json {
        const std::string query = params.value("query", "");
        const int limit = std::clamp(params.value("limit", 12), 1, 30);
        const bool preferChinese = params.value("preferChinese", true);
        const bool allowEmpty = query.empty();

        json apps = tools3000::search::InstalledAppIndex::instance().searchLocalApps(
            query, static_cast<size_t>(limit), allowEmpty);
        json commands = tools3000::search::SystemCommandCatalog::searchCommandsToJson(
            query, 6, allowEmpty, preferChinese, false);

        return {{"success", true}, {"apps", apps}, {"commands", commands}};
    });

    bridge.registerHostHandler("launcher.getFavorites", [](const json&) -> json {
        return {{"success", true}, {"items", favoritesWithIcons()}};
    });

    bridge.registerHostHandler("launcher.addFavorite", [](const json& params) -> json {
        const bool batch = params.contains("paths") && params["paths"].is_array();
        json favorites = readFavorites();
        bool changed = false;
        int added = 0;
        int failed = 0;

        // 返回 true 表示该路径已在收藏中（批量添加时按去重成功处理）。
        auto containsPath = [&favorites](const std::string& path) {
            return std::any_of(favorites.begin(), favorites.end(), [&path](const json& item) {
                return item.value("path", "") == path;
            });
        };

        auto appendOne = [&](const std::string& path, std::string name, int col, int row,
                             std::string& error) -> bool {
            if (path.empty()) {
                error = "path is empty";
                return false;
            }
            if (containsPath(path)) return true;
            const std::wstring wide = tools3000::core::WinUtils::utf8ToWstring(path);
            const bool shellTarget = path.starts_with("shell:");
            if (!shellTarget && GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
                error = "file not found";
                return false;
            }
            if (favorites.size() >= kFavoritesLimit) {
                error = "favorites full";
                return false;
            }
            if (name.empty()) name = displayNameForPath(path);
            json item = {{"name", name}, {"path", path}};
            if (col >= 0 && row >= 0) {
                item["col"] = col;
                item["row"] = row;
            }
            favorites.push_back(std::move(item));
            changed = true;
            ++added;
            return true;
        };

        if (batch) {
            for (const auto& entry : params["paths"]) {
                std::string path;
                std::string name;
                int col = -1;
                int row = -1;
                if (entry.is_string()) {
                    path = entry.get<std::string>();
                } else if (entry.is_object()) {
                    path = entry.value("path", "");
                    name = entry.value("name", "");
                    col = entry.value("col", -1);
                    row = entry.value("row", -1);
                } else {
                    continue;
                }
                std::string ignoredError;
                if (!appendOne(path, name, col, row, ignoredError)) ++failed;
            }
            if (changed) {
                tools3000::core::ConfigManager::instance().set<json>(kFavoritesKey, favorites);
            }
            return {{"success", failed == 0}, {"added", added}, {"failed", failed},
                    {"items", favoritesWithIcons()}};
        }

        const std::string path = params.value("path", "");
        const std::string name = params.value("name", "");
        const int col = params.value("col", -1);
        const int row = params.value("row", -1);
        std::string error;
        if (!appendOne(path, name, col, row, error)) {
            return {{"success", false}, {"error", error}};
        }
        if (changed) {
            tools3000::core::ConfigManager::instance().set<json>(kFavoritesKey, favorites);
        }
        return {{"success", true}, {"items", favoritesWithIcons()}};
    });

    bridge.registerHostHandler("launcher.saveLayout", [](const json& params) -> json {
        const json entries = params.value("items", json::array());
        if (!entries.is_array()) {
            return {{"success", false}, {"error", "items is required"}};
        }
        json favorites = readFavorites();
        for (const auto& entry : entries) {
            if (!entry.is_object()) continue;
            const std::string path = entry.value("path", "");
            const int col = entry.value("col", -1);
            const int row = entry.value("row", -1);
            if (path.empty() || col < 0 || row < 0) continue;
            for (auto& item : favorites) {
                if (item.value("path", "") != path) continue;
                item["col"] = col;
                item["row"] = row;
                break;
            }
        }
        tools3000::core::ConfigManager::instance().set<json>(kFavoritesKey, favorites);
        return {{"success", true}};
    });

    bridge.registerHostHandler("launcher.removeFavorite", [](const json& params) -> json {
        const std::string path = params.value("path", "");
        json favorites = readFavorites();
        json kept = json::array();
        for (const auto& item : favorites) {
            if (item.value("path", "") != path) kept.push_back(item);
        }
        tools3000::core::ConfigManager::instance().set<json>(kFavoritesKey, kept);
        return {{"success", true}, {"items", favoritesWithIcons()}};
    });

    bridge.registerHostHandler("launcher.pickFavorite", [](const json&) -> json {
        wchar_t buffer[32768] = {};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetForegroundWindow();
        dialog.lpstrFile = buffer;
        dialog.nMaxFile = static_cast<DWORD>(std::size(buffer));
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER |
                       OFN_ALLOWMULTISELECT;
        json paths = json::array();
        if (GetOpenFileNameW(&dialog)) {
            // 多选时缓冲区为「目录\0文件名1\0文件名2\0\0」，单选时首项即完整路径。
            const wchar_t* cursor = buffer;
            const std::wstring first = cursor;
            cursor += first.size() + 1;
            if (*cursor == L'\0') {
                paths.push_back(tools3000::core::WinUtils::wstringToUtf8(first));
            } else {
                const std::filesystem::path directory(first);
                while (*cursor != L'\0') {
                    const std::wstring fileName = cursor;
                    paths.push_back(tools3000::core::WinUtils::wstringToUtf8(
                        (directory / fileName).wstring()));
                    cursor += fileName.size() + 1;
                }
            }
        }
        if (paths.empty()) {
            return {{"success", false}, {"cancelled", true}};
        }
        // 文件对话框会让启动器失焦收起，选完后重新前置，继续添加
        tools3000::core::MainThreadDispatcher::instance().post([]() {
            if (tools3000::ui::SlintLauncherWindow::instance().isVisible()) {
                tools3000::ui::SlintLauncherWindow::instance().focus();
                return;
            }
            if (!tools3000::ui::LauncherWindow::instance().isVisible()) {
                tools3000::ui::LauncherWindow::instance().show(GetModuleHandleW(nullptr));
            }
        });
        const std::string firstPath = paths.front().get<std::string>();
        return {{"success", true}, {"path", firstPath}, {"paths", paths},
                {"name", displayNameForPath(firstPath)}};
    });

    bridge.registerHostHandler("launcher.open", [](const json& params) -> json {
        const std::string path = params.value("path", "");
        const std::string resultType = params.value("resultType", "");
        std::string commandId = params.value("commandId", "");
        const bool asAdmin = params.value("asAdmin", false);
        if (path.empty() && commandId.empty()) {
            return {{"success", false}, {"error", "path is empty"}};
        }

        if (resultType == "command" || isCommandUri(path)) {
            if (commandId.empty()) {
                commandId = tools3000::search::SystemCommandCatalog::extractCommandIdFromUri(path);
            }
            const bool ok = tools3000::search::SystemCommandCatalog::executeWhitelistedCommand(
                commandId, asAdmin);
            hideLauncherAsync();
            return {{"success", ok}};
        }

        const std::wstring wide = tools3000::core::WinUtils::utf8ToWstring(path);
        bool ok = false;
        if (isHttpUrl(path)) {
            ok = tools3000::core::WinUtils::openUrl(wide);
        } else if (path.starts_with("shell:")) {
            ok = tools3000::core::WinUtils::openProgram(wide);
        } else {
            ok = tools3000::core::WinUtils::openFile(wide);
        }
        hideLauncherAsync();
        return {{"success", ok}};
    });

    bridge.registerHostHandler("launcher.openUrl", [](const json& params) -> json {
        const std::string url = params.value("url", "");
        if (!isHttpUrl(url)) {
            return {{"success", false}, {"error", "unsupported url"}};
        }
        const bool ok = tools3000::core::WinUtils::openUrl(
            tools3000::core::WinUtils::utf8ToWstring(url));
        hideLauncherAsync();
        return {{"success", ok}};
    });

    bridge.registerHostHandler("launcher.hide", [](const json&) -> json {
        hideLauncherAsync();
        return {{"success", true}};
    });

    bridge.registerHostHandler("launcher.getShortcut", [](const json&) -> json {
        const std::string value = tools3000::core::ConfigManager::instance().get<std::string>(
            "/hotkeys/Open Launcher", "Alt+Space");
        return {{"success", true}, {"shortcut", value}};
    });
}

}  // namespace tools3000::launcher
