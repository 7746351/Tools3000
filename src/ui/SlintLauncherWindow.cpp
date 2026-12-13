#include "ui/SlintLauncherWindow.h"

#include "core/events/MainThreadDispatcher.h"
#include "core/i18n/UiI18n.h"
#include "core/ipc/MessageBridge.h"
#include "core/logger/Logger.h"
#include "core/utils/DpiUtils.h"
#include "core/utils/ThemeUtils.h"
#include "core/utils/WinUtils.h"
#include "ui/LauncherWindow.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace tools3000::ui {
namespace {

using tools3000::core::json;

constexpr const wchar_t* kLauncherUiDllName = L"Tools3000_LauncherUi.dll";
constexpr int kBaseWidthDip = 760;
constexpr int kBaseHeightDip = 470;
constexpr int kVerticalOffsetRatio = 5;

json callBridge(const std::string& method, const json& params) {
    const json request = {{"id", 9001}, {"method", method}, {"params", params}};
    const std::string response =
        tools3000::core::MessageBridge::instance().handleMessage(request.dump());
    auto parsed = json::parse(response, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object() || parsed.contains("error")) {
        return json::object();
    }
    return parsed.value("result", json::object());
}

}  // namespace

SlintLauncherWindow& SlintLauncherWindow::instance() {
    static SlintLauncherWindow window;
    return window;
}

SlintLauncherWindow::~SlintLauncherWindow() {
    destroy();
}

