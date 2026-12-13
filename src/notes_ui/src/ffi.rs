// ─────────────────────────────────────────────────────────────────────────────
// ffi.rs — Tools3000_NotesUi.dll C ABI 边界（100% catch_unwind 防崩溃隔离）
// ─────────────────────────────────────────────────────────────────────────────

use std::ffi::{c_char, c_void, CStr};
use std::panic::{catch_unwind, AssertUnwindSafe};

use crate::ui_runtime;

pub type ActionCallbackFn = extern "C" fn(*mut c_void, *const c_char);

fn cstr<'a>(ptr: *const c_char) -> &'a str {
    if ptr.is_null() {
        return "";
    }
    unsafe { CStr::from_ptr(ptr) }.to_str().unwrap_or("")
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_init(
    _app_dir_utf8: *const c_char,
    cb: Option<ActionCallbackFn>,
    user_data: *mut c_void,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(func) = cb else { return 0 };
        if ui_runtime::init_runtime(func, user_data as usize) {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_shutdown() {
    let _ = catch_unwind(AssertUnwindSafe(ui_runtime::shutdown_runtime));
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_apply_state(state_json_utf8: *const c_char) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if ui_runtime::apply_state(cstr(state_json_utf8)) {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_toggle_panel() -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if ui_runtime::toggle_panel() {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_set_panel_visible(visible: i32) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::set_panel_visible(visible != 0);
    }));
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_is_panel_visible() -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if ui_runtime::is_panel_visible() {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn t3k_notes_ui_show_entry() {
    let _ = catch_unwind(AssertUnwindSafe(ui_runtime::show_entry));
}
