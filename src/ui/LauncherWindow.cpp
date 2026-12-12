#include "ui/LauncherWindow.h"

#include "core/events/MainThreadDispatcher.h"
#include "core/i18n/UiI18n.h"
#include "core/ipc/MessageBridge.h"
#include "core/logger/Logger.h"
#include "core/utils/DpiUtils.h"
#include "core/utils/WinUtils.h"
#include "ui/KeyboardPipeline.h"
#include "ui/WebViewDpi.h"
#include "ui/WebViewSecurity.h"

#include <wrl/event.h>
#include <WebView2.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Microsoft::WRL;

namespace tools3000::ui {
namespace {

constexpr const wchar_t* kLauncherWindowClass = L"Tools3000_LauncherWindow";
constexpr int kBaseWidth = 760;
constexpr int kBaseHeight = 470;
constexpr int kVerticalOffsetRatio = 5;  // 顶部留白 ≈ 工作区高度的 1/5

std::wstring resolveEntryUrl() {
    auto exeDir = tools3000::core::WinUtils::getExeDirectory();
    const auto indexPath = exeDir / L"ui" / L"index.html";
    std::error_code ec;
    if (std::filesystem::exists(indexPath, ec)) {
        return L"https://tools3000.local/index.html#/launcher";
    }
#ifdef _DEBUG
    const auto devUrlPath = exeDir.parent_path().parent_path().parent_path() / L"ui" / L".dev-server-url";
    if (std::filesystem::exists(devUrlPath, ec)) {
        std::ifstream file(devUrlPath);
        std::string url;
        if (std::getline(file, url) && !url.empty()) {
            return tools3000::core::WinUtils::utf8ToWstring(url) + L"#/launcher";
        }
    }
    return L"http://localhost:5173#/launcher";
#else
    return L"https://tools3000.local/index.html#/launcher";
#endif
}

}  // namespace

LauncherWindow& LauncherWindow::instance() {
    static LauncherWindow window;
    return window;
}

bool LauncherWindow::isVisible() const {
    return m_hwnd != nullptr && IsWindowVisible(m_hwnd);
}

LRESULT CALLBACK LauncherWindow::windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    auto* self = reinterpret_cast<LauncherWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_SIZE:
            if (self) self->updateBounds();
            return 0;
        case WM_ACTIVATE:
            // 失焦即收起，保持“用完就走”的启动器语义
            if (self && LOWORD(wParam) == WA_INACTIVE) {
                self->hide();
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                if (self) self->hide();
                return 0;
            }
            break;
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
        case WM_CLOSE:
            if (self) self->hide();
            return 0;
        case WM_DESTROY:
            if (self) self->m_hwnd = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool LauncherWindow::ensureWindow(HINSTANCE hInstance) {
    if (m_hwnd && IsWindow(m_hwnd)) {
        return true;
    }
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &LauncherWindow::windowProc;
        wc.hInstance = hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kLauncherWindowClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            LOG_ERROR("LauncherWindow: RegisterClassExW failed, err={}", GetLastError());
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
    const int y = workArea.top + (workArea.bottom - workArea.top) / kVerticalOffsetRatio;

    const std::wstring title = tools3000::core::trWCstr(L"启动器", L"Launcher");
    m_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kLauncherWindowClass,
        title.c_str(),
        WS_POPUP | WS_CLIPCHILDREN,
        x, y, width, height,
        nullptr, nullptr, hInstance, this);
    if (!m_hwnd) {
        LOG_ERROR("LauncherWindow: CreateWindowExW failed, err={}", GetLastError());
        return false;
    }

    tools3000::core::WinUtils::setWindowAppUserModelId(m_hwnd, L"Yy1.Tools3000");
    const int radius = tools3000::core::dpi::scaleMetric(14, scale);
    tools3000::core::WinUtils::applyUniversalRoundedCorners(m_hwnd, width, height, radius);
    return true;
}

void LauncherWindow::show(HINSTANCE hInstance) {
    if (!ensureWindow(hInstance)) {
        return;
    }
    if (!m_webView) {
        initWebView();
    }
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_hwnd, SW_RESTORE);
    } else {
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
    }
    SetForegroundWindow(m_hwnd);
    if (m_controller) {
        m_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
}

void LauncherWindow::hide() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void LauncherWindow::toggle(HINSTANCE hInstance) {
    if (isVisible()) {
        hide();
        return;
    }
    show(hInstance);
}

void LauncherWindow::destroy() {
    ++m_generation;
    m_webViewReady.store(false);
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
}

