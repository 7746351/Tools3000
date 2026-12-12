#include "ui/NotesWindow.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/i18n/UiI18n.h"
#include "core/ipc/MessageBridge.h"
#include "core/logger/Logger.h"
#include "core/utils/DpiUtils.h"
#include "core/utils/WinUtils.h"
#include "ui/KeyboardPipeline.h"
#include "ui/WebViewDpi.h"
#include "ui/WebViewSecurity.h"
#include "resource.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <wrl/event.h>
#include <WebView2.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

using namespace Microsoft::WRL;

namespace tools3000::ui {
namespace {

constexpr const wchar_t* kNotesWindowClass = L"Tools3000_NotesWindow";
constexpr int kBaseWidth = 900;
constexpr int kBaseHeight = 640;
constexpr int kBaseMinWidth = 620;
constexpr int kBaseMinHeight = 420;

// 桌面固定便签与屏幕边缘停靠
constexpr int kPinWidth = 380;
constexpr int kPinHeight = 560;
constexpr int kPinMinWidth = 280;
constexpr int kPinMinHeight = 240;
constexpr int kPinDragStrip = 40;
constexpr int kDockCollapsedWidth = 10;
constexpr int kDockExpandedWidth = 400;
constexpr UINT_PTR kDockTimerId = 0x4E54;
constexpr UINT kDockPollIntervalMs = 120;
constexpr int kDockCollapseTicks = 5;  // ≈600ms 悬停离开宽限期

constexpr const char* kDisplayModeConfigKey = "/notes/displayMode";
constexpr const char* kPinBoundsConfigKey = "/notes/pinBounds";

std::wstring resolveEntryUrl() {
    auto exeDir = tools3000::core::WinUtils::getExeDirectory();
    const auto indexPath = exeDir / L"ui" / L"index.html";
    std::error_code ec;
    if (std::filesystem::exists(indexPath, ec)) {
        return L"https://tools3000.local/index.html#/notes";
    }
#ifdef _DEBUG
    const auto devUrlPath = exeDir.parent_path().parent_path().parent_path() / L"ui" / L".dev-server-url";
    if (std::filesystem::exists(devUrlPath, ec)) {
        std::ifstream file(devUrlPath);
        std::string url;
        if (std::getline(file, url) && !url.empty()) {
            return tools3000::core::WinUtils::utf8ToWstring(url) + L"#/notes";
        }
    }
    return L"http://localhost:5173#/notes";
#else
    return L"https://tools3000.local/index.html#/notes";
#endif
}

}  // namespace

NotesWindow& NotesWindow::instance() {
    static NotesWindow window;
    return window;
}

bool NotesWindow::isVisible() const {
    return m_hwnd != nullptr && IsWindowVisible(m_hwnd);
}

LRESULT CALLBACK NotesWindow::windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    auto* self = reinterpret_cast<NotesWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_SIZE:
            if (self) self->updateBounds();
            return 0;
        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (self) self->updateBounds();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<LPMINMAXINFO>(lParam);
            const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            const float scale = tools3000::core::dpi::scaleForDpi(
                tools3000::core::dpi::effectiveDpiForMonitor(monitor));
            const bool pinned = self && self->m_mode == NotesDisplayMode::Pin;
            info->ptMinTrackSize.x = static_cast<LONG>(
                (pinned ? kPinMinWidth : kBaseMinWidth) * scale);
            info->ptMinTrackSize.y = static_cast<LONG>(
                (pinned ? kPinMinHeight : kBaseMinHeight) * scale);
            return 0;
        }
        case WM_NCHITTEST: {
            const LRESULT hit = DefWindowProcW(hwnd, msg, wParam, lParam);
            if (self && self->m_mode == NotesDisplayMode::Pin && hit == HTCLIENT) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &pt);
                const float scale = tools3000::core::dpi::scaleForWindow(hwnd);
                if (pt.y >= 0 && pt.y < tools3000::core::dpi::scaleMetric(kPinDragStrip, scale)) {
                    return HTCAPTION;
                }
            }
            return hit;
        }
        case WM_EXITSIZEMOVE:
            if (self) {
                if (self->m_mode == NotesDisplayMode::Pin) {
                    self->savePinBounds();
                } else if (self->m_mode == NotesDisplayMode::Windowed) {
                    self->saveWindowedBounds();
                }
            }
            return 0;
        case WM_TIMER:
            if (self && wParam == kDockTimerId) {
                self->pollDockHover();
                return 0;
            }
            break;
        case WM_CLOSE:
            if (self) self->hide();
            return 0;
        case WM_DESTROY:
            if (self) {
                KillTimer(hwnd, kDockTimerId);
                self->m_hwnd = nullptr;
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool NotesWindow::ensureWindow(HINSTANCE hInstance) {
    if (m_hwnd && IsWindow(m_hwnd)) {
        return true;
    }
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &NotesWindow::windowProc;
        wc.hInstance = hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kNotesWindowClass;
        wc.hIcon = static_cast<HICON>(LoadImageW(
            hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
            LR_DEFAULTCOLOR | LR_SHARED));
        if (!wc.hIcon) {
            wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
        }
        wc.hIconSm = static_cast<HICON>(LoadImageW(
            hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
            LR_DEFAULTCOLOR | LR_SHARED));
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            LOG_ERROR("NotesWindow: RegisterClassExW failed, err={}", GetLastError());
            return false;
        }
        classRegistered = true;
    }

    const HMONITOR monitor = tools3000::core::dpi::activeMonitor();
    const RECT workArea = tools3000::core::dpi::workArea(monitor);
    const float scale = tools3000::core::dpi::scaleForDpi(
        tools3000::core::dpi::effectiveDpiForMonitor(monitor));
    const int width = std::min(
        tools3000::core::dpi::scaleMetric(kBaseWidth, scale),
        static_cast<int>(workArea.right - workArea.left));
    const int height = std::min(
        tools3000::core::dpi::scaleMetric(kBaseHeight, scale),
        static_cast<int>(workArea.bottom - workArea.top));
    const int x = workArea.left + (workArea.right - workArea.left - width) / 2;
    const int y = workArea.top + (workArea.bottom - workArea.top - height) / 2;

    const std::wstring title = tools3000::core::trWCstr(L"随笔与待办", L"Notes & To-dos");
    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kNotesWindowClass,
        title.c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        x, y, width, height,
        nullptr, nullptr, hInstance, this);
    if (!m_hwnd) {
        LOG_ERROR("NotesWindow: CreateWindowExW failed, err={}", GetLastError());
        return false;
    }

    tools3000::core::WinUtils::setWindowAppUserModelId(m_hwnd, L"Yy1.Tools3000");
    const int radius = tools3000::core::dpi::scaleMetric(12, scale);
    tools3000::core::WinUtils::applyUniversalRoundedCorners(m_hwnd, width, height, radius);
    m_windowedBounds = RECT{x, y, x + width, y + height};
    m_hasWindowedBounds = true;
    return true;
}