std::filesystem::path SlintLauncherWindow::resolveDllPath() {
    const auto exeDir = tools3000::core::WinUtils::getExeDirectory();
    std::error_code ec;

    const auto besideExe = exeDir / kLauncherUiDllName;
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
        const auto release = cursor / L"src" / L"launcher_ui" / L"target" / kTargetTriple /
                             L"release" / kLauncherUiDllName;
        if (std::filesystem::is_regular_file(release, ec)) {
            return release;
        }
        const auto debug = cursor / L"src" / L"launcher_ui" / L"target" / kTargetTriple /
                           L"debug" / kLauncherUiDllName;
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

bool SlintLauncherWindow::isDllAvailable() {
    return !resolveDllPath().empty();
}

bool SlintLauncherWindow::ensureLoaded() {
    if (m_initialized && m_api.isLoaded()) {
        return true;
    }
    const auto dllPath = resolveDllPath();
    if (dllPath.empty()) {
        LOG_WARN("SlintLauncherWindow: {} not found", "Tools3000_LauncherUi.dll");
        return false;
    }
    if (!m_api.load(dllPath.c_str())) {
        LOG_ERROR("SlintLauncherWindow: LoadLibraryW failed for {}",
                  tools3000::core::WinUtils::wstringToUtf8(dllPath.wstring()));
        return false;
    }
    const std::string appDir = tools3000::core::WinUtils::wstringToUtf8(
        tools3000::core::WinUtils::getExeDirectory().wstring());
    if (m_api.init(appDir.c_str(), &SlintLauncherWindow::onActionTrampoline, this) != 1) {
        LOG_ERROR("SlintLauncherWindow: t3k_launcher_ui_init failed");
        m_api.unload();
        return false;
    }
    m_initialized = true;
    return true;
}

void SlintLauncherWindow::onActionTrampoline(void* userData, const char* actionJsonUtf8) {
    auto* self = static_cast<SlintLauncherWindow*>(userData);
    if (!self || !actionJsonUtf8) {
        return;
    }
    const std::string action(actionJsonUtf8);
    auto& dispatcher = tools3000::core::MainThreadDispatcher::instance();
    dispatcher.post([self, action]() { self->handleActionOnMainThread(action); });
}

void SlintLauncherWindow::show(HINSTANCE hInstance) {
    if (!ensureLoaded()) {
        // DLL 不可用时无缝回退 WebView2 版，绝不出现“按热键无任何反应”
        LauncherWindow::instance().show(hInstance);
        return;
    }

    const HMONITOR monitor = tools3000::core::dpi::activeMonitor();
    const RECT workArea = tools3000::core::dpi::workArea(monitor);
    const float scale = tools3000::core::dpi::scaleForDpi(
        tools3000::core::dpi::effectiveDpiForMonitor(monitor));
    const int width = std::min(tools3000::core::dpi::scaleMetric(kBaseWidthDip, scale),
                               static_cast<int>(workArea.right - workArea.left));
    const int height = std::min(tools3000::core::dpi::scaleMetric(kBaseHeightDip, scale),
                                static_cast<int>(workArea.bottom - workArea.top));
    const int x = workArea.left + (workArea.right - workArea.left - width) / 2;
    const int y = workArea.top + (workArea.bottom - workArea.top) / kVerticalOffsetRatio;

    m_language = tools3000::core::UiI18n::getEffectiveLanguageTag();

    json favorites = json::array();
    const json favoriteResult = callBridge("launcher.getFavorites", json::object());
    if (favoriteResult.contains("items") && favoriteResult["items"].is_array()) {
        favorites = favoriteResult["items"];
    }

    const auto accent = tools3000::core::NativeThemePalette::getEffectiveAccentColorRGB();
    char accentHex[16] = "#3b82f6";
    std::snprintf(accentHex, sizeof(accentHex), "#%02x%02x%02x",
                  static_cast<int>(std::clamp(accent.r, 0.0f, 1.0f) * 255.0f + 0.5f),
                  static_cast<int>(std::clamp(accent.g, 0.0f, 1.0f) * 255.0f + 0.5f),
                  static_cast<int>(std::clamp(accent.b, 0.0f, 1.0f) * 255.0f + 0.5f));

    const json payload = {
        {"rect", {{"left", x}, {"top", y}, {"right", x + width}, {"bottom", y + height}}},
        {"dpi", scale * 96.0},
        {"dark", tools3000::core::NativeThemePalette::isEffectiveDarkMode()},
        {"accent", accentHex},
        {"lang", m_language},
        {"shortcut", resolveShortcut()},
        {"widthDip", static_cast<double>(width) / (scale > 0.0f ? scale : 1.0f)},
        {"heightDip", static_cast<double>(height) / (scale > 0.0f ? scale : 1.0f)},
        {"favorites", favorites},
    };

    if (m_api.show(payload.dump().c_str()) != 1) {
        LOG_WARN("SlintLauncherWindow: show failed, fallback to WebView2 launcher");
        LauncherWindow::instance().show(hInstance);
        return;
    }
    m_visible.store(true, std::memory_order_release);
}

void SlintLauncherWindow::hide() {
    m_visible.store(false, std::memory_order_release);
    if (m_api.isLoaded()) {
        m_api.hide();
    }
}

void SlintLauncherWindow::focus() {
    if (m_api.isLoaded()) {
        m_api.focus();
    }
}

bool SlintLauncherWindow::isVisible() const noexcept {
    return m_visible.load(std::memory_order_acquire);
}

void SlintLauncherWindow::toggle(HINSTANCE hInstance) {
    if (isVisible()) {
        hide();
        return;
    }
    show(hInstance);
}

void SlintLauncherWindow::destroy() {
    m_visible.store(false, std::memory_order_release);
    if (m_api.isLoaded()) {
        m_api.unload();
    }
    m_initialized = false;
}

std::string SlintLauncherWindow::resolveShortcut() const {
    const json result = callBridge("launcher.getShortcut", json::object());
    return result.value("shortcut", "Alt+Space");
}

void SlintLauncherWindow::pushFavorites() {
    if (!m_api.isLoaded()) {
        return;
    }
    json items = json::array();
    const json result = callBridge("launcher.getFavorites", json::object());
    if (result.contains("items") && result["items"].is_array()) {
        items = result["items"];
    }
    const json payload = {{"items", items}};
    m_api.setFavorites(payload.dump().c_str());
}

void SlintLauncherWindow::pushSearchResults(const std::string& query) {
    if (!m_api.isLoaded()) {
        return;
    }
    const bool preferChinese = m_language.rfind("zh", 0) == 0;
    const json params = {
        {"query", query},
        {"limit", 8},
        {"preferChinese", preferChinese},
    };
    const json result = callBridge("launcher.search", params);
    json apps = json::array();
    json commands = json::array();
    if (result.contains("apps") && result["apps"].is_array()) {
        apps = result["apps"];
    }
    if (result.contains("commands") && result["commands"].is_array()) {
        commands = result["commands"];
    }
    const json payload = {{"query", query}, {"apps", apps}, {"commands", commands}};
    m_api.setResults(payload.dump().c_str());
}

void SlintLauncherWindow::pickAndAdd() {
    if (!m_api.isLoaded()) {
        return;
    }
    m_pickInProgress = true;
    const json picked = callBridge("launcher.pickFavorite", json::object());
    m_pickInProgress = false;
    m_suppressBlurUntil = GetTickCount64() + 600;

    if (!picked.value("success", false)) {
        if (m_api.isLoaded()) {
            if (isVisible()) {
                m_api.focus();
            } else {
                show(GetModuleHandleW(nullptr));
            }
        }
        return;
    }

    json paths = json::array();
    if (picked.contains("paths") && picked["paths"].is_array()) {
        paths = picked["paths"];
    } else if (picked.contains("path") && picked["path"].is_string()) {
        paths.push_back(picked["path"]);
    }
    if (!paths.empty()) {
        callBridge("launcher.addFavorite", {{"paths", paths}});
        pushFavorites();
    }
    if (m_api.isLoaded()) {
        if (isVisible()) {
            m_api.focus();
        } else {
            show(GetModuleHandleW(nullptr));
        }
    }
}

void SlintLauncherWindow::handleActionOnMainThread(const std::string& actionJson) {
    auto action = json::parse(actionJson, nullptr, false);
    if (action.is_discarded() || !action.is_object()) {
        return;
    }
    const std::string kind = action.value("action", "");

    if (kind == "hide") {
        hide();
        return;
    }
    if (kind == "blur") {
        // 文件选择对话框会主动夺焦：选完的短时间内忽略失焦收起，避免选完即消失
        if (m_pickInProgress || GetTickCount64() < m_suppressBlurUntil) {
            return;
        }
        hide();
        return;
    }
    if (kind == "open") {
        const json params = {
            {"path", action.value("path", "")},
            {"resultType", action.value("resultType", "app")},
            {"commandId", action.value("commandId", "")},
        };
        callBridge("launcher.open", params);
        hide();
        return;
    }
    if (kind == "open_url") {
        callBridge("launcher.openUrl", {{"url", action.value("url", "")}});
        hide();
        return;
    }
    if (kind == "copy") {
        const std::string text = action.value("text", "");
        if (!text.empty()) {
            tools3000::core::WinUtils::copyToClipboard(
                tools3000::core::WinUtils::utf8ToWstring(text), nullptr);
        }
        hide();
        return;
    }
    if (kind == "pick") {
        pickAndAdd();
        return;
    }
    if (kind == "remove") {
        callBridge("launcher.removeFavorite", {{"path", action.value("path", "")}});
        pushFavorites();
        return;
    }
    if (kind == "layout") {
        callBridge("launcher.saveLayout",
                   {{"items", action.value("items", json::array())}});
        return;
    }
    if (kind == "add") {
        callBridge("launcher.addFavorite",
                   {{"paths", action.value("items", json::array())}});
        pushFavorites();
        return;
    }
    if (kind == "search") {
        pushSearchResults(action.value("query", ""));
        return;
    }
    LOG_DEBUG("SlintLauncherWindow: unknown action {}", kind);
}

}  // namespace tools3000::ui