void LauncherWindow::updateBounds() {
    if (!m_hwnd || !m_controller) {
        return;
    }
    RECT bounds{};
    GetClientRect(m_hwnd, &bounds);
    m_controller->put_Bounds(bounds);
    syncWebViewDpi(m_controller.Get(), m_hwnd);
}

void LauncherWindow::initWebView() {
    if (!m_hwnd || m_webView) {
        return;
    }
    if (!WebViewEnvironmentManager::isRuntimeInstalled()) {
        LOG_ERROR("LauncherWindow: WebView2 Runtime is missing on this machine");
        return;
    }

    const auto generation = ++m_generation;
    m_envLease = WebViewEnvironmentManager::instance().acquireSurfaceLease();
    m_surfaceLeaseHeld.store(true, std::memory_order_release);

    WebViewEnvironmentManager::instance().acquire(
        [this, generation](HRESULT result, ICoreWebView2Environment* env) {
            if (FAILED(result) || !env) {
                LOG_ERROR("LauncherWindow: shared environment unavailable, hr=0x{:08X}",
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
                            LOG_ERROR("LauncherWindow: CreateCoreWebView2Controller failed, hr=0x{:08X}",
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
                            LOG_ERROR("LauncherWindow: get_CoreWebView2 failed");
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
                                    LOG_WARN("LauncherWindow: WebView2 process failed, kind={}",
                                             static_cast<int>(kind));
                                    m_webViewReady.store(false, std::memory_order_release);
                                    if (action == WebViewProcessFailureAction::RebuildEnvironmentAndSurface) {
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

                                        // 资源管理器拖入的文件：前端通过 postMessageWithAdditionalObjects
                                        // 提交 File 对象，这里取出真实绝对路径并作为事件回推。
                                        ComPtr<ICoreWebView2WebMessageReceivedEventArgs2> args2;
                                        if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
                                            ComPtr<ICoreWebView2ObjectCollectionView> objects;
                                            if (SUCCEEDED(args2->get_AdditionalObjects(&objects)) && objects) {
                                                UINT count = 0;
                                                objects->get_Count(&count);
                                                auto paths = tools3000::core::json::array();
                                                for (UINT i = 0; i < count; ++i) {
                                                    ComPtr<IUnknown> unknown;
                                                    if (FAILED(objects->GetValueAtIndex(i, &unknown)) || !unknown) {
                                                        continue;
                                                    }
                                                    ComPtr<ICoreWebView2File> file;
                                                    if (FAILED(unknown.As(&file)) || !file) continue;
                                                    LPWSTR path = nullptr;
                                                    if (SUCCEEDED(file->get_Path(&path)) && path) {
                                                        paths.push_back(
                                                            tools3000::core::WinUtils::wstringToUtf8(path));
                                                        CoTaskMemFree(path);
                                                    }
                                                }
                                                if (!paths.empty()) {
                                                    const tools3000::core::json event = {
                                                        {"type", "event"},
                                                        {"event", "launcher.filesDropped"},
                                                        {"data", {{"paths", std::move(paths)}}},
                                                    };
                                                    const std::wstring wide =
                                                        tools3000::core::WinUtils::utf8ToWstring(event.dump());
                                                    if (m_webView) {
                                                        m_webView->PostWebMessageAsString(wide.c_str());
                                                    }
                                                    return S_OK;
                                                }
                                            }
                                        }

                                        LPWSTR raw = nullptr;
                                        if (FAILED(args->TryGetWebMessageAsString(&raw)) || !raw) {
                                            return S_OK;
                                        }
                                        const std::string request =
                                            tools3000::core::WinUtils::wstringToUtf8(raw);
                                        CoTaskMemFree(raw);
                                        if (!web_security::isBridgeMethodAllowed(
                                                request, web_security::Surface::Launcher)) {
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
                                        LOG_ERROR("LauncherWindow: bridge message failed: {}", error.what());
                                    } catch (...) {
                                        LOG_ERROR("LauncherWindow: bridge message failed with unknown error");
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
                                        LOG_WARN("LauncherWindow: navigation failed");
                                        return S_OK;
                                    }
                                    m_webViewReady.store(true, std::memory_order_release);
                                    if (m_controller) {
                                        m_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                                    }
                                    return S_OK;
                                }).Get(),
                            nullptr);

                        const std::wstring targetUrl = resolveEntryUrl();
                        m_webView->Navigate(targetUrl.c_str());
                        return S_OK;
                    }).Get());
        });
}

}  // namespace tools3000::ui
