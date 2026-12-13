// ─────────────────────────────────────────────────────────────────────────────
// ui_runtime.rs — Slint 启动器运行时（Slint 线程 / C++ 主线程双向编排）
//
//   1. 独立 Slint 事件循环线程，winit + software 渲染，零 WebView2；
//   2. 网格几何（列数/单元格/像素坐标）全部在此计算，界面层只渲染；
//   3. 图标 base64 PNG → RGBA → slint::Image，按路径缓存；
//   4. 所有 C++ 调用经 invoke_from_event_loop 投递，绝不跨线程触碰 Slint 对象。
// ─────────────────────────────────────────────────────────────────────────────

use std::cell::RefCell;
use std::collections::HashMap;
use std::ffi::{c_char, c_void, CString};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Mutex, OnceLock};
use std::thread;
use std::time::Duration;

use base64::Engine as _;
use slint::{
    ComponentHandle, Image, ModelRc, Rgba8Pixel, SharedPixelBuffer, SharedString, VecModel,
};

use crate::i18n;
use crate::protocol::*;

slint::include_modules!();

pub type ActionCallbackFn = extern "C" fn(*mut c_void, *const c_char);

// ── 网格几何常量（与 WebView2 版 CSS 视觉一致） ─────────────────────────────
const GRID_PAD: f32 = 14.0;
const GRID_GAP: f32 = 8.0;
const GRID_MIN_CELL: f32 = 88.0;
const GRID_ROW_H: f32 = 84.0;
const DRAG_THRESHOLD: f32 = 6.0;

static ACTION_CB: Mutex<Option<(ActionCallbackFn, usize)>> = Mutex::new(None);
static STARTED: AtomicBool = AtomicBool::new(false);
static SHUTTING_DOWN: AtomicBool = AtomicBool::new(false);
static VISIBLE: AtomicBool = AtomicBool::new(false);
static SEARCH_MODE: AtomicBool = AtomicBool::new(false);
static SHOWN_ONCE: AtomicBool = AtomicBool::new(false);

thread_local! {
    static UI: RefCell<Option<Launcher>> = RefCell::new(None);
    static ICON_CACHE: RefCell<HashMap<String, Option<Image>>> = RefCell::new(HashMap::new());
}

#[derive(Default, Clone)]
struct DragState {
    path: String,
    start_x: f32,
    start_y: f32,
    active: bool,
}

#[derive(Clone)]
enum RowAction {
    Calc(String),
    Url(String),
    Web(String),
    Command { command_id: String, path: String },
    App { path: String },
}

#[derive(Default)]
struct RuntimeState {
    lang: String,
    width_dip: f32,
    height_dip: f32,
    cols: i32,
    cell_w: f32,
    favorites: Vec<FavoriteDto>,
    apps: Vec<AppDto>,
    commands: Vec<CommandDto>,
    query: String,
    selected: usize,
    rows: Vec<RowAction>,
    shortcut: String,
    drag: DragState,
}

fn state() -> &'static Mutex<RuntimeState> {
    static STATE: OnceLock<Mutex<RuntimeState>> = OnceLock::new();
    STATE.get_or_init(|| Mutex::new(RuntimeState::default()))
}

fn with_state<F: FnOnce(&mut RuntimeState)>(f: F) {
    if let Ok(mut guard) = state().lock() {
        f(&mut guard);
    }
}

fn read_state<R, F: FnOnce(&RuntimeState) -> R>(f: F) -> Option<R> {
    state().lock().ok().map(|guard| f(&guard))
}

fn with_ui<F: FnOnce(&Launcher)>(f: F) {
    UI.with(|slot| {
        if let Some(ui) = slot.borrow().as_ref() {
            f(ui);
        }
    });
}

pub fn is_search_mode() -> bool {
    SEARCH_MODE.load(Ordering::Acquire)
}

pub fn is_visible() -> bool {
    VISIBLE.load(Ordering::Acquire)
}

pub fn emit_action(json: &str) {
    let callback = ACTION_CB.lock().ok().and_then(|guard| *guard);
    if let Some((func, user_data)) = callback {
        if let Ok(payload) = CString::new(json) {
            func(user_data as *mut c_void, payload.as_ptr());
        }
    }
}

// ── 初始化与线程 ────────────────────────────────────────────────────────────

