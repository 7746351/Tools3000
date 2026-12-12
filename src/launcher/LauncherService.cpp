#include "launcher/LauncherService.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/ipc/MessageBridge.h"
#include "core/utils/WinUtils.h"
#include "search/InstalledAppIndex.h"
#include "search/SystemCommandCatalog.h"
#include "ui/LauncherWindow.h"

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
        result.push_back({{"name", item.value("name", path)}, {"path", path}});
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
            icon = tools3000::core::WinUtils::getFileTypeIconBase64(ext, false, wide);
        }
        items.push_back({{"name", item.value("name", path)}, {"path", path}, {"icon", icon}});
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
        const std::string path = params.value("path", "");
        if (path.empty()) {
            return {{"success", false}, {"error", "path is empty"}};
        }
        const std::wstring wide = tools3000::core::WinUtils::utf8ToWstring(path);
        const bool shellTarget = path.starts_with("shell:");
        if (!shellTarget && GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return {{"success", false}, {"error", "file not found"}};
        }
        json favorites = readFavorites();
        for (const auto& item : favorites) {
            if (item.value("path", "") == path) {
                return {{"success", true}, {"items", favoritesWithIcons()}};
            }
        }
        if (favorites.size() >= kFavoritesLimit) {
            return {{"success", false}, {"error", "favorites full"}};
        }
        std::string name = params.value("name", "");
        if (name.empty()) name = displayNameForPath(path);
        favorites.push_back({{"name", name}, {"path", path}});
        tools3000::core::ConfigManager::instance().set<json>(kFavoritesKey, favorites);
        return {{"success", true}, {"items", favoritesWithIcons()}};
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
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        std::string path;
        if (GetOpenFileNameW(&dialog)) {
            path = tools3000::core::WinUtils::wstringToUtf8(buffer);
        }
        if (path.empty()) {
            return {{"success", false}, {"cancelled", true}};
        }
        // 文件对话框会让启动器失焦收起，选完后重新前置，继续添加
        tools3000::core::MainThreadDispatcher::instance().post([]() {
            if (!tools3000::ui::LauncherWindow::instance().isVisible()) {
                tools3000::ui::LauncherWindow::instance().show(GetModuleHandleW(nullptr));
            }
        });
        return {{"success", true}, {"path", path}, {"name", displayNameForPath(path)}};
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
