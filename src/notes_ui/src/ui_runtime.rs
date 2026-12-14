// ─────────────────────────────────────────────────────────────────────────────
// ui_runtime.rs — 侧笺方案 Slint 运行时
//
//   1. 独立 Slint 事件循环线程（winit + software），一个进程内多窗口；
//   2. 入口 / 待办面板 / 每张便签各自独立窗口，几何由 Rust 计算后 Win32 落位；
//   3. 便签拖拽与缩放交给 Win32 命中测试，结束后由本模块吸附、归档、持久化；
//   4. 所有 C++ 调用经 invoke_from_event_loop 投递，绝不跨线程触碰 Slint 对象。
// ─────────────────────────────────────────────────────────────────────────────

use std::cell::RefCell;
use std::collections::HashMap;
use std::ffi::{c_char, c_void, CString};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use slint::{ComponentHandle, ModelRc, SharedString, VecModel};

use crate::protocol::*;
use crate::i18n;

slint::include_modules!();

pub type ActionCallbackFn = extern "C" fn(*mut c_void, *const c_char);

const ENTRY_SIZE_DIP: f32 = 56.0;
const PANEL_WIDTH_DIP: f32 = 340.0;
const PANEL_HEIGHT_DIP: f32 = 588.0;
const NOTE_WIDTH_DIP: f32 = 300.0;
const NOTE_HEIGHT_DIP: f32 = 360.0;
const TAB_WIDTH_DIP: f32 = 156.0;
const TAB_HEIGHT_DIP: f32 = 30.0;
const DOCK_EDGE_DIP: f32 = 28.0;
const DOCK_TOP_DIP: f32 = 96.0;
const TAB_GAP_DIP: f32 = 8.0;

static ACTION_CB: Mutex<Option<(ActionCallbackFn, usize)>> = Mutex::new(None);
static STARTED: AtomicBool = AtomicBool::new(false);
static STOPPED: AtomicBool = AtomicBool::new(false);
static PANEL_VISIBLE: AtomicBool = AtomicBool::new(false);

#[derive(Default, Clone)]
struct Shared {
    lang: String,
    theme: String,
    scale: f32,
    entry_top: i32,
    entry_visible: bool,
    panel_visible: bool,
    tab: i32,
    filter: i32,
    show_lines: bool,
    reminders_enabled: bool,
    default_remind: i32,
    todos: Vec<TodoDto>,
    notes: Vec<NoteDto>,
    picker_id: String,
    picker_epoch: i64,
    reminder_id: String,
    reminder_minutes: i32,
}

fn shared() -> &'static Mutex<Shared> {
    static SHARED: OnceLock<Mutex<Shared>> = OnceLock::new();
    SHARED.get_or_init(|| Mutex::new(Shared::default()))
}

fn with_shared<R>(f: impl FnOnce(&mut Shared) -> R) -> R {
    let mut guard = shared().lock().unwrap_or_else(|e| e.into_inner());
    f(&mut guard)
}

fn scale_of(s: &Shared) -> f32 {
    if s.scale > 0.2 {
        s.scale
    } else {
        1.0
    }
}

// ── 线程内 UI 句柄 ──────────────────────────────────────────────────────────

struct EntryRuntime {
    ui: EntryUi,
    hwnd: isize,
    top: i32,
}

struct PanelRuntime {
    ui: NotesPanel,
    hwnd: isize,
}

struct NoteRuntime {
    ui: NoteCard,
    hwnd: isize,
    x: i32,
    y: i32,
    expanded_w: i32,
    expanded_h: i32,
    collapsed: bool,
    docked: bool,
    side: String,
    slot: i32,
    title: String,
    content: String,
    favorite: bool,
}

thread_local! {
    static ENTRY: RefCell<Option<EntryRuntime>> = const { RefCell::new(None) };
    static PANEL: RefCell<Option<PanelRuntime>> = const { RefCell::new(None) };
    static NOTES: RefCell<HashMap<String, NoteRuntime>> = RefCell::new(HashMap::new());
}

fn with_panel<R>(f: impl FnOnce(&PanelRuntime) -> R) -> Option<R> {
    PANEL.with(|slot| slot.borrow().as_ref().map(f))
}

fn with_entry<R>(f: impl FnOnce(&EntryRuntime) -> R) -> Option<R> {
    ENTRY.with(|slot| slot.borrow().as_ref().map(f))
}

fn with_note<R>(id: &str, f: impl FnOnce(&NoteRuntime) -> R) -> Option<R> {
    NOTES.with(|map| map.borrow().get(id).map(f))
}

fn note_id_for_hwnd(hwnd: isize) -> Option<String> {
    NOTES.with(|map| {
        map.borrow()
            .iter()
            .find(|(_, note)| note.hwnd == hwnd)
            .map(|(id, _)| id.clone())
    })
}

pub fn emit_action(value: serde_json::Value) {
    let payload = value.to_string();
    let callback = ACTION_CB.lock().ok().and_then(|guard| *guard);
    if let Some((func, user_data)) = callback {
        if let Ok(payload) = CString::new(payload) {
            func(user_data as *mut c_void, payload.as_ptr());
        }
    }
}

// ── 初始化与事件循环 ────────────────────────────────────────────────────────

pub fn init_runtime(cb: ActionCallbackFn, user_data: usize) -> bool {
    if STARTED.load(Ordering::Acquire) {
        return true;
    }
    if STOPPED.load(Ordering::Acquire) {
        return false;
    }
    if let Ok(mut guard) = ACTION_CB.lock() {
        *guard = Some((cb, user_data));
    }
    let (tx, rx) = mpsc::sync_channel::<bool>(1);
    let spawned = thread::Builder::new()
        .name("Tools3000-NotesSlint".to_string())
        .spawn(move || slint_thread_main(tx));
    if spawned.is_err() {
        return false;
    }
    rx.recv_timeout(Duration::from_secs(8)).unwrap_or(false)
        && STARTED.load(Ordering::Acquire)
}

fn slint_thread_main(ready: mpsc::SyncSender<bool>) {
    use slint::winit_030::winit::platform::windows::{
        EventLoopBuilderExtWindows, WindowAttributesExtWindows,
    };

    let mut el_builder = slint::winit_030::winit::event_loop::EventLoop::<
        slint::winit_030::SlintEvent,
    >::with_user_event();
    el_builder.with_any_thread(true);
    let selector = slint::BackendSelector::new()
        .backend_name("winit".to_string())
        // femtovg：GPU 加速向量渲染，兼容 transparent 窗口且不产软件渲染的边缘白边/文字乱码
        .renderer_name("femtovg".to_string())
        .with_winit_event_loop_builder(el_builder)
        .with_winit_window_attributes_hook(|mut attrs| {
            // 所有便签类窗口均为无边框工具窗口：不抢占前台、跳过任务栏、无装饰、透明背景
            // （Slint 组件声明了 frame:false，此处再显式关闭 decorations 双保险，避免 winit
            //  在 Windows 上为 transparent 窗口残留 WS_CAPTION 顶部白边）
            attrs = attrs
                .with_transparent(true)
                .with_decorations(false)
                .with_skip_taskbar(true)
                .with_active(false);
            if let Some(hints) = crate::win32_host::current_create_hints() {
                attrs = attrs.with_active(hints.active);
                if let Some((x, y, w, h)) = hints.initial_rect {
                    attrs = attrs
                        .with_position(slint::winit_030::winit::dpi::PhysicalPosition::new(x, y))
                        .with_inner_size(slint::winit_030::winit::dpi::PhysicalSize::new(w, h));
                }
            }
            attrs
        });

    if selector.select().is_err() {
        let _ = ready.send(false);
        return;
    }

    STARTED.store(true, Ordering::Release);
    let _ = ready.send(true);
    let _ = slint::run_event_loop();

    NOTES.with(|map| map.borrow_mut().clear());
    PANEL.with(|slot| {
        let _ = slot.borrow_mut().take();
    });
    ENTRY.with(|slot| {
        let _ = slot.borrow_mut().take();
    });
}