pub fn init_runtime(_app_dir: &str, cb: ActionCallbackFn, user_data: usize) -> bool {
    if STARTED.load(Ordering::Acquire) {
        return true;
    }
    if let Ok(mut guard) = ACTION_CB.lock() {
        *guard = Some((cb, user_data));
    }
    let (tx, rx) = mpsc::sync_channel::<bool>(1);
    let spawned = thread::Builder::new()
        .name("Tools3000-LauncherSlint".to_string())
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

    let mut el_builder =
        slint::winit_030::winit::event_loop::EventLoop::<slint::winit_030::SlintEvent>::with_user_event();
    el_builder.with_any_thread(true);
    let selector = slint::BackendSelector::new()
        .backend_name("winit".to_string())
        .renderer_name("software".to_string())
        .with_winit_event_loop_builder(el_builder)
        .with_winit_window_attributes_hook(|mut attrs| {
            attrs = attrs
                .with_transparent(false)
                .with_decorations(false)
                .with_skip_taskbar(true);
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
    let _ = crate::win32_host::unregister_winit_raw_input_devices();

    let ui = match Launcher::new() {
        Ok(instance) => instance,
        Err(_) => {
            let _ = ready.send(false);
            return;
        }
    };
    wire_callbacks(&ui);
    UI.with(|slot| {
        *slot.borrow_mut() = Some(ui);
    });
    STARTED.store(true, Ordering::Release);
    let _ = ready.send(true);

    let _ = slint::run_event_loop();

    UI.with(|slot| {
        let _ = slot.borrow_mut().take();
    });
    ICON_CACHE.with(|cache| cache.borrow_mut().clear());
}

fn wire_callbacks(ui: &Launcher) {
    ui.on_search_requested(|| set_search_mode(true));
    ui.on_back_requested(|| set_search_mode(false));
    ui.on_escape_pressed(handle_escape);
    ui.on_close_requested(|| emit_action("{\"action\":\"hide\"}"));
    ui.on_drag_window(|| crate::win32_host::begin_window_drag());
    ui.on_select(move |delta| {
        move_selection(delta);
    });
    ui.on_select_at(move |index| {
        select_index(index.max(0) as usize);
    });
    ui.on_activate_at(move |index| {
        activate(index.max(0) as usize);
    });
    ui.on_remove_tile(move |path| {
        let payload = serde_json::json!({"action": "remove", "path": path.to_string()});
        emit_action(&payload.to_string());
    });
    ui.on_pick_requested(|| emit_action("{\"action\":\"pick\"}"));
    ui.on_open_tile(move |path| {
        open_path(path.as_str());
    });
    ui.on_query_changed(move |text| {
        let query = text.to_string();
        with_state(|st| {
            st.query = query.clone();
            if query.trim().is_empty() {
                st.apps.clear();
                st.commands.clear();
                st.rows.clear();
                st.selected = 0;
            }
        });
        if query.trim().is_empty() {
            with_ui(|ui| {
                let empty: Vec<ResultData> = Vec::new();
                ui.set_results(ModelRc::new(VecModel::from(empty)));
                ui.set_selected(0);
            });
        } else {
            let payload = serde_json::json!({"action": "search", "query": query});
            emit_action(&payload.to_string());
        }
    });
    ui.on_drag_start(move |path, x, y| {
        with_state(|st| {
            st.drag = DragState {
                path: path.to_string(),
                start_x: x,
                start_y: y,
                active: false,
            };
        });
    });
    ui.on_drag_move(move |x, y| drag_move(x, y));
    ui.on_drag_end(move |x, y| drag_end(x, y));
}

// ── 显示 / 隐藏 ─────────────────────────────────────────────────────────────

pub fn show_window(payload_json: &str) -> bool {
    if !STARTED.load(Ordering::Acquire) {
        return false;
    }
    let payload: ShowPayload = serde_json::from_str(payload_json).unwrap_or_default();
    let width_dip = if payload.width_dip > 0.0 {
        payload.width_dip
    } else {
        760.0
    };
    let height_dip = if payload.height_dip > 0.0 {
        payload.height_dip
    } else {
        470.0
    };
    let (cols, cell_w) = compute_grid(width_dip);
    let lang = payload.lang.clone();
    let shortcut = payload.shortcut.clone();

    with_state(|st| {
        st.lang = lang;
        st.shortcut = shortcut;
        st.width_dip = width_dip;
        st.height_dip = height_dip;
        st.cols = cols;
        st.cell_w = cell_w;
        st.favorites = payload.favorites.clone();
        st.query.clear();
        st.apps.clear();
        st.commands.clear();
        st.rows.clear();
        st.selected = 0;
        st.drag = DragState::default();
    });

    let scale = if payload.dpi > 0.0 { payload.dpi / 96.0 } else { 1.0 };
    let physical_w = (width_dip * scale).round() as i32;
    let physical_h = (height_dip * scale).round() as i32;
    let rect = payload.rect;
    crate::win32_host::set_create_hints(crate::win32_host::CreateWindowHints {
        active: true,
        initial_rect: Some((rect.left, rect.top, physical_w, physical_h)),
    });

    let dark = payload.dark;
    let accent = payload.accent.clone();
    let spawn_ok = slint::invoke_from_event_loop(move || {
        apply_show(dark, &accent, rect.left, rect.top, physical_w, physical_h);
    })
    .is_ok();
    if spawn_ok {
        SEARCH_MODE.store(false, Ordering::Release);
    }
    spawn_ok
}

fn apply_show(dark: bool, accent: &str, x: i32, y: i32, width_px: i32, height_px: i32) {
    with_ui(|ui| {
        apply_theme(ui, dark, accent);
        apply_strings(ui);
        ui.set_search_mode(false);
        ui.set_query("".into());
        let empty: Vec<ResultData> = Vec::new();
        ui.set_results(ModelRc::new(VecModel::from(empty)));
        ui.set_selected(0);
        ui.set_drag_active(false);
        ui.set_drag_path("".into());
        ui.set_hover_col(-1);
        ui.set_hover_row(-1);
        apply_tiles_on(ui);

        let _ = ui.show();
        if !SHOWN_ONCE.swap(true, Ordering::AcqRel) {
            if let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) {
                crate::win32_host::install_shell_hooks(hwnd);
                crate::win32_host::apply_rect(hwnd, x, y, width_px, height_px);
                crate::win32_host::ensure_topmost(hwnd);
                crate::win32_host::focus_window(hwnd);
            }
        } else if let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) {
            crate::win32_host::apply_rect(hwnd, x, y, width_px, height_px);
            crate::win32_host::ensure_topmost(hwnd);
            crate::win32_host::focus_window(hwnd);
        }
    });
    VISIBLE.store(true, Ordering::Release);
}