void NotesWindow::show(HINSTANCE hInstance) {
    if (!ensureWindow(hInstance)) {
        return;
    }
    if (!m_webView) {
        initWebView();
    }
    // 记住用户上次选择的显示形态：桌面便签 / 边缘停靠 / 普通窗口
    const auto configured = parseDisplayMode(
        tools3000::core::ConfigManager::instance().get<std::string>(
            kDisplayModeConfigKey, "windowed"));
    if (configured != NotesDisplayMode::Windowed) {
        applyDisplayMode(configured, hInstance);
        return;
    }
    m_mode = NotesDisplayMode::Windowed;
    stopDockWatcher();
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_hwnd, SW_RESTORE);
    } else {
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
    }
    SetForegroundWindow(m_hwnd);
}

void NotesWindow::hide() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        if (m_mode == NotesDisplayMode::Dock) {
            stopDockWatcher();
        }
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void NotesWindow::destroy() {
    ++m_generation;
    unregisterEventPusher();
    m_webViewReady.store(false);
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDockTimerId);
    }
    if (m_controller) {
        m_controller->Close();
    }
    m_controller.Reset();
    m_webView.Reset();
    m_environment.Reset();
    m_envLease.reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_mode = NotesDisplayMode::Windowed;
    m_dockExpanded = false;
}

void NotesWindow::updateBounds() {
    if (!m_hwnd || !m_controller) {
        return;
    }
    RECT bounds{};
    GetClientRect(m_hwnd, &bounds);
    m_controller->put_Bounds(bounds);
    syncWebViewDpi(m_controller.Get(), m_hwnd);
}