// ── 主题与文案 ──────────────────────────────────────────────────────────────

struct Palette {
    window_bg: u32,
    card_bg: u32,
    header_bg: u32,
    hover_bg: u32,
    text_primary: u32,
    text_secondary: u32,
    text_muted: u32,
    border: u32,
    accent: u32,
    danger: u32,
    rule: u32,
    chip_bg: u32,
}

fn palette_for(theme: &str) -> Palette {
    match theme {
        "cloud" => Palette {
            window_bg: 0xfff6f4ee,
            card_bg: 0xfffffdf8,
            header_bg: 0xffefece3,
            hover_bg: 0x08000000,
            text_primary: 0xff2c2a26,
            text_secondary: 0xff6b675f,
            text_muted: 0xff8b8579,
            border: 0xffded9cd,
            accent: 0xff3f6fd8,
            danger: 0xffc0392b,
            rule: 0x12000000,
            chip_bg: 0x08000000,
        },
        "rain" => Palette {
            window_bg: 0xff16202b,
            card_bg: 0xff1e2b38,
            header_bg: 0xff24323f,
            hover_bg: 0x10ffffff,
            text_primary: 0xffe8f0f8,
            text_secondary: 0xff9fb2c4,
            text_muted: 0xff71879b,
            border: 0xff2f4050,
            accent: 0xff58a6ff,
            danger: 0xffff7b72,
            rule: 0x14ffffff,
            chip_bg: 0x0effffff,
        },
        "amber" => Palette {
            window_bg: 0xfffbf3d9,
            card_bg: 0xfffffaea,
            header_bg: 0xfff3e7c4,
            hover_bg: 0x08000000,
            text_primary: 0xff3a3220,
            text_secondary: 0xff7a6c4a,
            text_muted: 0xff9a8c68,
            border: 0xffe3d3a8,
            accent: 0xffb8860b,
            danger: 0xffb23b2e,
            rule: 0x12000000,
            chip_bg: 0x08000000,
        },
        _ => Palette {
            window_bg: 0xff1a1c20,
            card_bg: 0xff232529,
            header_bg: 0xff2a2d33,
            hover_bg: 0x12ffffff,
            text_primary: 0xffeef0f4,
            text_secondary: 0xffa9aeb8,
            text_muted: 0xff7d838d,
            border: 0xff383c44,
            accent: 0xff7fb2ff,
            danger: 0xfff07178,
            rule: 0x16ffffff,
            chip_bg: 0x10ffffff,
        },
    }
}

fn color(value: u32) -> slint::Color {
    slint::Color::from_argb_u8(
        ((value >> 24) & 0xff) as u8,
        ((value >> 16) & 0xff) as u8,
        ((value >> 8) & 0xff) as u8,
        (value & 0xff) as u8,
    )
}

fn apply_theme(g: &NotesTheme, theme: &str) {
    let p = palette_for(theme);
    g.set_window_bg(color(p.window_bg));
    g.set_card_bg(color(p.card_bg));
    g.set_header_bg(color(p.header_bg));
    g.set_hover_bg(color(p.hover_bg));
    g.set_text_primary(color(p.text_primary));
    g.set_text_secondary(color(p.text_secondary));
    g.set_text_muted(color(p.text_muted));
    g.set_border(color(p.border));
    g.set_accent(color(p.accent));
    g.set_danger(color(p.danger));
    g.set_rule(color(p.rule));
    g.set_chip_bg(color(p.chip_bg));
}

fn apply_strings(g: &NotesStrings, lang: &str) {
    g.set_app_title(crate::i18n::extra(lang, "app_title").into());
    g.set_tab_todos(crate::i18n::tr(lang, "notes.tabTodos").into());
    g.set_tab_notes(crate::i18n::tr(lang, "notes.tabNotes").into());
    g.set_new_note(crate::i18n::tr(lang, "notes.newNote").into());
    g.set_new_todo(crate::i18n::tr(lang, "notes.newTodo").into());
    g.set_add(crate::i18n::tr(lang, "common.add").into());
    g.set_delete(crate::i18n::tr(lang, "common.delete").into());
    g.set_done(crate::i18n::tr(lang, "common.done").into());
    g.set_save(crate::i18n::tr(lang, "common.save").into());
    g.set_cancel(crate::i18n::tr(lang, "common.cancel").into());
    g.set_close(crate::i18n::tr(lang, "common.close").into());
    g.set_confirm(crate::i18n::tr(lang, "common.confirm").into());
    g.set_untitled(crate::i18n::tr(lang, "notes.untitledNote").into());
    g.set_empty_todos(crate::i18n::tr(lang, "notes.emptyTodos").into());
    g.set_empty_notes(crate::i18n::tr(lang, "notes.emptyNotes").into());
    g.set_empty_preview(crate::i18n::tr(lang, "notes.emptyPreview").into());
    g.set_todo_placeholder(crate::i18n::tr(lang, "notes.todoPlaceholder").into());
    g.set_title_placeholder(crate::i18n::tr(lang, "notes.titlePlaceholder").into());
    g.set_content_placeholder(crate::i18n::tr(lang, "notes.contentPlaceholder").into());
    g.set_due(crate::i18n::tr(lang, "notes.dueAt").into());
    g.set_remind(crate::i18n::tr(lang, "notes.remind").into());
    g.set_overdue(crate::i18n::tr(lang, "notes.overdue").into());
    g.set_board_all(crate::i18n::tr(lang, "notes.boardAll").into());
    g.set_board_today(crate::i18n::tr(lang, "notes.boardToday").into());
    g.set_board_overdue(crate::i18n::tr(lang, "notes.boardOverdue").into());
    g.set_board_important(crate::i18n::tr(lang, "notes.boardImportant").into());
    g.set_board_done(crate::i18n::tr(lang, "notes.boardDone").into());
    g.set_mark_important(crate::i18n::tr(lang, "notes.markImportant").into());
    g.set_pick_date(crate::i18n::extra(lang, "pick_date").into());
    g.set_clear_date(crate::i18n::extra(lang, "clear_date").into());
    g.set_settings(crate::i18n::extra(lang, "settings").into());
    g.set_theme(crate::i18n::extra(lang, "theme").into());
    g.set_show_lines(crate::i18n::extra(lang, "show_lines").into());
    g.set_reminders_enabled(crate::i18n::tr(lang, "notes.remindersEnabled").into());
    g.set_today(crate::i18n::extra(lang, "today").into());
    g.set_tomorrow(crate::i18n::extra(lang, "tomorrow").into());
    g.set_day_after(crate::i18n::extra(lang, "day_after").into());
    g.set_next_week(crate::i18n::extra(lang, "next_week").into());
    g.set_theme_graphite(crate::i18n::extra(lang, "theme_graphite").into());
    g.set_theme_cloud(crate::i18n::extra(lang, "theme_cloud").into());
    g.set_theme_rain(crate::i18n::extra(lang, "theme_rain").into());
    g.set_theme_amber(crate::i18n::extra(lang, "theme_amber").into());
    g.set_collapse_hint(crate::i18n::extra(lang, "collapse").into());
    g.set_expand_hint(crate::i18n::extra(lang, "expand").into());
    g.set_favorite_hint(crate::i18n::extra(lang, "favorite").into());
}

