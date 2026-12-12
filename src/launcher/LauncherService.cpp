#include "launcher/LauncherService.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/ipc/MessageBridge.h"
#include "core/utils/WinUtils.h"
#include "search/InstalledAppIndex.h"
#include "search/SystemCommandCatalog.h"
#include "ui/LauncherWindow.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <string>

namespace tools3000::launcher {
namespace {

using tools3000::core::json;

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