pub fn hide_window() {
    VISIBLE.store(false, Ordering::Release);
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    let _ = slint::invoke_from_event_loop(|| {
        with_ui(|ui| {
            if let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) {
                crate::win32_host::hide_native(hwnd);
            }
            let _ = ui.hide();
        });
    });
}

pub fn focus_window() {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    let _ = slint::invoke_from_event_loop(|| {
        with_ui(|ui| {
            if let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) {
                crate::win32_host::ensure_topmost(hwnd);
                crate::win32_host::focus_window(hwnd);
            }
        });
    });
}

pub fn shutdown_runtime() {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    SHUTTING_DOWN.store(true, Ordering::Release);
    let _ = slint::invoke_from_event_loop(|| {
        with_ui(|ui| {
            if let Some(hwnd) = crate::win32_host::extract_hwnd(ui.window()) {
                crate::win32_host::hide_native(hwnd);
            }
            let _ = ui.hide();
        });
        slint::quit_event_loop().ok();
    });
    STARTED.store(false, Ordering::Release);
    VISIBLE.store(false, Ordering::Release);
}

// ── 收藏项与几何 ────────────────────────────────────────────────────────────

fn compute_grid(width_dip: f32) -> (i32, f32) {
    let board_w = (width_dip - GRID_PAD * 2.0).max(GRID_MIN_CELL);
    let cols = (((board_w + GRID_GAP) / (GRID_MIN_CELL + GRID_GAP)).floor() as i32).max(1);
    let cell_w = ((board_w - (cols as f32 - 1.0) * GRID_GAP) / cols as f32).max(1.0);
    (cols, cell_w)
}

fn cell_origin(col: i32, row: i32, cell_w: f32) -> (f32, f32) {
    (
        GRID_PAD + col as f32 * (cell_w + GRID_GAP),
        GRID_PAD + row as f32 * (GRID_ROW_H + GRID_GAP),
    )
}

fn cell_from_point(st: &RuntimeState, x: f32, y: f32) -> (i32, i32) {
    let cols = st.cols.max(1);
    let cell_w = if st.cell_w > 1.0 { st.cell_w } else { GRID_MIN_CELL };
    let col = (((x - GRID_PAD) / (cell_w + GRID_GAP)).floor() as i32).clamp(0, cols - 1);
    let row = (((y - GRID_PAD) / (GRID_ROW_H + GRID_GAP)).floor() as i32).max(0);
    (col, row)
}

fn cell_key(col: i32, row: i32) -> String {
    format!("{col}:{row}")
}

/// 与 WebView2 版前端一致：优先保留合法坐标，其余按行优先填补空位。
fn normalize_positions(items: &[FavoriteDto], cols: i32) -> (Vec<(i32, i32)>, bool) {
    let cols = cols.max(1);
    let mut occupied: std::collections::HashSet<String> = std::collections::HashSet::new();
    let mut result: Vec<(i32, i32)> = vec![(-1, -1); items.len()];
    let mut deferred: Vec<usize> = Vec::new();
    let mut changed = false;

    for (index, item) in items.iter().enumerate() {
        let col = item.col;
        let row = item.row;
        let valid = col >= 0 && col < cols && row >= 0 && !occupied.contains(&cell_key(col, row));
        if valid {
            occupied.insert(cell_key(col, row));
            result[index] = (col, row);
        } else {
            deferred.push(index);
            if item.col != -1 || item.row != -1 {
                changed = true;
            }
        }
    }

    let mut row = 0;
    for index in deferred {
        let mut placed = false;
        while row < 4000 && !placed {
            for col in 0..cols {
                if occupied.contains(&cell_key(col, row)) {
                    continue;
                }
                occupied.insert(cell_key(col, row));
                result[index] = (col, row);
                placed = true;
                changed = true;
                break;
            }
            if !placed {
                row += 1;
            }
        }
    }
    (result, changed)
}

