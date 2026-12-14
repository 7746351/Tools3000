// ─────────────────────────────────────────────────────────────────────────────
// win32_host.rs — 桌面便签窗口的 Win32 原生融合层
//
//   1. 建窗属性注入：置顶 / 跳过任务栏 / 透明背景（winit 属性钩子）；
//   2. 子类化：标题栏抓手 HTCAPTION、右下角 HTBOTTOMRIGHT、拖拽结束回调；
//   3. 工作区 / 光标 / DPI / 本地时间换算（便签吸附与日期标签共用）。
// ─────────────────────────────────────────────────────────────────────────────

use std::collections::HashMap;
use std::ffi::c_void;
use std::sync::Mutex;

use raw_window_handle::{HasWindowHandle, RawWindowHandle};
use windows::Win32::Foundation::{HWND, LPARAM, LRESULT, POINT, RECT, WPARAM};
use windows::Win32::Graphics::Dwm::{
    DwmSetWindowAttribute, DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND,
};
use windows::Win32::Graphics::Gdi::{
    GetMonitorInfoW, MonitorFromWindow, MONITORINFO, MONITOR_DEFAULTTONEAREST,
};
use windows::Win32::Storage::FileSystem::{FileTimeToLocalFileTime, LocalFileTimeToFileTime};
use windows::Win32::System::Time::{FileTimeToSystemTime, SystemTimeToFileTime};
use windows::Win32::UI::HiDpi::GetDpiForWindow;
use windows::Win32::UI::Input::KeyboardAndMouse::{ReleaseCapture, SetCapture};
use windows::Win32::UI::Shell::{DefSubclassProc, SetWindowSubclass};
use windows::Win32::UI::WindowsAndMessaging::{
    GetClientRect, GetCursorPos, GetWindowRect, SetForegroundWindow, SetWindowPos, ShowWindow,
    HWND_TOPMOST, SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE, SWP_SHOWWINDOW, SW_HIDE,
    SW_SHOWNOACTIVATE, SW_SHOWNORMAL,
};

const SUBCLASS_ID: usize = 0x5433_4E54; // "T3NT"
const WM_NCHITTEST_MSG: u32 = 0x0084;
const WM_EXITSIZEMOVE_MSG: u32 = 0x0232;
const WM_CLOSE_MSG: u32 = 0x0010;
const WM_NCLBUTTONDBLCLK_MSG: u32 = 0x00A3;
const HTCAPTION_HIT: usize = 2;
const HTBOTTOMRIGHT_HIT: usize = 17;
const HTCLIENT_HIT: usize = 1;
// 与 notes.slint NotesPanel 头部 Rectangle 高度对齐（L512 height: 46px）
const TITLE_GRIP_WIDTH: i32 = 26;
const TITLE_BAR_HEIGHT: i32 = 46;
const RESIZE_CORNER: i32 = 18;

#[derive(Clone, Copy, Default)]
pub struct CreateWindowHints {
    pub active: bool,
    pub initial_rect: Option<(i32, i32, i32, i32)>,
}

static HINTS: Mutex<Option<CreateWindowHints>> = Mutex::new(None);
static NOTE_STATE: Mutex<Option<HashMap<isize, bool>>> = Mutex::new(None);
static PENDING_GEOMETRY: Mutex<Option<Vec<isize>>> = Mutex::new(None);
static PENDING_COLLAPSE: Mutex<Option<Vec<isize>>> = Mutex::new(None);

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

pub fn set_note_collapsed(hwnd: HWND, collapsed: bool) {
    if hwnd.0.is_null() {
        return;
    }
    if let Ok(mut guard) = NOTE_STATE.lock() {
        guard
            .get_or_insert_with(HashMap::new)
            .insert(hwnd.0 as isize, collapsed);
    }
}

pub fn forget_note(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    if let Ok(mut guard) = NOTE_STATE.lock() {
        if let Some(map) = guard.as_mut() {
            map.remove(&(hwnd.0 as isize));
        }
    }
}

