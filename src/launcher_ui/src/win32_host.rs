// ─────────────────────────────────────────────────────────────────────────────
// win32_host.rs — Slint 启动器窗口的 Win32 原生融合层
//
//   1. 建窗属性注入：置顶/跳过任务栏/初始物理像素落位（winit 属性钩子）；
//   2. 子类化接管：WM_ACTIVATE 失焦上报、WM_DROPFILES 外部文件拖入、
//      WM_KEYDOWN 上下键/回车/Esc（搜索态原生键盘导航）、WM_CLOSE 改为隐藏；
//   3. Win11 DWM 硬件圆角 + 顶部置顶，与 WebView2 版视觉一致。
// ─────────────────────────────────────────────────────────────────────────────

use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, AtomicIsize, Ordering};
use std::sync::Mutex;

use raw_window_handle::{HasWindowHandle, RawWindowHandle};
use windows::Win32::Foundation::{HWND, LPARAM, LRESULT, POINT, WPARAM};
use windows::Win32::Graphics::Dwm::{
    DwmSetWindowAttribute, DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND,
};
use windows::Win32::UI::HiDpi::GetDpiForWindow;
use windows::Win32::UI::Input::{RegisterRawInputDevices, RAWINPUTDEVICE, RIDEV_REMOVE};
use windows::Win32::UI::Shell::{
    DefSubclassProc, DragAcceptFiles, DragFinish, DragQueryFileW, DragQueryPoint, SetWindowSubclass,
};
use windows::Win32::UI::Input::KeyboardAndMouse::ReleaseCapture;
use windows::Win32::UI::WindowsAndMessaging::{
    SendMessageW, SetForegroundWindow, SetWindowPos, ShowWindow, HTCAPTION, HWND_TOPMOST,
    SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE, SWP_SHOWWINDOW, SW_HIDE, WM_NCLBUTTONDOWN,
};

const SUBCLASS_ID: usize = 0x5433_4C4C; // "T3LL"
const WA_INACTIVE_STATE: u32 = 0;
const WM_ACTIVATE_MSG: u32 = 0x0006;
const WM_CLOSE_MSG: u32 = 0x0010;
const WM_KEYDOWN_MSG: u32 = 0x0100;
const WM_DROPFILES_MSG: u32 = 0x0233;
const VK_ESCAPE_KEY: usize = 0x1B;
const VK_UP_KEY: usize = 0x26;
const VK_DOWN_KEY: usize = 0x28;
const VK_RETURN_KEY: usize = 0x0D;
const HID_USAGE_PAGE_GENERIC: u16 = 0x01;
const HID_USAGE_GENERIC_MOUSE: u16 = 0x02;
const HID_USAGE_GENERIC_KEYBOARD: u16 = 0x06;

#[derive(Clone, Copy, Default)]
pub struct CreateWindowHints {
    pub active: bool,
    /// (x, y, width, height) 物理像素
    pub initial_rect: Option<(i32, i32, i32, i32)>,
}

static HINTS: Mutex<Option<CreateWindowHints>> = Mutex::new(None);
static SUBCLASSED: AtomicBool = AtomicBool::new(false);
static ACTIVE_HWND: AtomicIsize = AtomicIsize::new(0);

pub fn set_create_hints(hints: CreateWindowHints) {
    if let Ok(mut g) = HINTS.lock() {
        *g = Some(hints);
    }
}

pub fn current_create_hints() -> Option<CreateWindowHints> {
    HINTS.lock().ok().and_then(|g| *g)
}

pub fn extract_hwnd(win: &slint::Window) -> Option<HWND> {
    let wh = win.window_handle();
    let raw = wh.window_handle().ok()?.as_raw();
    match raw {
        RawWindowHandle::Win32(h) => Some(HWND(h.hwnd.get() as *mut c_void)),
        _ => None,
    }
}

pub fn active_hwnd() -> isize {
    ACTIVE_HWND.load(Ordering::Acquire)
}

/// 注销 winit 0.30 在 EventLoop::new 时注册的 Raw Input 监听，避免污染宿主全局键盘钩子。
pub fn unregister_winit_raw_input_devices() -> bool {
    let devices = [
        RAWINPUTDEVICE {
            usUsagePage: HID_USAGE_PAGE_GENERIC,
            usUsage: HID_USAGE_GENERIC_MOUSE,
            dwFlags: RIDEV_REMOVE,
            hwndTarget: HWND(std::ptr::null_mut()),
        },
        RAWINPUTDEVICE {
            usUsagePage: HID_USAGE_PAGE_GENERIC,
            usUsage: HID_USAGE_GENERIC_KEYBOARD,
            dwFlags: RIDEV_REMOVE,
            hwndTarget: HWND(std::ptr::null_mut()),
        },
    ];
    unsafe {
        RegisterRawInputDevices(&devices, std::mem::size_of::<RAWINPUTDEVICE>() as u32).is_ok()
    }
}