fn letter_for(name: &str) -> String {
    name.trim().chars().next().map(|c| c.to_uppercase().to_string()).unwrap_or_default()
}

fn refresh_tiles() {
    with_ui(apply_tiles_on);
}

fn apply_tiles_on(ui: &Launcher) {
    let mut layout_changed = false;
    let mut tiles: Vec<TileData> = Vec::new();

    with_state(|st| {
        let (positions, changed) = normalize_positions(&st.favorites, st.cols);
        layout_changed = changed;
        if changed {
            for (index, position) in positions.iter().enumerate() {
                st.favorites[index].col = position.0;
                st.favorites[index].row = position.1;
            }
        }
        let cell_w = if st.cell_w > 1.0 { st.cell_w } else { GRID_MIN_CELL };
        tiles.reserve(st.favorites.len());
        for favorite in &st.favorites {
            let (x, y) = cell_origin(favorite.col, favorite.row, cell_w);
            let icon = icon_for(&favorite.path, &favorite.icon);
            let has_icon = icon.is_some();
            tiles.push(TileData {
                name: SharedString::from(favorite.name.as_str()),
                path: SharedString::from(favorite.path.as_str()),
                icon: icon.unwrap_or_default(),
                letter: SharedString::from(letter_for(&favorite.name)),
                has_icon,
                x,
                y,
                w: cell_w,
                h: GRID_ROW_H,
                col: favorite.col,
                row: favorite.row,
            });
        }
    });

    ui.set_tiles(ModelRc::new(VecModel::from(tiles)));

    if layout_changed {
        let mut items = Vec::new();
        with_state(|st| {
            for favorite in &st.favorites {
                items.push(serde_json::json!({
                    "path": favorite.path,
                    "col": favorite.col,
                    "row": favorite.row,
                }));
            }
        });
        let payload = serde_json::json!({"action": "layout", "items": items});
        emit_action(&payload.to_string());
    }
}

pub fn update_favorites(payload_json: &str) {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    let payload: FavoritesPayload = match serde_json::from_str(payload_json) {
        Ok(value) => value,
        Err(_) => return,
    };
    with_state(|st| st.favorites = payload.items);
    let _ = slint::invoke_from_event_loop(|| refresh_tiles());
}

fn icon_for(path: &str, data_url: &str) -> Option<Image> {
    if data_url.is_empty() {
        return None;
    }
    ICON_CACHE.with(|cache| {
        let mut cache = cache.borrow_mut();
        if let Some(cached) = cache.get(path) {
            return cached.clone();
        }
        let decoded = decode_icon(data_url);
        cache.insert(path.to_string(), decoded.clone());
        decoded
    })
}

fn decode_icon(data_url: &str) -> Option<Image> {
    let payload = data_url.split(',').nth(1).unwrap_or("");
    if payload.is_empty() {
        return None;
    }
    let bytes = base64::engine::general_purpose::STANDARD
        .decode(payload)
        .ok()?;
    let decoder = png::Decoder::new(std::io::Cursor::new(bytes));
    let mut reader = decoder.read_info().ok()?;
    let mut buffer = vec![0u8; reader.output_buffer_size()];
    let info = reader.next_frame(&mut buffer).ok()?;
    let (width, height) = (info.width, info.height);
    if width == 0 || height == 0 {
        return None;
    }
    let pixel_count = (width as usize) * (height as usize);
    let mut rgba = vec![0u8; pixel_count * 4];
    match info.color_type {
        png::ColorType::Rgba => {
            if buffer.len() < pixel_count * 4 {
                return None;
            }
            rgba.copy_from_slice(&buffer[..pixel_count * 4]);
        }
        png::ColorType::Rgb => {
            if buffer.len() < pixel_count * 3 {
                return None;
            }
            for index in 0..pixel_count {
                rgba[index * 4] = buffer[index * 3];
                rgba[index * 4 + 1] = buffer[index * 3 + 1];
                rgba[index * 4 + 2] = buffer[index * 3 + 2];
                rgba[index * 4 + 3] = 255;
            }
        }
        png::ColorType::Grayscale => {
            if buffer.len() < pixel_count {
                return None;
            }
            for index in 0..pixel_count {
                let value = buffer[index];
                rgba[index * 4] = value;
                rgba[index * 4 + 1] = value;
                rgba[index * 4 + 2] = value;
                rgba[index * 4 + 3] = 255;
            }
        }
        png::ColorType::GrayscaleAlpha => {
            if buffer.len() < pixel_count * 2 {
                return None;
            }
            for index in 0..pixel_count {
                let value = buffer[index * 2];
                rgba[index * 4] = value;
                rgba[index * 4 + 1] = value;
                rgba[index * 4 + 2] = value;
                rgba[index * 4 + 3] = buffer[index * 2 + 1];
            }
        }
        png::ColorType::Indexed => return None,
    }
    let pixels = SharedPixelBuffer::<Rgba8Pixel>::clone_from_slice(&rgba, width, height);
    Some(Image::from_rgba8(pixels))
}