void NotesWindow::registerEventPusher() {
    tools3000::core::MessageBridge::instance().registerEventPusher(
        "notes",
        [this](const std::string& eventName, const nlohmann::json& data) {
            tools3000::core::MainThreadDispatcher::instance().post([this, eventName, data]() {
                if (!m_webView || !m_webViewReady.load(std::memory_order_acquire)) {
                    return;
                }
                const nlohmann::json envelope = {
                    {"type", "event"}, {"event", eventName}, {"data", data}
                };
                const std::string payload = envelope.dump(-1, ' ', false,
                    nlohmann::json::error_handler_t::replace);
                const std::wstring wide = tools3000::core::WinUtils::utf8ToWstring(payload);
                m_webView->PostWebMessageAsString(wide.c_str());
            });
        });
}

void NotesWindow::unregisterEventPusher() {
    tools3000::core::MessageBridge::instance().unregisterEventPusher("notes");
}

void NotesWindow::initWebView() {
    if (!m_hwnd || m_webView) {
        return;
    }
    if (!WebViewEnvironmentManager::isRuntimeInstalled()) {
        LOG_ERROR("NotesWindow: WebView2 Runtime is missing on this machine");
        return;
    }

    const auto generation = ++m_generation;
    m_envLease = WebViewEnvironmentManager::instance().acquireSurfaceLease();
    m_surfaceLeaseHeld.store(true, std::memory_order_release);

    WebViewEnvironmentManager::instance().acquire(
        [this, generation](HRESULT result, ICoreWebView2Environment* env) {
            if (FAILED(result) || !env) {
                LOG_ERROR("NotesWindow: shared environment unavailable, hr=0x{:08X}",
                          static_cast<unsigned>(result));
                m_envLease.reset();
                m_surfaceLeaseHeld.store(false, std::memory_order_release);
                return;
            }
            if (generation != m_generation.load() || !m_hwnd || !IsWindow(m_hwnd)) {
                return;
            }
            m_environment = env;
            m_environment->CreateCoreWebView2Controller(
                m_hwnd,
                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [this, generation](HRESULT res, ICoreWebView2Controller* controller) -> HRESULT {
                        if (FAILED(res) || !controller) {
                            LOG_ERROR("NotesWindow: CreateCoreWebView2Controller failed, hr=0x{:08X}",
                                      static_cast<unsigned>(res));
                            m_envLease.reset();
                            m_surfaceLeaseHeld.store(false, std::memory_order_release);
                            return E_FAIL;
                        }
                        if (generation != m_generation.load() || !m_hwnd || !IsWindow(m_hwnd)) {
                            controller->Close();
                            return E_ABORT;
                        }
                        m_controller = controller;
                        if (FAILED(m_controller->get_CoreWebView2(&m_webView)) || !m_webView) {
                            LOG_ERROR("NotesWindow: get_CoreWebView2 failed");
                            return E_FAIL;
                        }
                        m_controller->put_IsVisible(TRUE);

                        ComPtr<ICoreWebView2Settings> settings;
                        if (SUCCEEDED(m_webView->get_Settings(&settings)) && settings) {
                            settings->put_IsScriptEnabled(TRUE);
                            settings->put_AreDefaultScriptDialogsEnabled(TRUE);
                            settings->put_IsWebMessageEnabled(TRUE);
                            settings->put_IsStatusBarEnabled(FALSE);
                            settings->put_AreDefaultContextMenusEnabled(FALSE);
                            settings->put_AreDevToolsEnabled(FALSE);
                            ComPtr<ICoreWebView2Settings3> settings3;
                            if (SUCCEEDED(settings.As(&settings3)) && settings3) {
                                settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
                            }
                        }

                        ComPtr<ICoreWebView2Controller2> controller2;
                        if (SUCCEEDED(m_controller.As(&controller2))) {
                            COREWEBVIEW2_COLOR background{255, 24, 26, 32};
                            controller2->put_DefaultBackgroundColor(background);
                        }

                        updateBounds();

                        const auto uiFolder =
                            (tools3000::core::WinUtils::getExeDirectory() / L"ui").wstring();
                        std::error_code ec;
                        if (std::filesystem::exists(uiFolder, ec)) {
                            ComPtr<ICoreWebView2_3> webView3;
                            if (SUCCEEDED(m_webView.As(&webView3)) && webView3) {
                                webView3->SetVirtualHostNameToFolderMapping(
                                    L"tools3000.local", uiFolder.c_str(),
                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
                            }
                        }

                        web_security::applyNavigationPolicy(m_webView.Get());
                        WebViewEnvironmentManager::applyReducedGpuFlagIfNeeded(m_webView.Get());
                        KeyboardPipeline::applyWebKeyboardPolicy(m_controller.Get());

                        m_webView->add_ProcessFailed(
                            Callback<ICoreWebView2ProcessFailedEventHandler>(
                                [this, generation](ICoreWebView2*,
                                                   ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                                    if (generation != m_generation.load()) return S_OK;
                                    COREWEBVIEW2_PROCESS_FAILED_KIND kind =
                                        COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED;
                                    if (args) args->get_ProcessFailedKind(&kind);
                                    const auto action =
                                        WebViewEnvironmentManager::classifyProcessFailure(kind);
                                    if (action == WebViewProcessFailureAction::IgnoreNonFatal) {
                                        return S_OK;
                                    }
                                    LOG_WARN("NotesWindow: WebView2 process failed, kind={}",
                                             static_cast<int>(kind));
                                    m_webViewReady.store(false, std::memory_order_release);
                                    if (action == WebViewProcessFailureAction::RebuildEnvironmentAndSurface) {
                                        // 共享浏览器进程已退出：释放旧环境，窗口仍可见时下一轮重建
                                        m_webView.Reset();
                                        m_controller.Reset();
                                        m_environment.Reset();
                                        m_envLease.reset();
                                        ++m_generation;
                                        tools3000::core::MainThreadDispatcher::instance().postDeferred([this]() {
                                            if (m_hwnd && IsWindow(m_hwnd)) {
                                                initWebView();
                                            }
                                        });
                                    } else if (action == WebViewProcessFailureAction::ReloadOrRebuildSurface &&
                                               m_webView) {
                                        m_webView->Reload();
                                    }
                                    return S_OK;
                                }).Get(),
                            nullptr);

                        m_webView->add_WebMessageReceived(
                            Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                [this, generation](ICoreWebView2*,
                                                   ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                    try {
                                        if (!web_security::isTrustedMessageSource(args)) return S_OK;
                                        if (generation != m_generation.load()) return S_OK;
                                        LPWSTR raw = nullptr;
                                        if (FAILED(args->TryGetWebMessageAsString(&raw)) || !raw) {
                                            return S_OK;
                                        }
                                        const std::string request =
                                            tools3000::core::WinUtils::wstringToUtf8(raw);
                                        CoTaskMemFree(raw);
                                        if (!web_security::isBridgeMethodAllowed(
                                                request, web_security::Surface::Notes)) {
                                            return S_OK;
                                        }
                                        tools3000::core::MessageBridge::instance().handleMessageAsync(
                                            request,
                                            [this, generation](std::string response) {
                                                tools3000::core::MainThreadDispatcher::instance().post(
                                                    [this, generation, response = std::move(response)]() {
                                                        if (generation != m_generation.load() || !m_webView) {
                                                            return;
                                                        }
                                                        const std::wstring wide =
                                                            tools3000::core::WinUtils::utf8ToWstring(response);
                                                        m_webView->PostWebMessageAsString(wide.c_str());
                                                    });
                                            });
                                    } catch (const std::exception& error) {
                                        LOG_ERROR("NotesWindow: bridge message failed: {}", error.what());
                                    } catch (...) {
                                        LOG_ERROR("NotesWindow: bridge message failed with unknown error");
                                    }
                                    return S_OK;
                                }).Get(),
                            nullptr);

                        m_webView->add_NavigationCompleted(
                            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                [this, generation](ICoreWebView2*,
                                                   ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                                    if (generation != m_generation.load()) return S_OK;
                                    BOOL success = FALSE;
                                    if (args) args->get_IsSuccess(&success);
                                    if (!success) {
                                        LOG_WARN("NotesWindow: navigation failed");
                                        return S_OK;
                                    }
                                    m_webViewReady.store(true, std::memory_order_release);
                                    return S_OK;
                                }).Get(),
                            nullptr);

                        registerEventPusher();
                        const std::wstring targetUrl = resolveEntryUrl();
                        m_webView->Navigate(targetUrl.c_str());
                        return S_OK;
                    }).Get());
        });
}