fn is_dark_theme(theme: &str) -> bool {
    !matches!(theme, "cloud" | "amber")
}

fn refresh_all_themes() {
    let (theme, lang) = with_shared(|s| (s.theme.clone(), s.lang.clone()));
    let dark = is_dark_theme(&theme);
    with_entry(|e| apply_theme(&e.ui.global::<NotesTheme>(), &theme));
    with_panel(|p| {
        apply_theme(&p.ui.global::<NotesTheme>(), &theme);
        apply_strings(&p.ui.global::<NotesStrings>(), &lang);
        p.ui.set_dark_theme(dark);
    });
    NOTES.with(|map| {
        for note in map.borrow().values() {
            apply_theme(&note.ui.global::<NotesTheme>(), &theme);
            apply_strings(&note.ui.global::<NotesStrings>(), &lang);
            note.ui.set_dark_theme(dark);
        }
    });
}

// ── 对外接口 ────────────────────────────────────────────────────────────────

pub fn apply_state(payload_json: &str) -> bool {
    if !STARTED.load(Ordering::Acquire) {
        return false;
    }
    let payload: NotesStatePayload = serde_json::from_str(payload_json).unwrap_or_default();
    slint::invoke_from_event_loop(move || apply_state_on_ui(payload)).is_ok()
}

pub fn toggle_panel() -> bool {
    if !STARTED.load(Ordering::Acquire) {
        return false;
    }
    let next = !PANEL_VISIBLE.load(Ordering::Acquire);
    set_panel_visible(next);
    next
}

pub fn set_panel_visible(visible: bool) {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    let _ = slint::invoke_from_event_loop(move || {
        with_shared(|s| s.panel_visible = visible);
        ensure_panel();
        update_panel_visibility(visible, true);
        if visible {
            if let Some(panel) = with_panel(|p| p.hwnd) {
                PANEL_VISIBLE.store(true, Ordering::Release);
                crate::win32_host::focus_window(windows::Win32::Foundation::HWND(
                    panel as *mut c_void,
                ));
            }
        } else {
            PANEL_VISIBLE.store(false, Ordering::Release);
        }
        emit_action(serde_json::json!({"action": "panel_visibility", "visible": visible}));
    });
}

pub fn is_panel_visible() -> bool {
    PANEL_VISIBLE.load(Ordering::Acquire)
}

pub fn show_entry() {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    let _ = slint::invoke_from_event_loop(|| {
        with_shared(|s| s.entry_visible = true);
        ensure_entry();
    });
}

pub fn shutdown_runtime() {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    STOPPED.store(true, Ordering::Release);
    let _ = slint::invoke_from_event_loop(|| {
        NOTES.with(|map| {
            for note in map.borrow().values() {
                let hwnd = windows::Win32::Foundation::HWND(note.hwnd as *mut c_void);
                crate::win32_host::hide_native(hwnd);
            }
        });
        if let Some(p) = with_panel(|p| p.hwnd) {
            crate::win32_host::hide_native(windows::Win32::Foundation::HWND(p as *mut c_void));
        }
        if let Some(e) = with_entry(|e| e.hwnd) {
            crate::win32_host::hide_native(windows::Win32::Foundation::HWND(e as *mut c_void));
        }
        slint::quit_event_loop().ok();
    });
    STARTED.store(false, Ordering::Release);
    PANEL_VISIBLE.store(false, Ordering::Release);
}

// ── 状态应用 ────────────────────────────────────────────────────────────────

fn apply_state_on_ui(payload: NotesStatePayload) {
    let scale = if payload.scale > 0.2 { payload.scale } else { 1.0 };
    with_shared(|s| {
        s.lang = payload.lang.clone();
        s.theme = payload.theme.clone();
        s.scale = scale;
        s.entry_top = payload.entry_top;
        s.entry_visible = payload.entry_visible;
        s.panel_visible = payload.panel_visible;
        s.tab = payload.tab;
        s.show_lines = payload.settings.show_lines;
        s.reminders_enabled = payload.settings.reminders_enabled;
        s.default_remind = payload.settings.default_remind_before_minutes;
        s.todos = payload.todos.clone();
        s.notes = payload.notes.clone();
    });

    ensure_entry();
    ensure_panel();
    reconcile_notes(&payload.notes);
    refresh_all_themes();
    rebuild_panel_models();
    position_entry();
    update_panel_visibility(payload.panel_visible, payload.panel_visible);
    update_entry_badge();
}

fn work_area() -> (i32, i32, i32, i32) {
    let hwnd = with_panel(|p| p.hwnd)
        .or_else(|| with_entry(|e| e.hwnd))
        .unwrap_or(0);
    crate::win32_host::work_area(windows::Win32::Foundation::HWND(hwnd as *mut c_void))
}

fn ensure_entry() {
    let visible = with_shared(|s| s.entry_visible);
    if !visible {
        if let Some(hwnd) = with_entry(|e| e.hwnd) {
            crate::win32_host::hide_native(windows::Win32::Foundation::HWND(hwnd as *mut c_void));
        }
        return;
    }
    if with_entry(|_| ()).is_some() {
        if let Some(hwnd) = with_entry(|e| e.hwnd) {
            crate::win32_host::show_native(
                windows::Win32::Foundation::HWND(hwnd as *mut c_void),
                false,
            );
        }
        return;
    }

    let Ok(ui) = EntryUi::new() else { return };
    wire_entry(&ui);
    let theme = with_shared(|s| s.theme.clone());
    let lang = with_shared(|s| s.lang.clone());
    apply_theme(&ui.global::<NotesTheme>(), &theme);
    apply_strings(&ui.global::<NotesStrings>(), &lang);
    if ui.show().is_err() {
        return;
    }
    let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) else {
        return;
    };
    crate::win32_host::install_panel_hooks(hwnd);
    let top = with_shared(|s| s.entry_top);
    ENTRY.with(|slot| {
        *slot.borrow_mut() = Some(EntryRuntime {
            ui,
            hwnd: hwnd.0 as isize,
            top,
        });
    });
    position_entry();
    update_entry_badge();
}