// ── 搜索 ────────────────────────────────────────────────────────────────────

pub fn update_results(payload_json: &str) {
    if !STARTED.load(Ordering::Acquire) {
        return;
    }
    let payload: SearchPayload = match serde_json::from_str(payload_json) {
        Ok(value) => value,
        Err(_) => return,
    };
    with_state(|st| {
        st.apps = payload.apps;
        st.commands = payload.commands;
        if !payload.query.is_empty() {
            st.query = payload.query;
        }
    });
    let _ = slint::invoke_from_event_loop(|| {
        apply_results();
    });
}

fn apply_results() {
    let Some((lang, query, commands, apps)) =
        read_state(|st| (st.lang.clone(), st.query.clone(), st.commands.clone(), st.apps.clone()))
    else {
        return;
    };
    let trimmed = query.trim().to_string();
    let mut rows: Vec<ResultData> = Vec::new();
    let mut actions: Vec<RowAction> = Vec::new();

    if !trimmed.is_empty() {
        if let Some(value) = evaluate_expression(&trimmed) {
            rows.push(ResultData {
                kind: SharedString::from("calc"),
                title: SharedString::from(format_number(value)),
                subtitle: SharedString::from(i18n::tr(&lang, "calcCopy")),
            });
            actions.push(RowAction::Calc(format_number(value)));
        }
        if looks_like_url(&trimmed) {
            let url = if trimmed.to_ascii_lowercase().starts_with("http") {
                trimmed.clone()
            } else {
                format!("https://{trimmed}")
            };
            rows.push(ResultData {
                kind: SharedString::from("url"),
                title: SharedString::from(trimmed.as_str()),
                subtitle: SharedString::from(i18n::tr(&lang, "openUrl")),
            });
            actions.push(RowAction::Url(url));
        }
        for command in &commands {
            let subtitle = if command.command_hint.is_empty() {
                i18n::tr(&lang, "groupCommands").to_string()
            } else {
                command.command_hint.clone()
            };
            rows.push(ResultData {
                kind: SharedString::from("command"),
                title: SharedString::from(command.name.as_str()),
                subtitle: SharedString::from(subtitle),
            });
            actions.push(RowAction::Command {
                command_id: command.command_id.clone(),
                path: command.path.clone(),
            });
        }
        for app in &apps {
            rows.push(ResultData {
                kind: SharedString::from("app"),
                title: SharedString::from(app.name.as_str()),
                subtitle: SharedString::from(app.path.as_str()),
            });
            actions.push(RowAction::App {
                path: app.path.clone(),
            });
        }
        let web_title = i18n::tr(&lang, "webSearch").replace("{{query}}", &trimmed);
        rows.push(ResultData {
            kind: SharedString::from("web"),
            title: SharedString::from(web_title),
            subtitle: SharedString::from(i18n::tr(&lang, "webHint")),
        });
        actions.push(RowAction::Web(format!(
            "https://www.bing.com/search?q={}",
            percent_encode(&trimmed)
        )));
    }

    with_state(|st| {
        st.rows = actions;
        st.selected = 0;
    });

    with_ui(|ui| {
        ui.set_results(ModelRc::new(VecModel::from(rows)));
        ui.set_selected(0);
    });
}

fn select_index(index: usize) {
    let len = read_state(|st| st.rows.len()).unwrap_or(0);
    if len == 0 {
        return;
    }
    let clamped = index.min(len - 1);
    with_state(|st| st.selected = clamped);
    with_ui(|ui| ui.set_selected(clamped as i32));
}

fn move_selection(delta: i32) {
    let len = read_state(|st| st.rows.len()).unwrap_or(0);
    if len == 0 {
        return;
    }
    let next = {
        let mut guard = match state().lock() {
            Ok(guard) => guard,
            Err(_) => return,
        };
        let value = (guard.selected as i64 + delta as i64).rem_euclid(len as i64);
        guard.selected = value as usize;
        guard.selected
    };
    with_ui(|ui| ui.set_selected(next as i32));
}

fn activate(index: usize) {
    let action = read_state(|st| st.rows.get(index).cloned()).flatten();
    let Some(action) = action else {
        return;
    };
    let payload = match action {
        RowAction::Calc(text) => serde_json::json!({"action": "copy", "text": text}),
        RowAction::Url(url) | RowAction::Web(url) => {
            serde_json::json!({"action": "open_url", "url": url})
        }
        RowAction::Command { command_id, path } => serde_json::json!({
            "action": "open",
            "path": path,
            "resultType": "command",
            "commandId": command_id,
        }),
        RowAction::App { path } => serde_json::json!({
            "action": "open",
            "path": path,
            "resultType": "app",
            "commandId": "",
        }),
    };
    emit_action(&payload.to_string());
}

fn open_path(path: &str) {
    let payload = serde_json::json!({
        "action": "open",
        "path": path,
        "resultType": "app",
        "commandId": "",
    });
    emit_action(&payload.to_string());
}