// ── 显示形态：普通窗口 / 桌面固定便签 / 屏幕右缘自动隐藏停靠 ──────────────

NotesDisplayMode NotesWindow::parseDisplayMode(std::string_view value) {
    if (value == "pin") return NotesDisplayMode::Pin;
    if (value == "dock") return NotesDisplayMode::Dock;
    return NotesDisplayMode::Windowed;
}

const char* NotesWindow::displayModeKey(NotesDisplayMode mode) {
    switch (mode) {
        case NotesDisplayMode::Pin:
            return "pin";
        case NotesDisplayMode::Dock:
            return "dock";
        case NotesDisplayMode::Windowed:
        default:
            return "windowed";
    }
}

void NotesWindow::saveDisplayMode() {
    tools3000::core::ConfigManager::instance().set<std::string>(
        kDisplayModeConfigKey, displayModeKey(m_mode));
}

void NotesWindow::saveWindowedBounds() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    RECT rect{};
    GetWindowRect(m_hwnd, &rect);
    if (rect.right - rect.left <= 0 || rect.bottom - rect.top <= 0) return;
    m_windowedBounds = rect;
    m_hasWindowedBounds = true;
}

void NotesWindow::savePinBounds() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    RECT rect{};
    GetWindowRect(m_hwnd, &rect);
    if (rect.right - rect.left <= 0 || rect.bottom - rect.top <= 0) return;
    nlohmann::json value = {
        {"x", rect.left}, {"y", rect.top},
        {"w", rect.right - rect.left}, {"h", rect.bottom - rect.top},
    };
    tools3000::core::ConfigManager::instance().set<nlohmann::json>(kPinBoundsConfigKey, value);
}