/// 首次显示后安装 Shell 钩子：文件拖入 + 圆角 + 子类化消息接管。
pub fn install_shell_hooks(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        DragAcceptFiles(hwnd, true);
        let preference = DWMWCP_ROUND;
        let _ = DwmSetWindowAttribute(
            hwnd,
            DWMWA_WINDOW_CORNER_PREFERENCE,
            &preference as *const _ as *const c_void,
            std::mem::size_of::<i32>() as u32,
        );
        if !SUBCLASSED.swap(true, Ordering::AcqRel) {
            let _ = SetWindowSubclass(hwnd, Some(subclass_proc), SUBCLASS_ID, 0);
        }
    }
    ACTIVE_HWND.store(hwnd.0 as isize, Ordering::Release);
}

pub fn apply_rect(hwnd: HWND, x: i32, y: i32, width: i32, height: i32) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = SetWindowPos(
            hwnd,
            HWND_TOPMOST,
            x,
            y,
            width,
            height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW,
        );
    }
}

pub fn ensure_topmost(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = SetWindowPos(
            hwnd,
            HWND_TOPMOST,
            0,
            0,
            0,
            0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE,
        );
    }
}

pub fn focus_window(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = SetForegroundWindow(hwnd);
    }
}

/// 无边框窗口拖动：交回系统标题栏拖动循环，避免自行追踪鼠标产生抖动。
pub fn begin_window_drag() {
    let raw = ACTIVE_HWND.load(Ordering::Acquire);
    if raw == 0 {
        return;
    }
    let hwnd = HWND(raw as *mut c_void);
    unsafe {
        let _ = ReleaseCapture();
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, WPARAM(HTCAPTION as usize), LPARAM(0));
    }
}

pub fn hide_native(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = ShowWindow(hwnd, SW_HIDE);
    }
}

pub fn dpi_for(hwnd: HWND) -> u32 {
    if hwnd.0.is_null() {
        return 96;
    }
    unsafe {
        let dpi = GetDpiForWindow(hwnd);
        if dpi == 0 {
            96
        } else {
            dpi
        }
    }
}

unsafe extern "system" fn subclass_proc(
    hwnd: HWND,
    msg: u32,
    wparam: WPARAM,
    lparam: LPARAM,
    _id: usize,
    _data: usize,
) -> LRESULT {
    match msg {
        // WM_ACTIVATE_MSG 失焦不再自动 hide —— 用户反馈启动器打开后点一下外部窗口就消失，
        // 搜索内容/输入全丢。改为只在 Esc、Win+Space 再次按下、或 emit_action("hide") 时才关。
        // WM_ACTIVATE_MSG => {
        //     if (wparam.0 & 0xFFFF) as u32 == WA_INACTIVE_STATE {
        //         crate::ui_runtime::emit_action("{\"action\":\"blur\"}");
        //     }
        // }
        WM_DROPFILES_MSG => {
            handle_file_drop(hwnd, wparam);
            return LRESULT(0);
        }
        WM_KEYDOWN_MSG => {
            if handle_native_key(wparam.0) {
                return LRESULT(0);
            }
        }
        WM_CLOSE_MSG => {
            crate::ui_runtime::emit_action("{\"action\":\"hide\"}");
            return LRESULT(0);
        }
        _ => {}
    }
    DefSubclassProc(hwnd, msg, wparam, lparam)
}

fn handle_native_key(vk: usize) -> bool {
    let searching = crate::ui_runtime::is_search_mode();
    match vk {
        VK_ESCAPE_KEY => {
            crate::ui_runtime::handle_native_escape();
            true
        }
        VK_UP_KEY if searching => {
            crate::ui_runtime::handle_native_nav(-1);
            true
        }
        VK_DOWN_KEY if searching => {
            crate::ui_runtime::handle_native_nav(1);
            true
        }
        VK_RETURN_KEY if searching => {
            crate::ui_runtime::handle_native_enter();
            true
        }
        _ => false,
    }
}

fn handle_file_drop(hwnd: HWND, wparam: WPARAM) {
    use windows::Win32::UI::Shell::HDROP;

    let hdrop = HDROP(wparam.0 as *mut c_void);
    let mut paths: Vec<String> = Vec::new();
    unsafe {
        let count = DragQueryFileW(hdrop, 0xFFFF_FFFF, None);
        for index in 0..count {
            let length = DragQueryFileW(hdrop, index, None);
            if length == 0 {
                continue;
            }
            let mut buffer = vec![0u16; (length + 1) as usize];
            let copied = DragQueryFileW(hdrop, index, Some(&mut buffer));
            if copied > 0 {
                paths.push(String::from_utf16_lossy(
                    &buffer[..copied as usize],
                ));
            }
        }
        let mut point = POINT::default();
        let has_point = DragQueryPoint(hdrop, &mut point).as_bool();
        DragFinish(hdrop);

        if paths.is_empty() {
            return;
        }
        let scale = dpi_for(hwnd) as f32 / 96.0;
        let safe_scale = if scale <= 0.0 { 1.0 } else { scale };
        let payload = serde_json::json!({
            "action": "files_dropped",
            "paths": paths,
            "x": if has_point { point.x as f32 / safe_scale } else { 0.0 },
            "y": if has_point { point.y as f32 / safe_scale } else { 0.0 },
        });
        crate::ui_runtime::emit_action(&payload.to_string());
    }
}