fn set_search_mode(on: bool) {
    SEARCH_MODE.store(on, Ordering::Release);
    with_state(|st| {
        st.query.clear();
        st.apps.clear();
        st.commands.clear();
        st.rows.clear();
        st.selected = 0;
    });
    with_ui(|ui| {
        ui.set_search_mode(on);
        ui.set_query("".into());
        let empty: Vec<ResultData> = Vec::new();
        ui.set_results(ModelRc::new(VecModel::from(empty)));
        ui.set_selected(0);
    });
}

fn handle_escape() {
    if !SEARCH_MODE.load(Ordering::Acquire) {
        emit_action("{\"action\":\"hide\"}");
        return;
    }
    let has_query = read_state(|st| !st.query.trim().is_empty()).unwrap_or(false);
    if has_query {
        with_state(|st| {
            st.query.clear();
            st.rows.clear();
            st.selected = 0;
            st.apps.clear();
            st.commands.clear();
        });
        with_ui(|ui| {
            ui.set_query("".into());
            let empty: Vec<ResultData> = Vec::new();
            ui.set_results(ModelRc::new(VecModel::from(empty)));
            ui.set_selected(0);
        });
    } else {
        set_search_mode(false);
    }
}

pub fn handle_native_nav(delta: i32) {
    if !SEARCH_MODE.load(Ordering::Acquire) {
        return;
    }
    let _ = slint::invoke_from_event_loop(move || move_selection(delta));
}

pub fn handle_native_enter() {
    if !SEARCH_MODE.load(Ordering::Acquire) {
        return;
    }
    let _ = slint::invoke_from_event_loop(|| {
        let index = read_state(|st| st.selected).unwrap_or(0);
        activate(index);
    });
}

pub fn handle_native_escape() {
    let _ = slint::invoke_from_event_loop(handle_escape);
}

// ── 拖拽换位与外部拖入 ──────────────────────────────────────────────────────

fn drag_move(x: f32, y: f32) {
    let mut becoming_active = false;
    let mut target: Option<(String, i32, i32)> = None;

    with_state(|st| {
        if st.drag.path.is_empty() {
            return;
        }
        if !st.drag.active {
            let dx = x - st.drag.start_x;
            let dy = y - st.drag.start_y;
            if dx.abs() < DRAG_THRESHOLD && dy.abs() < DRAG_THRESHOLD {
                return;
            }
            st.drag.active = true;
            becoming_active = true;
        }
        let (col, row) = cell_from_point(st, x, y);
        target = Some((st.drag.path.clone(), col, row));
    });

    if let Some((path, col, row)) = target {
        with_ui(|ui| {
            if becoming_active {
                ui.set_drag_active(true);
            }
            ui.set_drag_path(SharedString::from(path.as_str()));
            ui.set_hover_col(col);
            ui.set_hover_row(row);
        });
    }
}

fn drag_end(x: f32, y: f32) {
    let mut path = String::new();
    let mut was_dragging = false;
    let mut target = (0, 0);

    with_state(|st| {
        path = st.drag.path.clone();
        was_dragging = st.drag.active;
        if was_dragging {
            target = cell_from_point(st, x, y);
        }
        st.drag = DragState::default();
    });

    with_ui(|ui| {
        ui.set_drag_active(false);
        ui.set_drag_path("".into());
        ui.set_hover_col(-1);
        ui.set_hover_row(-1);
    });

    if path.is_empty() {
        return;
    }
    if !was_dragging {
        open_path(&path);
        return;
    }
    commit_move(&path, target.0, target.1);
}

fn commit_move(path: &str, col: i32, row: i32) {
    let mut items: Vec<serde_json::Value> = Vec::new();
    let mut moved = false;

    with_state(|st| {
        let Some(drag_index) = st.favorites.iter().position(|item| item.path == path) else {
            return;
        };
        let (source_col, source_row) = (st.favorites[drag_index].col, st.favorites[drag_index].row);
        if source_col == col && source_row == row {
            return;
        }
        let occupant = st
            .favorites
            .iter()
            .position(|item| item.col == col && item.row == row && item.path != path);
        if let Some(occupant_index) = occupant {
            st.favorites[occupant_index].col = source_col;
            st.favorites[occupant_index].row = source_row;
        }
        st.favorites[drag_index].col = col;
        st.favorites[drag_index].row = row;
        for item in &st.favorites {
            items.push(serde_json::json!({
                "path": item.path,
                "col": item.col,
                "row": item.row,
            }));
        }
        moved = true;
    });

    if !moved {
        return;
    }
    refresh_tiles();
    let payload = serde_json::json!({"action": "layout", "items": items});
    emit_action(&payload.to_string());
}