void NotesWindow::loadPinBounds(RECT& bounds) const {
    const HMONITOR monitor = tools3000::core::dpi::activeMonitor();
    const RECT work = tools3000::core::dpi::workArea(monitor);
    const float scale = tools3000::core::dpi::scaleForDpi(
        tools3000::core::dpi::effectiveDpiForMonitor(monitor));
    const int width = std::min(tools3000::core::dpi::scaleMetric(kPinWidth, scale),
                               static_cast<int>(work.right - work.left));
    const int height = std::min(tools3000::core::dpi::scaleMetric(kPinHeight, scale),
                                static_cast<int>(work.bottom - work.top));
    RECT result{work.right - width - tools3000::core::dpi::scaleMetric(24, scale),
                work.top + tools3000::core::dpi::scaleMetric(72, scale), 0, 0};
    result.right = result.left + width;
    result.bottom = result.top + height;

    const auto saved = tools3000::core::ConfigManager::instance().get<nlohmann::json>(
        kPinBoundsConfigKey, nlohmann::json::object());
    if (saved.is_object() && saved.contains("x") && saved.contains("y") &&
        saved.contains("w") && saved.contains("h")) {
        const int savedW = saved.value("w", width);
        const int savedH = saved.value("h", height);
        if (savedW > 0 && savedH > 0) {
            RECT restored{saved.value("x", result.left), saved.value("y", result.top), 0, 0};
            restored.right = restored.left + savedW;
            restored.bottom = restored.top + savedH;
            result = tools3000::core::dpi::clampWindowToWorkArea(restored, work);
        }
    }
    bounds = result;
}

void NotesWindow::applyOverlayStyles(bool topmost) {
    SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN);
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE,
                      WS_EX_TOOLWINDOW | (topmost ? WS_EX_TOPMOST : 0));
}

void NotesWindow::enterWindowedMode() {
    stopDockWatcher();
    m_mode = NotesDisplayMode::Windowed;
    SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN);
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, WS_EX_APPWINDOW);

    RECT target = m_windowedBounds;
    if (!m_hasWindowedBounds || target.right - target.left <= 0 ||
        target.bottom - target.top <= 0) {
        const HMONITOR monitor = tools3000::core::dpi::activeMonitor();
        const RECT work = tools3000::core::dpi::workArea(monitor);
        const float scale = tools3000::core::dpi::scaleForDpi(
            tools3000::core::dpi::effectiveDpiForMonitor(monitor));
        const int width = std::min(tools3000::core::dpi::scaleMetric(kBaseWidth, scale),
                                   static_cast<int>(work.right - work.left));
        const int height = std::min(tools3000::core::dpi::scaleMetric(kBaseHeight, scale),
                                    static_cast<int>(work.bottom - work.top));
        target = RECT{work.left + (work.right - work.left - width) / 2,
                      work.top + (work.bottom - work.top - height) / 2, 0, 0};
        target.right = target.left + width;
        target.bottom = target.top + height;
    }
    SetWindowPos(m_hwnd, nullptr, target.left, target.top,
                 target.right - target.left, target.bottom - target.top,
                 SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_hwnd, SW_RESTORE);
    } else {
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
    }
    SetForegroundWindow(m_hwnd);
}