fn position_entry() {
    let (left, top, right, bottom) = work_area();
    let scale = with_shared(|s| scale_of(s));
    let size = (ENTRY_SIZE_DIP * scale).round() as i32;
    let mut entry_top = with_shared(|s| s.entry_top);
    if entry_top < 0 {
        entry_top = top + (bottom - top - size) / 2;
    }
    entry_top = entry_top.clamp(top, (bottom - size).max(top));
    let x = right - size - (4.0 * scale) as i32;
    with_entry(|e| {
        crate::win32_host::apply_rect(
            windows::Win32::Foundation::HWND(e.hwnd as *mut c_void),
            x,
            entry_top,
            size,
            size,
        );
    });
    ENTRY.with(|slot| {
        if let Some(entry) = slot.borrow_mut().as_mut() {
            entry.top = entry_top;
        }
    });
    let _ = left;
}

fn update_entry_badge() {
    let count = with_shared(|s| s.todos.iter().filter(|t| !t.done).count());
    let text = if count > 99 {
        "99+".to_string()
    } else {
        count.to_string()
    };
    with_entry(|e| {
        e.ui.set_pending_count(count as i32);
        e.ui.set_badge_text(SharedString::from(text));
    });
}

fn ensure_panel() {
    if with_panel(|_| ()).is_some() {
        return;
    }
    let Ok(ui) = NotesPanel::new() else { return };
    wire_panel(&ui);
    let theme = with_shared(|s| s.theme.clone());
    let lang = with_shared(|s| s.lang.clone());
    apply_theme(&ui.global::<NotesTheme>(), &theme);
    apply_strings(&ui.global::<NotesStrings>(), &lang);
    ui.set_dark_theme(is_dark_theme(&theme));
    if ui.show().is_err() {
        return;
    }
    let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) else {
        return;
    };
    crate::win32_host::install_panel_hooks(hwnd);
    PANEL.with(|slot| {
        *slot.borrow_mut() = Some(PanelRuntime {
            ui,
            hwnd: hwnd.0 as isize,
        });
    });
    position_panel();
}

fn position_panel() {
    let (left, top, right, bottom) = work_area();
    let scale = with_shared(|s| scale_of(s));
    let width = (PANEL_WIDTH_DIP * scale).round() as i32;
    let height = (PANEL_HEIGHT_DIP * scale).round() as i32;
    let x = right - width - (10.0 * scale) as i32;
    let entry_top = with_entry(|e| e.top).unwrap_or(top + 100);
    let y = (entry_top - (40.0 * scale) as i32)
        .clamp(top + (8.0 * scale) as i32, (bottom - height - (8.0 * scale) as i32).max(top));
    with_panel(|p| {
        crate::win32_host::apply_rect(
            windows::Win32::Foundation::HWND(p.hwnd as *mut c_void),
            x,
            y,
            width,
            height,
        );
    });
    let _ = left;
}

fn update_panel_visibility(visible: bool, focus: bool) {
    let Some(hwnd) = with_panel(|p| p.hwnd) else {
        return;
    };
    let hwnd = windows::Win32::Foundation::HWND(hwnd as *mut c_void);
    if visible {
        position_panel();
        crate::win32_host::show_native(hwnd, false);
        if focus {
            crate::win32_host::focus_window(hwnd);
        }
        PANEL_VISIBLE.store(true, Ordering::Release);
    } else {
        crate::win32_host::hide_native(hwnd);
        PANEL_VISIBLE.store(false, Ordering::Release);
    }
}

// ── 便签窗口对账 ────────────────────────────────────────────────────────────

fn reconcile_notes(notes: &[NoteDto]) {
    let active: Vec<&NoteDto> = notes
        .iter()
        .filter(|n| n.deleted_at == 0 && !n.archived)
        .collect();
    let active_ids: Vec<String> = active.iter().map(|n| n.id.clone()).collect();

    // 删除已经不存在的便签窗口
    let stale: Vec<String> = NOTES.with(|map| {
        map.borrow()
            .keys()
            .filter(|id| !active_ids.contains(id))
            .cloned()
            .collect()
    });
    for id in stale {
        NOTES.with(|map| {
            if let Some(note) = map.borrow_mut().remove(&id) {
                let hwnd = windows::Win32::Foundation::HWND(note.hwnd as *mut c_void);
                crate::win32_host::hide_native(hwnd);
                crate::win32_host::forget_note(hwnd);
            }
        });
    }

    let (left, top, right, _bottom) = work_area();
    let scale = with_shared(|s| scale_of(s));
    let mut index = 0;
    for note in active {
        if with_note(&note.id, |_| ()).is_some() {
            update_note_content(note);
            index += 1;
            continue;
        }
        let Ok(ui) = NoteCard::new() else { continue };
        wire_note(&ui, &note.id);
        let theme = with_shared(|s| s.theme.clone());
        let lang = with_shared(|s| s.lang.clone());
        let show_lines = with_shared(|s| s.show_lines);
        apply_theme(&ui.global::<NotesTheme>(), &theme);
        apply_strings(&ui.global::<NotesStrings>(), &lang);
        ui.set_dark_theme(is_dark_theme(&theme));
        ui.set_show_lines(show_lines);
        ui.set_note_title(SharedString::from(note.title.clone()));
        ui.set_note_content(SharedString::from(note.content.clone()));
        ui.set_blocks(ModelRc::new(VecModel::from(crate::markdown::render(
            &note.content,
        ))));
        ui.set_favorite(note.favorite);
        ui.set_collapsed(note.collapsed);
        if ui.show().is_err() {
            continue;
        }
        let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) else {
            continue;
        };
        crate::win32_host::install_note_hooks(hwnd);

        let expanded_w = if note.width > 40 {
            note.width
        } else {
            (NOTE_WIDTH_DIP * scale).round() as i32
        };
        let expanded_h = if note.height > 40 {
            note.height
        } else {
            (NOTE_HEIGHT_DIP * scale).round() as i32
        };
        let x = if note.x >= 0 {
            note.x
        } else {
            right - expanded_w - (60.0 * scale) as i32
        };
        let y = if note.y >= 0 {
            note.y
        } else {
            top + (120.0 * scale) as i32 + index * 30
        };
        let side = if note.dock_side.is_empty() {
            "right".to_string()
        } else {
            note.dock_side.clone()
        };
        // 默认 collapsed=true：避免首次 seed 时 NotesStore 历史数据瞬间弹出一堆大窗口，
        // 先以书签条形态 show，用户在面板点"打开便签"时再 expand。
        let should_collapse = true;
        let runtime = NoteRuntime {
            ui,
            hwnd: hwnd.0 as isize,
            x,
            y,
            expanded_w,
            expanded_h,
            collapsed: should_collapse,
            docked: note.docked,
            side,
            slot: note.dock_slot,
            title: note.title.clone(),
            content: note.content.clone(),
            favorite: note.favorite,
        };
        NOTES.with(|map| {
            map.borrow_mut().insert(note.id.clone(), runtime);
        });
        crate::win32_host::set_note_collapsed(hwnd, should_collapse);
        apply_note_geometry(&note.id, x, y, expanded_w, expanded_h, should_collapse);
        index += 1;
    }
    relayout_docks();
    let _ = left;
}