fn is_note_collapsed(hwnd: HWND) -> bool {
    NOTE_STATE
        .lock()
        .ok()
        .and_then(|g| g.as_ref().and_then(|m| m.get(&(hwnd.0 as isize)).copied()))
        .unwrap_or(false)
}

fn queue_geometry(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    let key = hwnd.0 as isize;
    let should_post = {
        let mut guard = match PENDING_GEOMETRY.lock() {
            Ok(g) => g,
            Err(_) => return,
        };
        let list = guard.get_or_insert_with(Vec::new);
        if list.contains(&key) {
            false
        } else {
            list.push(key);
            true
        }
    };
    if should_post {
        let _ = slint::invoke_from_event_loop(crate::ui_runtime::process_pending_geometry);
    }
}

fn queue_collapse(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    let key = hwnd.0 as isize;
    let should_post = {
        let mut guard = match PENDING_COLLAPSE.lock() {
            Ok(g) => g,
            Err(_) => return,
        };
        let list = guard.get_or_insert_with(Vec::new);
        if list.contains(&key) {
            false
        } else {
            list.push(key);
            true
        }
    };
    if should_post {
        let _ = slint::invoke_from_event_loop(crate::ui_runtime::process_pending_collapse);
    }
}

pub fn take_pending_geometry() -> Vec<isize> {
    PENDING_GEOMETRY
        .lock()
        .ok()
        .and_then(|mut g| g.as_mut().map(std::mem::take))
        .unwrap_or_default()
}

pub fn take_pending_collapse() -> Vec<isize> {
    PENDING_COLLAPSE
        .lock()
        .ok()
        .and_then(|mut g| g.as_mut().map(std::mem::take))
        .unwrap_or_default()
}

pub fn install_note_hooks(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let preference = DWMWCP_ROUND;
        let _ = DwmSetWindowAttribute(
            hwnd,
            DWMWA_WINDOW_CORNER_PREFERENCE,
            &preference as *const _ as *const c_void,
            std::mem::size_of::<i32>() as u32,
        );
        let _ = SetWindowSubclass(hwnd, Some(note_subclass_proc), SUBCLASS_ID, 0);
    }
}

pub fn install_panel_hooks(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let preference = DWMWCP_ROUND;
        let _ = DwmSetWindowAttribute(
            hwnd,
            DWMWA_WINDOW_CORNER_PREFERENCE,
            &preference as *const _ as *const c_void,
            std::mem::size_of::<i32>() as u32,
        );
        // NotesPanel 需要：HTCAPTION 让标题栏可拖动、WM_EXITSIZEMOVE 记录位置、WM_CLOSE 关闭面板
        let _ = SetWindowSubclass(hwnd, Some(panel_subclass_proc), SUBCLASS_ID, 0);
    }
}

pub fn apply_rect(hwnd: HWND, x: i32, y: i32, width: i32, height: i32) {
    if hwnd.0.is_null() {
        return;
    }
    let safe_w = width.max(1);
    let safe_h = height.max(1);
    unsafe {
        let _ = SetWindowPos(
            hwnd,
            HWND_TOPMOST,
            x,
            y,
            safe_w,
            safe_h,
            SWP_NOACTIVATE | SWP_SHOWWINDOW,
        );
    }
}

pub fn resize_rect(hwnd: HWND, width: i32, height: i32) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = SetWindowPos(
            hwnd,
            HWND_TOPMOST,
            0,
            0,
            width.max(1),
            height.max(1),
            SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW,
        );
    }
}

pub fn show_native(hwnd: HWND, activate: bool) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = ShowWindow(hwnd, if activate { SW_SHOWNORMAL } else { SW_SHOWNOACTIVATE });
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