void NotesWindow::enterPinMode() {
    stopDockWatcher();
    m_mode = NotesDisplayMode::Pin;
    applyOverlayStyles(true);
    RECT target{};
    loadPinBounds(target);
    SetWindowPos(m_hwnd, HWND_TOPMOST, target.left, target.top,
                 target.right - target.left, target.bottom - target.top,
                 SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
}

void NotesWindow::enterDockMode() {
    m_mode = NotesDisplayMode::Dock;
    applyOverlayStyles(true);
    m_dockExpanded = false;
    m_dockOutsideTicks = 0;
    const RECT target = dockRect(false);
    SetWindowPos(m_hwnd, HWND_TOPMOST, target.left, target.top,
                 target.right - target.left, target.bottom - target.top,
                 SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    startDockWatcher();
}

RECT NotesWindow::dockRect(bool expanded) const {
    const HMONITOR monitor = (m_hwnd && IsWindow(m_hwnd))
        ? MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST)
        : tools3000::core::dpi::activeMonitor();
    const RECT work = tools3000::core::dpi::workArea(monitor);
    const float scale = tools3000::core::dpi::scaleForDpi(
        tools3000::core::dpi::effectiveDpiForMonitor(monitor));
    const int width = std::min(
        tools3000::core::dpi::scaleMetric(
            expanded ? kDockExpandedWidth : kDockCollapsedWidth, scale),
        static_cast<int>(work.right - work.left));
    return RECT{work.right - width, work.top, work.right, work.bottom};
}

void NotesWindow::updateDockLayout(bool expanded) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    const RECT target = dockRect(expanded);
    SetWindowPos(m_hwnd, HWND_TOPMOST, target.left, target.top,
                 target.right - target.left, target.bottom - target.top,
                 SWP_NOACTIVATE);
}

void NotesWindow::startDockWatcher() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        SetTimer(m_hwnd, kDockTimerId, kDockPollIntervalMs, nullptr);
    }
}

void NotesWindow::stopDockWatcher() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDockTimerId);
    }
}

void NotesWindow::pollDockHover() {
    if (!m_hwnd || !IsWindow(m_hwnd) || !IsWindowVisible(m_hwnd)) return;
    if (m_mode != NotesDisplayMode::Dock) return;

    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    RECT bounds{};
    GetWindowRect(m_hwnd, &bounds);
    const float scale = tools3000::core::dpi::scaleForWindow(m_hwnd);

    if (m_dockExpanded) {
        // 正在编辑时不收起，避免输入过程中面板突然滑走
        if (GetForegroundWindow() == m_hwnd) {
            m_dockOutsideTicks = 0;
            return;
        }
        if (PtInRect(&bounds, cursor)) {
            m_dockOutsideTicks = 0;
            return;
        }
        if (++m_dockOutsideTicks >= kDockCollapseTicks) {
            m_dockOutsideTicks = 0;
            m_dockExpanded = false;
            updateDockLayout(false);
        }
        return;
    }

    // 收起态：右缘窄条及其左侧少量缓冲区内都会触发展开
    RECT hotZone = bounds;
    hotZone.left -= tools3000::core::dpi::scaleMetric(6, scale);
    if (PtInRect(&hotZone, cursor)) {
        m_dockExpanded = true;
        m_dockOutsideTicks = 0;
        updateDockLayout(true);
    }
}

bool NotesWindow::applyDisplayMode(NotesDisplayMode mode, HINSTANCE hInstance) {
    if (!ensureWindow(hInstance ? hInstance : GetModuleHandleW(nullptr))) {
        return false;
    }
    if (!m_webView) {
        initWebView();
    }
    switch (mode) {
        case NotesDisplayMode::Pin:
            enterPinMode();
            break;
        case NotesDisplayMode::Dock:
            enterDockMode();
            break;
        case NotesDisplayMode::Windowed:
        default:
            enterWindowedMode();
            break;
    }
    saveDisplayMode();
    return true;
}

}  // namespace tools3000::ui