fn update_note_content(note: &NoteDto) {
    with_note(&note.id, |n| {
        n.ui.set_note_title(SharedString::from(note.title.clone()));
        n.ui.set_note_content(SharedString::from(note.content.clone()));
        n.ui.set_favorite(note.favorite);
        n.ui.set_show_lines(with_shared(|s| s.show_lines));
        set_markdown_blocks(&n.ui, &note.content);
    });
}

fn set_markdown_blocks(ui: &NoteCard, content: &str) {
    let blocks = crate::markdown::render(content);
    ui.set_blocks(ModelRc::new(VecModel::from(blocks)));
}

fn apply_note_geometry(id: &str, x: i32, y: i32, w: i32, h: i32, collapsed: bool) {
    let scale = with_shared(|s| scale_of(s));
    let (fx, fy, fw, fh) = if collapsed {
        (
            x,
            y,
            (TAB_WIDTH_DIP * scale).round() as i32,
            (TAB_HEIGHT_DIP * scale).round() as i32,
        )
    } else {
        (x, y, w, h)
    };
    with_note(id, |n| {
        n.ui.set_collapsed(collapsed);
        crate::win32_host::apply_rect(
            windows::Win32::Foundation::HWND(n.hwnd as *mut c_void),
            fx,
            fy,
            fw,
            fh,
        );
        crate::win32_host::set_note_collapsed(
            windows::Win32::Foundation::HWND(n.hwnd as *mut c_void),
            collapsed,
        );
    });
    NOTES.with(|map| {
        if let Some(n) = map.borrow_mut().get_mut(id) {
            n.collapsed = collapsed;
            n.x = fx;
            n.y = fy;
            if !collapsed {
                n.expanded_w = w;
                n.expanded_h = h;
            }
        }
    });
}

fn relayout_docks() {
    let (left, top, right, _bottom) = work_area();
    let scale = with_shared(|s| scale_of(s));
    let tab_w = (TAB_WIDTH_DIP * scale).round() as i32;
    let tab_h = (TAB_HEIGHT_DIP * scale).round() as i32;
    let gap = (TAB_GAP_DIP * scale).round() as i32;
    let base_y = top + (DOCK_TOP_DIP * scale).round() as i32;

    let mut lanes: HashMap<String, Vec<(i32, String)>> = HashMap::new();
    NOTES.with(|map| {
        for (id, note) in map.borrow().iter() {
            if note.docked && note.collapsed {
                lanes
                    .entry(note.side.clone())
                    .or_default()
                    .push((note.y, id.clone()));
            }
        }
    });
    for (side, mut items) in lanes {
        items.sort_by_key(|(y, _)| *y);
        for (index, (_, id)) in items.iter().enumerate() {
            let x = if side == "left" {
                left
            } else {
                right - tab_w
            };
            let y = base_y + index as i32 * (tab_h + gap);
            with_note(id, |n| {
                crate::win32_host::apply_rect(
                    windows::Win32::Foundation::HWND(n.hwnd as *mut c_void),
                    x,
                    y,
                    tab_w,
                    tab_h,
                );
            });
            NOTES.with(|map| {
                if let Some(n) = map.borrow_mut().get_mut(id) {
                    n.x = x;
                    n.y = y;
                    n.slot = index as i32;
                }
            });
        }
    }
}

// ── 便签几何事件（Win32 子类化回调投递） ────────────────────────────────────

pub fn process_pending_geometry() {
    let pending = crate::win32_host::take_pending_geometry();
    for raw in pending {
        let hwnd = windows::Win32::Foundation::HWND(raw as *mut c_void);
        let Some(id) = note_id_for_hwnd(raw) else { continue };
        let Some((x, y, w, h)) = crate::win32_host::window_rect(hwnd) else {
            continue;
        };
        let scale = with_shared(|s| scale_of(s));
        let (left, _top, right, _bottom) = work_area();
        let edge = (DOCK_EDGE_DIP * scale).round() as i32;
        let (stored_w, stored_h, was_collapsed) = with_note(&id, |n| {
            (n.expanded_w, n.expanded_h, n.collapsed)
        })
        .unwrap_or((w, h, false));

        let resized = !was_collapsed && ((w - stored_w).abs() > 4 || (h - stored_h).abs() > 4);
        if resized {
            NOTES.with(|map| {
                if let Some(n) = map.borrow_mut().get_mut(&id) {
                    n.x = x;
                    n.y = y;
                    n.expanded_w = w;
                    n.expanded_h = h;
                }
            });
            emit_layout(&id);
            continue;
        }

        let dock_side = if x + w >= right - edge {
            Some("right")
        } else if x <= left + edge {
            Some("left")
        } else {
            None
        };

        if let Some(side) = dock_side {
            NOTES.with(|map| {
                if let Some(n) = map.borrow_mut().get_mut(&id) {
                    n.docked = true;
                    n.side = side.to_string();
                    n.x = x;
                    n.y = y;
                }
            });
            let (w2, h2) = with_note(&id, |n| (n.expanded_w, n.expanded_h)).unwrap_or((w, h));
            apply_note_geometry(&id, x, y, w2, h2, true);
            relayout_docks();
        } else {
            let was_docked = with_note(&id, |n| n.docked).unwrap_or(false);
            NOTES.with(|map| {
                if let Some(n) = map.borrow_mut().get_mut(&id) {
                    n.docked = false;
                    n.x = x;
                    n.y = y;
                }
            });
            if was_docked {
                let (w2, h2) = with_note(&id, |n| (n.expanded_w, n.expanded_h)).unwrap_or((w, h));
                apply_note_geometry(&id, x, y, w2, h2, false);
            }
        }
        emit_layout(&id);
    }
}

pub fn process_pending_collapse() {
    for raw in crate::win32_host::take_pending_collapse() {
        let Some(id) = note_id_for_hwnd(raw) else { continue };
        let collapsed = with_note(&id, |n| n.collapsed).unwrap_or(false);
        if collapsed {
            expand_note(&id);
        } else {
            collapse_note(&id);
        }
    }
}

fn collapse_note(id: &str) {
    let (left, _top, right, _bottom) = work_area();
    let scale = with_shared(|s| scale_of(s));
    let edge = (DOCK_EDGE_DIP * scale).round() as i32;
    let Some((x, y, w, h, _docked, side)) = with_note(id, |n| {
        (n.x, n.y, n.expanded_w, n.expanded_h, n.docked, n.side.clone())
    }) else {
        return;
    };
    let near_right = x + w >= right - edge;
    let near_left = x <= left + edge;
    let (docked, side) = if near_right {
        (true, "right".to_string())
    } else if near_left {
        (true, "left".to_string())
    } else {
        (false, side)
    };
    NOTES.with(|map| {
        if let Some(n) = map.borrow_mut().get_mut(id) {
            n.docked = docked;
            n.side = side;
        }
    });
    apply_note_geometry(id, x, y, w, h, true);
    relayout_docks();
    emit_layout(id);
}