/// WM_DROPFILES：把拖入的路径落到指针所在网格，并请求 C++ 持久化新增项。
pub fn on_files_dropped(paths: Vec<String>, x: f32, y: f32) {
    if paths.is_empty() {
        return;
    }
    let mut added: Vec<serde_json::Value> = Vec::new();
    let mut full = false;

    with_state(|st| {
        let anchor = cell_from_point(st, x, y);
        let cols = st.cols.max(1);
        let mut occupied: std::collections::HashSet<String> = st
            .favorites
            .iter()
            .map(|item| cell_key(item.col, item.row))
            .collect();
        let mut row = anchor.1;
        let mut col = anchor.0;

        for path in paths {
            if st.favorites.len() >= 24 {
                full = true;
                break;
            }
            if st.favorites.iter().any(|item| item.path == path) {
                continue;
            }
            // 从落点开始按行优先寻找空位
            let mut placed = false;
            let mut scan_row = row;
            while scan_row < row + 4000 && !placed {
                let start_col = if scan_row == row { col } else { 0 };
                for scan_col in start_col..cols {
                    if occupied.contains(&cell_key(scan_col, scan_row)) {
                        continue;
                    }
                    occupied.insert(cell_key(scan_col, scan_row));
                    let name = std::path::Path::new(&path)
                        .file_stem()
                        .map(|value| value.to_string_lossy().to_string())
                        .unwrap_or_else(|| path.clone());
                    st.favorites.push(FavoriteDto {
                        name,
                        path: path.clone(),
                        icon: String::new(),
                        col: scan_col,
                        row: scan_row,
                    });
                    added.push(serde_json::json!({
                        "path": path,
                        "col": scan_col,
                        "row": scan_row,
                    }));
                    row = scan_row;
                    col = scan_col + 1;
                    placed = true;
                    break;
                }
                if !placed {
                    scan_row += 1;
                }
            }
        }
    });

    if added.is_empty() {
        if full {
            notify("favoritesFull");
        }
        return;
    }

    refresh_tiles();
    let payload = serde_json::json!({"action": "add", "items": added});
    emit_action(&payload.to_string());
}

pub fn notify(key: &str) {
    let message = read_state(|st| i18n::tr(&st.lang, key).to_string()).unwrap_or_default();
    if message.is_empty() {
        return;
    }
    with_ui(|ui| {
        ui.global::<LauncherStrings>().set_notice(SharedString::from(message));
    });
}

// ── 主题与文案 ──────────────────────────────────────────────────────────────

fn apply_theme(ui: &Launcher, dark: bool, accent: &str) {
    let tokens = ui.global::<ThemeTokens>();
    tokens.set_dark(dark);
    if let Some(color) = parse_hex_color(accent) {
        tokens.set_accent(color);
    }
}

fn parse_hex_color(value: &str) -> Option<slint::Color> {
    let hex = value.trim().trim_start_matches('#');
    if hex.len() != 6 {
        return None;
    }
    let r = u8::from_str_radix(&hex[0..2], 16).ok()?;
    let g = u8::from_str_radix(&hex[2..4], 16).ok()?;
    let b = u8::from_str_radix(&hex[4..6], 16).ok()?;
    Some(slint::Color::from_rgb_u8(r, g, b))
}

fn apply_strings(ui: &Launcher) {
    let mut lang = String::new();
    let mut shortcut = String::new();
    with_state(|st| {
        lang = st.lang.clone();
        shortcut = st.shortcut.clone();
    });
    let strings = ui.global::<LauncherStrings>();
    strings.set_brand(SharedString::from(i18n::tr(&lang, "favorites")));
    strings.set_placeholder(SharedString::from(i18n::tr(&lang, "placeholder")));
    strings.set_empty(SharedString::from(i18n::tr(&lang, "empty")));
    strings.set_group_recent(SharedString::from(i18n::tr(&lang, "groupRecent")));
    strings.set_group_commands(SharedString::from(i18n::tr(&lang, "groupCommands")));
    strings.set_calc_copy(SharedString::from(i18n::tr(&lang, "calcCopy")));
    strings.set_open_url(SharedString::from(i18n::tr(&lang, "openUrl")));
    strings.set_web_search(SharedString::from(i18n::tr(&lang, "webSearch")));
    strings.set_web_hint(SharedString::from(i18n::tr(&lang, "webHint")));
    strings.set_hint_navigate(SharedString::from(i18n::tr(&lang, "hintNavigate")));
    strings.set_hint_run(SharedString::from(i18n::tr(&lang, "hintRun")));
    strings.set_hint_close(SharedString::from(i18n::tr(&lang, "hintClose")));
    strings.set_add_favorite(SharedString::from(i18n::tr(&lang, "addFavorite")));
    strings.set_remove_favorite(SharedString::from(i18n::tr(&lang, "removeFavorite")));
    strings.set_search_apps(SharedString::from(i18n::tr(&lang, "searchApps")));
    strings.set_empty_board(SharedString::from(i18n::tr(&lang, "emptyBoard")));
    strings.set_drop_hint(SharedString::from(i18n::tr(&lang, "dropHint")));
    strings.set_drop_to_add(SharedString::from(i18n::tr(&lang, "dropToAdd")));
    strings.set_reorder_hint(SharedString::from(i18n::tr(&lang, "reorderHint")));
    strings.set_favorites_full(SharedString::from(i18n::tr(&lang, "favoritesFull")));
    strings.set_add_failed(SharedString::from(i18n::tr(&lang, "addFailed")));
    strings.set_shortcut(SharedString::from(shortcut.as_str()));
    strings.set_notice(SharedString::from(""));
}