pub fn focus_window(hwnd: HWND) {
    if hwnd.0.is_null() {
        return;
    }
    unsafe {
        let _ = SetForegroundWindow(hwnd);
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

pub fn dpi_for(hwnd: HWND) -> u32 {
    if hwnd.0.is_null() {
        return 96;
    }
    unsafe {
        let dpi = GetDpiForWindow(hwnd);
        if dpi == 0 { 96 } else { dpi }
    }
}

pub fn window_rect(hwnd: HWND) -> Option<(i32, i32, i32, i32)> {
    if hwnd.0.is_null() {
        return None;
    }
    let mut rect = RECT::default();
    unsafe {
        GetWindowRect(hwnd, &mut rect).ok()?;
    }
    Some((rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top))
}

/// 返回工作区（不含任务栏）物理像素：(left, top, right, bottom)
pub fn work_area(hwnd: HWND) -> (i32, i32, i32, i32) {
    unsafe {
        let monitor = if hwnd.0.is_null() {
            MonitorFromWindow(HWND(std::ptr::null_mut()), MONITOR_DEFAULTTONEAREST)
        } else {
            MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
        };
        let mut info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        if GetMonitorInfoW(monitor, &mut info).as_bool() {
            let r = info.rcWork;
            (r.left, r.top, r.right, r.bottom)
        } else {
            (0, 0, 1920, 1080)
        }
    }
}

pub fn cursor_pos() -> (i32, i32) {
    let mut pt = POINT::default();
    unsafe {
        let _ = GetCursorPos(&mut pt);
    }
    (pt.x, pt.y)
}

pub fn begin_capture(hwnd: HWND) {
    if !hwnd.0.is_null() {
        unsafe {
            SetCapture(hwnd);
        }
    }
}

pub fn end_capture() {
    unsafe {
        let _ = ReleaseCapture();
    }
}

/// Unix 秒 → 本地时间 (年, 月, 日, 时, 分)
pub fn local_civil_from_epoch(epoch: i64) -> (i32, u32, u32, u32, u32) {
    use windows::Win32::Foundation::FILETIME;
    if epoch <= 0 {
        return (0, 1, 1, 0, 0);
    }
    let ticks = (epoch as u64 + 11_644_473_600) * 10_000_000;
    let ft = FILETIME {
        dwLowDateTime: ticks as u32,
        dwHighDateTime: (ticks >> 32) as u32,
    };
    let mut local = FILETIME::default();
    let mut st = windows::Win32::Foundation::SYSTEMTIME::default();
    unsafe {
        if FileTimeToLocalFileTime(&ft, &mut local).is_err() {
            return (0, 1, 1, 0, 0);
        }
        if FileTimeToSystemTime(&local, &mut st).is_err() {
            return (0, 1, 1, 0, 0);
        }
    }
    (st.wYear as i32, st.wMonth as u32, st.wDay as u32, st.wHour as u32, st.wMinute as u32)
}

/// 本地时间 → Unix 秒
pub fn epoch_from_local(year: i32, month: u32, day: u32, hour: u32, minute: u32) -> i64 {
    use windows::Win32::Foundation::{FILETIME, SYSTEMTIME};
    let st = SYSTEMTIME {
        wYear: year as u16,
        wMonth: month as u16,
        wDay: day as u16,
        wHour: hour as u16,
        wMinute: minute as u16,
        wSecond: 0,
        wMilliseconds: 0,
        wDayOfWeek: 0,
    };
    let mut ft = FILETIME::default();
    let mut utc = FILETIME::default();
    unsafe {
        if SystemTimeToFileTime(&st, &mut ft).is_err() {
            return 0;
        }
        if LocalFileTimeToFileTime(&ft, &mut utc).is_err() {
            return 0;
        }
    }
    let ticks = ((utc.dwHighDateTime as u64) << 32) | utc.dwLowDateTime as u64;
    (ticks / 10_000_000) as i64 - 11_644_473_600
}

unsafe extern "system" fn note_subclass_proc(
    hwnd: HWND,
    msg: u32,
    wparam: WPARAM,
    lparam: LPARAM,
    _id: usize,
    _data: usize,
) -> LRESULT {
    match msg {
        WM_NCHITTEST_MSG => {
            let screen_x = (lparam.0 & 0xFFFF) as i16 as i32;
            let screen_y = ((lparam.0 >> 16) & 0xFFFF) as i16 as i32;
            let mut client = POINT { x: screen_x, y: screen_y };
            let _ = windows::Win32::Graphics::Gdi::ScreenToClient(hwnd, &mut client);
            let mut rect = RECT::default();
            let _ = GetClientRect(hwnd, &mut rect);
            let scale = dpi_for(hwnd) as f32 / 96.0;
            let grip_w = (TITLE_GRIP_WIDTH as f32 * scale) as i32;
            let bar_h = (TITLE_BAR_HEIGHT as f32 * scale) as i32;
            let corner = (RESIZE_CORNER as f32 * scale) as i32;

            if is_note_collapsed(hwnd) {
                let expand_w = (28.0 * scale) as i32;
                if client.x >= rect.right - expand_w {
                    return LRESULT(HTCLIENT_HIT as isize);
                }
                return LRESULT(HTCAPTION_HIT as isize);
            }
            if client.y >= 0 && client.y < bar_h && client.x >= 0 && client.x < grip_w {
                return LRESULT(HTCAPTION_HIT as isize);
            }
            if client.x >= rect.right - corner && client.y >= rect.bottom - corner {
                return LRESULT(HTBOTTOMRIGHT_HIT as isize);
            }
            return LRESULT(HTCLIENT_HIT as isize);
        }
        WM_NCLBUTTONDBLCLK_MSG => {
            queue_collapse(hwnd);
            return LRESULT(0);
        }
        WM_EXITSIZEMOVE_MSG => {
            queue_geometry(hwnd);
            return LRESULT(0);
        }
        WM_CLOSE_MSG => {
            queue_collapse(hwnd);
            return LRESULT(0);
        }
        _ => {}
    }
    DefSubclassProc(hwnd, msg, wparam, lparam)
}

/// NotesPanel 窗口的 Win32 子类化：顶部区域作为 HTCAPTION 让标题栏可拖动，
/// WM_CLOSE 拦截不销毁窗口（只是隐藏，让 Slint 侧可以 toggle 回来）。
/// EntryUi（边缘胶囊）和 NoteCard 不需要此 proc。
unsafe extern "system" fn panel_subclass_proc(
    hwnd: HWND,
    msg: u32,
    wparam: WPARAM,
    lparam: LPARAM,
    _id: usize,
    _data: usize,
) -> LRESULT {
    match msg {
        WM_NCHITTEST_MSG => {
            let mut rect = RECT::default();
            let _ = GetClientRect(hwnd, &mut rect);
            let scale = dpi_for(hwnd) as f32 / 96.0;
            let bar_h = (TITLE_BAR_HEIGHT as f32 * scale) as i32;

            let screen_x = (lparam.0 & 0xFFFF) as i16 as i32;
            let screen_y = ((lparam.0 >> 16) & 0xFFFF) as i16 as i32;
            let mut client = POINT { x: screen_x, y: screen_y };
            let _ = windows::Win32::Graphics::Gdi::ScreenToClient(hwnd, &mut client);

            // 顶部 36dp 条带（可在 slint NotesPanel 里绘制了标题栏后再调整高度）
            if client.y >= 0 && client.y < bar_h {
                return LRESULT(HTCAPTION_HIT as isize);
            }
            return LRESULT(HTCLIENT_HIT as isize);
        }
        WM_CLOSE_MSG => {
            // 关闭按钮 → 隐藏面板而不是销毁，让 toggle_panel() 可以重新显示
            let _ = slint::invoke_from_event_loop(|| {
                crate::ui_runtime::set_panel_visible(false);
            });
            return LRESULT(0);
        }
        _ => {}
    }
    DefSubclassProc(hwnd, msg, wparam, lparam)
}