fn expand_note(id: &str) {
    let (left, top, right, bottom) = work_area();
    let scale = with_shared(|s| scale_of(s));
    let Some((mut x, mut y, w, h)) =
        with_note(id, |n| (n.x, n.y, n.expanded_w, n.expanded_h))
    else {
        return;
    };
    if x + w >= right - (DOCK_EDGE_DIP * scale) as i32 {
        x = right - w - (12.0 * scale) as i32;
    } else if x <= left + (DOCK_EDGE_DIP * scale) as i32 {
        x = left + (12.0 * scale) as i32;
    }
    y = y.clamp(top, (bottom - h).max(top));
    NOTES.with(|map| {
        if let Some(n) = map.borrow_mut().get_mut(id) {
            n.docked = false;
            n.x = x;
            n.y = y;
        }
    });
    apply_note_geometry(id, x, y, w, h, false);
    emit_layout(id);
    with_note(id, |n| {
        crate::win32_host::focus_window(windows::Win32::Foundation::HWND(
            n.hwnd as *mut c_void,
        ));
    });
}

fn emit_layout(id: &str) {
    let Some((x, y, w, h, docked, side, slot, collapsed)) = with_note(id, |n| {
        (
            n.x,
            n.y,
            n.expanded_w,
            n.expanded_h,
            n.docked,
            n.side.clone(),
            n.slot,
            n.collapsed,
        )
    }) else {
        return;
    };
    emit_action(serde_json::json!({
        "action": "note_layout",
        "id": id,
        "x": x,
        "y": y,
        "w": w,
        "h": h,
        "docked": docked,
        "dockSide": side,
        "dockSlot": slot,
        "collapsed": collapsed,
    }));
}

// ── 面板模型 ────────────────────────────────────────────────────────────────

fn now_epoch() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

fn truncate(text: &str, limit: usize) -> String {
    let plain = text.replace('\r', " ").replace('\n', " ");
    let trimmed = plain.split_whitespace().collect::<Vec<_>>().join(" ");
    let mut chars = trimmed.chars();
    let mut out: String = chars.by_ref().take(limit).collect();
    if chars.next().is_some() {
        out.push('…');
    }
    out
}

fn rebuild_panel_models() {
    let (lang, filter, tab, todos, show_lines, theme_index) = with_shared(|s| {
        (
            s.lang.clone(),
            s.filter,
            s.tab,
            s.todos.clone(),
            s.show_lines,
            theme_index_for(&s.theme),
        )
    });
    let now = now_epoch();
    let (ty, tm, td, _, _) = crate::win32_host::local_civil_from_epoch(now);
    let day_start = crate::win32_host::epoch_from_local(ty, tm, td, 0, 0);
    let day_end = day_start + 86_400;

    let pending: Vec<&TodoDto> = todos.iter().filter(|t| !t.done).collect();
    let counts = [
        todos.len(),
        pending
            .iter()
            .filter(|t| t.due_at >= day_start && t.due_at < day_end)
            .count(),
        pending
            .iter()
            .filter(|t| t.due_at > 0 && t.due_at < now)
            .count(),
        pending.iter().filter(|t| t.important).count(),
        todos.iter().filter(|t| t.done).count(),
    ];

    let mut rows: Vec<TodoRow> = Vec::new();
    for todo in todos.iter() {
        let keep = match filter {
            1 => !todo.done && todo.due_at >= day_start && todo.due_at < day_end,
            2 => !todo.done && todo.due_at > 0 && todo.due_at < now,
            3 => !todo.done && todo.important,
            4 => todo.done,
            _ => true,
        };
        if !keep {
            continue;
        }
        rows.push(TodoRow {
            id: todo.id.clone().into(),
            title: todo.title.clone().into(),
            due_label: {
                let label = i18n::due_label(&lang, todo.due_at, now);
                if label.is_empty() {
                    i18n::tr(&lang, "notes.dueAt").into()
                } else {
                    SharedString::from(label)
                }
            },
            remind_label: i18n::remind_label(&lang, todo.remind_before_minutes).into(),
            overdue: !todo.done && todo.due_at > 0 && todo.due_at < now,
            important: todo.important,
            done: todo.done,
        });
    }

    let labels = [
        i18n::tr(&lang, "notes.boardAll"),
        i18n::tr(&lang, "notes.boardToday"),
        i18n::tr(&lang, "notes.boardOverdue"),
        i18n::tr(&lang, "notes.boardImportant"),
        i18n::tr(&lang, "notes.boardDone"),
    ];
    let chips: Vec<FilterChip> = labels
        .iter()
        .enumerate()
        .map(|(index, label)| FilterChip {
            id: index as i32,
            label: SharedString::from(format!("{label} {}", counts[index])),
            count: counts[index] as i32,
        })
        .collect();

    let notes_rows: Vec<NoteRow> = with_shared(|s| s.notes.clone())
        .into_iter()
        .filter(|n| n.deleted_at == 0 && !n.archived)
        .map(|n| {
            let title = if n.title.trim().is_empty() {
                i18n::tr(&lang, "notes.untitledNote").to_string()
            } else {
                n.title.clone()
            };
            let excerpt = if n.content.trim().is_empty() {
                i18n::tr(&lang, "notes.emptyPreview").to_string()
            } else {
                truncate(&n.content, 48)
            };
            NoteRow {
                id: n.id.into(),
                title: title.into(),
                excerpt: excerpt.into(),
                favorite: n.favorite,
            }
        })
        .collect();

    let summary = i18n::pending_summary(&lang, pending.len());
    let reminder_options: Vec<ReminderOption> = [0, 5, 10, 30, 60, 1440]
        .iter()
        .map(|m| ReminderOption {
            minutes: *m,
            label: i18n::remind_label(&lang, *m).into(),
        })
        .collect();

    with_panel(|p| {
        p.ui.set_todos(ModelRc::new(VecModel::from(rows)));
        p.ui.set_filters(ModelRc::new(VecModel::from(chips)));
        p.ui.set_note_items(ModelRc::new(VecModel::from(notes_rows)));
        p.ui.set_reminder_options(ModelRc::new(VecModel::from(reminder_options)));
        p.ui.set_pending_summary(SharedString::from(summary));
        p.ui.set_filter(filter);
        p.ui.set_tab(tab);
        p.ui.set_show_lines(show_lines);
        p.ui.set_theme_index(theme_index);
    });
    update_entry_badge();
    NOTES.with(|map| {
        for note in map.borrow().values() {
            note.ui.set_show_lines(show_lines);
        }
    });
}

fn theme_index_for(theme: &str) -> i32 {
    match theme {
        "cloud" => 1,
        "rain" => 2,
        "amber" => 3,
        _ => 0,
    }
}