// ── 算式求值（与 LauncherApp.tsx 完全一致的语法与优先级） ────────────────────

fn evaluate_expression(raw: &str) -> Option<f64> {
    let input = raw
        .replace(['×', '✕'], "*")
        .replace('÷', "/")
        .replace('，', ",")
        .trim()
        .to_string();
    if input.is_empty() {
        return None;
    }
    if !input
        .chars()
        .all(|c| c.is_ascii_digit() || " +-*/%^().,".contains(c))
    {
        return None;
    }
    if !input.chars().any(|c| "+-*/%^".contains(c)) {
        return None;
    }
    let bytes = input.as_bytes();
    let mut index = 0usize;

    fn skip_spaces(bytes: &[u8], index: &mut usize) {
        while *index < bytes.len() && bytes[*index] == b' ' {
            *index += 1;
        }
    }

    fn parse_factor(bytes: &[u8], index: &mut usize) -> Result<f64, ()> {
        skip_spaces(bytes, index);
        if *index < bytes.len() && bytes[*index] == b'(' {
            *index += 1;
            let value = parse_sum(bytes, index)?;
            skip_spaces(bytes, index);
            if *index < bytes.len() && bytes[*index] == b')' {
                *index += 1;
            }
            return Ok(value);
        }
        if *index < bytes.len() && bytes[*index] == b'-' {
            *index += 1;
            return Ok(-parse_factor(bytes, index)?);
        }
        if *index < bytes.len() && bytes[*index] == b'+' {
            *index += 1;
            return parse_factor(bytes, index);
        }
        let start = *index;
        while *index < bytes.len()
            && (bytes[*index].is_ascii_digit() || bytes[*index] == b'.')
        {
            *index += 1;
        }
        if start == *index {
            return Err(());
        }
        let text = std::str::from_utf8(&bytes[start..*index]).map_err(|_| ())?;
        let value: f64 = text.parse().map_err(|_| ())?;
        if !value.is_finite() {
            return Err(());
        }
        skip_spaces(bytes, index);
        if *index < bytes.len() && bytes[*index] == b'%' {
            *index += 1;
            return Ok(value / 100.0);
        }
        Ok(value)
    }

    fn parse_power(bytes: &[u8], index: &mut usize) -> Result<f64, ()> {
        let base = parse_factor(bytes, index)?;
        skip_spaces(bytes, index);
        if *index < bytes.len() && bytes[*index] == b'^' {
            *index += 1;
            return Ok(base.powf(parse_power(bytes, index)?));
        }
        Ok(base)
    }

    fn parse_product(bytes: &[u8], index: &mut usize) -> Result<f64, ()> {
        let mut value = parse_power(bytes, index)?;
        loop {
            skip_spaces(bytes, index);
            if *index >= bytes.len() {
                break;
            }
            let op = bytes[*index];
            if op != b'*' && op != b'/' && op != b'%' {
                break;
            }
            *index += 1;
            let rhs = parse_power(bytes, index)?;
            value = match op {
                b'*' => value * rhs,
                b'/' => value / rhs,
                _ => value % rhs,
            };
        }
        Ok(value)
    }

    fn parse_sum(bytes: &[u8], index: &mut usize) -> Result<f64, ()> {
        let mut value = parse_product(bytes, index)?;
        loop {
            skip_spaces(bytes, index);
            if *index >= bytes.len() {
                break;
            }
            let op = bytes[*index];
            if op != b'+' && op != b'-' {
                break;
            }
            *index += 1;
            let rhs = parse_product(bytes, index)?;
            value = if op == b'+' { value + rhs } else { value - rhs };
        }
        Ok(value)
    }

    let value = parse_sum(bytes, &mut index).ok()?;
    skip_spaces(bytes, &mut index);
    if index != bytes.len() || !value.is_finite() {
        return None;
    }
    Some(value)
}

fn format_number(value: f64) -> String {
    if value.fract() == 0.0 && value.abs() < 1e15 {
        return format!("{value:.0}");
    }
    let rounded = (value * 1e10).round() / 1e10;
    format!("{rounded}")
}

fn looks_like_url(text: &str) -> bool {
    let lower = text.to_ascii_lowercase();
    if lower.starts_with("http://") || lower.starts_with("https://") {
        return !text.contains(' ');
    }
    lower.starts_with("www.") && !text.contains(' ')
}

fn percent_encode(text: &str) -> String {
    let mut out = String::with_capacity(text.len() * 3);
    for byte in text.as_bytes() {
        match *byte {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => {
                out.push(*byte as char)
            }
            b' ' => out.push_str("%20"),
            other => out.push_str(&format!("%{other:02X}")),
        }
    }
    out
}