fn theme_name_for(index: i32) -> &'static str {
    match index {
        1 => "cloud",
        2 => "rain",
        3 => "amber",
        _ => "graphite",
    }
}

// ── 便签编辑与保存 ──────────────────────────────────────────────────────────

struct SaveMsg {
    id: String,
    title: String,
    content: String,
}

fn save_sender() -> &'static mpsc::Sender<SaveMsg> {
    static TX: OnceLock<mpsc::Sender<SaveMsg>> = OnceLock::new();
    TX.get_or_init(|| {
        let (tx, rx) = mpsc::channel::<SaveMsg>();
        thread::Builder::new()
            .name("Tools3000-NotesSave".to_string())
            .spawn(move || save_worker(rx))
            .ok();
        tx
    })
}

fn save_worker(rx: mpsc::Receiver<SaveMsg>) {
    loop {
        let Ok(first) = rx.recv() else { break };
        let mut pending: HashMap<String, (String, String)> = HashMap::new();
        pending.insert(first.id, (first.title, first.content));
        let deadline = Instant::now() + Duration::from_millis(450);
        loop {
            let now = Instant::now();
            if now >= deadline {
                break;
            }
            match rx.recv_timeout(deadline - now) {
                Ok(msg) => {
                    pending.insert(msg.id, (msg.title, msg.content));
                }
                Err(mpsc::RecvTimeoutError::Timeout) => break,
                Err(mpsc::RecvTimeoutError::Disconnected) => {
                    flush_saves(pending);
                    return;
                }
            }
        }
        flush_saves(pending);
    }
}

fn flush_saves(pending: HashMap<String, (String, String)>) {
    for (id, (title, content)) in pending {
        emit_action(serde_json::json!({
            "action": "update_note",
            "id": id,
            "title": title,
            "content": content,
        }));
    }
}

fn schedule_save(id: &str, title: &str, content: &str) {
    let _ = save_sender().send(SaveMsg {
        id: id.to_string(),
        title: title.to_string(),
        content: content.to_string(),
    });
}

// ── 事件接线 ────────────────────────────────────────────────────────────────

fn wire_entry(ui: &EntryUi) {
    ui.on_activate(|| {
        let next = !PANEL_VISIBLE.load(Ordering::Acquire);
        set_panel_visible(next);
    });
    ui.on_secondary(|| {
        emit_action(serde_json::json!({"action": "create_note"}));
    });
}

fn wire_panel(ui: &NotesPanel) {
    ui.on_close_requested(|| set_panel_visible(false));
    ui.on_new_note_requested(|| {
        emit_action(serde_json::json!({"action": "create_note"}));
    });
    ui.on_new_todo_requested(|text| {
        let title = text.trim().to_string();
        if title.is_empty() {
            return;
        }
        with_panel(|p| p.ui.set_draft(SharedString::default()));
        let remind = with_shared(|s| {
            if s.default_remind >= 0 {
                s.default_remind
            } else {
                10
            }
        });
        emit_action(serde_json::json!({
            "action": "add_todo",
            "title": title,
            "tags": [],
            "dueAt": 0,
            "remindBeforeMinutes": remind,
            "important": false,
        }));
    });
    ui.on_open_note(|id| {
        let id = id.to_string();
        match with_note(&id, |n| n.collapsed) {
            Some(true) => expand_note(&id),
            Some(false) => {
                if let Some(hwnd) = with_note(&id, |n| n.hwnd) {
                    crate::win32_host::focus_window(windows::Win32::Foundation::HWND(
                        hwnd as *mut c_void,
                    ));
                }
            }
            None => {}
        }
        set_panel_visible(false);
    });
    ui.on_delete_note(|id| {
        emit_action(serde_json::json!({"action": "delete_note", "id": id.to_string()}));
    });
    ui.on_toggle_done(|id, done| {
        let id = id.to_string();
        with_shared(|s| {
            if let Some(todo) = s.todos.iter_mut().find(|t| t.id == id) {
                todo.done = done;
            }
        });
        emit_action(serde_json::json!({
            "action": "set_todo_done",
            "id": id,
            "done": done,
        }));
        rebuild_panel_models();
    });
    ui.on_edit_todo(|id, text| {
        let id = id.to_string();
        let title = text.to_string();
        let snapshot = with_shared(|s| {
            if let Some(todo) = s.todos.iter_mut().find(|t| t.id == id) {
                todo.title = title.clone();
                Some(todo.clone())
            } else {
                None
            }
        });
        if let Some(todo) = snapshot {
            emit_todo_update(&todo);
        }
    });
    ui.on_toggle_important(|id| {
        let id = id.to_string();
        let snapshot = with_shared(|s| {
            if let Some(todo) = s.todos.iter_mut().find(|t| t.id == id) {
                todo.important = !todo.important;
                Some(todo.clone())
            } else {
                None
            }
        });
        if let Some(todo) = snapshot {
            emit_todo_update(&todo);
        }
        rebuild_panel_models();
    });
    ui.on_delete_todo(|id| {
        emit_action(serde_json::json!({"action": "delete_todo", "id": id.to_string()}));
    });
    ui.on_set_filter(|index| {
        with_shared(|s| s.filter = index);
        with_panel(|p| p.ui.set_filter(index));
        rebuild_panel_models();
    });
    ui.on_set_tab(|index| {
        with_shared(|s| s.tab = index);
        with_panel(|p| p.ui.set_tab(index));
    });

    ui.on_open_picker(|id| open_picker(&id));
    ui.on_picker_shift(|days, minutes| shift_picker(days as i64, minutes as i64));
    ui.on_picker_quick(|kind| quick_picker(kind));
    ui.on_picker_clear(|| commit_picker(0));
    ui.on_picker_confirm(|| {
        let value = with_shared(|s| s.picker_epoch);
        commit_picker(value);
    });
    ui.on_picker_cancel(|| {
        with_panel(|p| p.ui.set_picker_open(false));
    });

    ui.on_open_reminder(|id| {
        let id = id.to_string();
        let minutes = with_shared(|s| {
            s.todos
                .iter()
                .find(|t| t.id == id)
                .map(|t| t.remind_before_minutes)
                .unwrap_or(10)
        });
        with_shared(|s| {
            s.reminder_id = id;
            s.reminder_minutes = minutes;
        });
        with_panel(|p| {
            p.ui.set_reminder_current(minutes);
            p.ui.set_reminder_open(true);
        });
    });
    ui.on_pick_reminder(|minutes| {
        let id = with_shared(|s| s.reminder_id.clone());
        if id.is_empty() {
            return;
        }
        let snapshot = with_shared(|s| {
            if let Some(todo) = s.todos.iter_mut().find(|t| t.id == id) {
                todo.remind_before_minutes = minutes;
                Some(todo.clone())
            } else {
                None
            }
        });
        if let Some(todo) = snapshot {
            emit_todo_update(&todo);
        }
        with_panel(|p| p.ui.set_reminder_open(false));
        rebuild_panel_models();
    });

    ui.on_open_settings(|| {
        with_panel(|p| p.ui.set_settings_open(true));
    });
    ui.on_close_settings(|| {
        with_panel(|p| p.ui.set_settings_open(false));
    });
    ui.on_set_theme(|index| {
        let name = theme_name_for(index);
        with_shared(|s| s.theme = name.to_string());
        with_panel(|p| p.ui.set_theme_index(index));
        refresh_all_themes();
        emit_action(serde_json::json!({"action": "set_theme", "theme": name}));
    });
    ui.on_toggle_lines(|enabled| {
        with_shared(|s| s.show_lines = enabled);
        with_panel(|p| p.ui.set_show_lines(enabled));
        NOTES.with(|map| {
            for note in map.borrow().values() {
                note.ui.set_show_lines(enabled);
            }
        });
        emit_action(serde_json::json!({"action": "set_setting", "showLines": enabled}));
    });
    ui.on_toggle_reminders(|enabled| {
        with_shared(|s| s.reminders_enabled = enabled);
        with_panel(|p| p.ui.set_reminders_enabled(enabled));
        emit_action(serde_json::json!({"action": "set_setting", "remindersEnabled": enabled}));
    });
}

fn emit_todo_update(todo: &TodoDto) {
    emit_action(serde_json::json!({
        "action": "update_todo",
        "id": todo.id,
        "title": todo.title,
        "tags": todo.tags,
        "dueAt": todo.due_at,
        "remindBeforeMinutes": todo.remind_before_minutes,
        "important": todo.important,
        "done": todo.done,
    }));
}

fn open_picker(id: &str) {
    let (due, _remind) = with_shared(|s| {
        s.todos
            .iter()
            .find(|t| t.id == id)
            .map(|t| (t.due_at, t.remind_before_minutes))
            .unwrap_or((0, 10))
    });
    let fallback = next_evening();
    let epoch = if due > 0 { due } else { fallback };
    with_shared(|s| {
        s.picker_id = id.to_string();
        s.picker_epoch = epoch;
    });
    refresh_picker();
    with_panel(|p| p.ui.set_picker_open(true));
}

fn next_evening() -> i64 {
    let now = now_epoch();
    let (y, m, d, h, _min) = crate::win32_host::local_civil_from_epoch(now);
    if h < 18 {
        crate::win32_host::epoch_from_local(y, m, d, 18, 0)
    } else {
        crate::win32_host::epoch_from_local(y, m, d, 9, 0) + 86_400
    }
}

fn shift_picker(days: i64, minutes: i64) {
    let value = with_shared(|s| s.picker_epoch);
    if value <= 0 {
        return;
    }
    let next = (value + days * 86_400 + minutes * 60).max(0);
    with_shared(|s| s.picker_epoch = next);
    refresh_picker();
}

fn quick_picker(kind: i32) {
    let now = now_epoch();
    let (y, m, d, _, _) = crate::win32_host::local_civil_from_epoch(now);
    let value = match kind {
        0 => {
            let evening = crate::win32_host::epoch_from_local(y, m, d, 18, 0);
            if evening > now {
                evening
            } else {
                evening + 86_400
            }
        }
        1 => crate::win32_host::epoch_from_local(y, m, d, 9, 0) + 86_400,
        2 => crate::win32_host::epoch_from_local(y, m, d, 9, 0) + 2 * 86_400,
        _ => {
            let weekday = weekday_index(now);
            let add = if weekday == 1 { 7 } else { (8 - weekday) % 7 };
            crate::win32_host::epoch_from_local(y, m, d, 9, 0) + add.max(1) as i64 * 86_400
        }
    };
    with_shared(|s| s.picker_epoch = value);
    refresh_picker();
}

fn weekday_index(epoch: i64) -> i64 {
    // 1970-01-01 为周四；用本地日期近似，仅用于「下周一」推算
    let (y, m, d, _, _) = crate::win32_host::local_civil_from_epoch(epoch);
    let days = crate::win32_host::epoch_from_local(y, m, d, 0, 0) / 86_400;
    (days + 4).rem_euclid(7)
}

fn refresh_picker() {
    let epoch = with_shared(|s| s.picker_epoch);
    let (y, m, d, h, min) = crate::win32_host::local_civil_from_epoch(epoch);
    let date_text = format!("{y:04}-{m:02}-{d:02}");
    let time_text = format!("{h:02}:{min:02}");
    with_panel(|p| {
        p.ui.set_picker_date_text(SharedString::from(date_text));
        p.ui.set_picker_time_text(SharedString::from(time_text));
    });
}

fn commit_picker(epoch: i64) {
    let id = with_shared(|s| s.picker_id.clone());
    if id.is_empty() {
        return;
    }
    let snapshot = with_shared(|s| {
        if let Some(todo) = s.todos.iter_mut().find(|t| t.id == id) {
            todo.due_at = epoch;
            Some(todo.clone())
        } else {
            None
        }
    });
    if let Some(todo) = snapshot {
        emit_todo_update(&todo);
    }
    with_shared(|s| s.picker_id.clear());
    with_panel(|p| p.ui.set_picker_open(false));
    rebuild_panel_models();
}

fn wire_note(ui: &NoteCard, id: &str) {
    let note_id = id.to_string();
    ui.on_title_edited({
        let note_id = note_id.clone();
        move |text| {
            let value = text.to_string();
            let (title, content) = NOTES.with(|map| {
                if let Some(note) = map.borrow_mut().get_mut(&note_id) {
                    note.title = value.clone();
                    (note.title.clone(), note.content.clone())
                } else {
                    (value.clone(), String::new())
                }
            });
            schedule_save(&note_id, &title, &content);
        }
    });
    ui.on_content_edited({
        let note_id = note_id.clone();
        move |text| {
            let value = text.to_string();
            let (title, content) = NOTES.with(|map| {
                if let Some(note) = map.borrow_mut().get_mut(&note_id) {
                    note.content = value.clone();
                    (note.title.clone(), note.content.clone())
                } else {
                    (String::new(), value.clone())
                }
            });
            schedule_save(&note_id, &title, &content);
            with_note(&note_id, |n| set_markdown_blocks(&n.ui, &content));
        }
    });
    ui.on_collapse_requested({
        let note_id = note_id.clone();
        move || collapse_note(&note_id)
    });
    ui.on_expand_requested({
        let note_id = note_id.clone();
        move || expand_note(&note_id)
    });
    ui.on_delete_requested({
        let note_id = note_id.clone();
        move || {
            emit_action(serde_json::json!({"action": "delete_note", "id": note_id}));
        }
    });
    ui.on_favorite_requested({
        let note_id = note_id.clone();
        move || {
            let next = NOTES.with(|map| {
                if let Some(note) = map.borrow_mut().get_mut(&note_id) {
                    note.favorite = !note.favorite;
                    note.ui.set_favorite(note.favorite);
                    note.favorite
                } else {
                    false
                }
            });
            emit_action(serde_json::json!({
                "action": "toggle_favorite",
                "id": note_id,
                "favorite": next,
            }));
        }
    });
}
