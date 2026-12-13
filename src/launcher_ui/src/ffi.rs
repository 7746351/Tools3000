// ─────────────────────────────────────────────────────────────────────────────
// ffi.rs — Tools3000_LauncherUi.dll C ABI 边界（100% catch_unwind 防崩溃隔离）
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
pub extern "C" fn t3k_launcher_ui_init(
    app_dir_utf8: *const c_char,
    cb: Option<ActionCallbackFn>,
    user_data: *mut c_void,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(func) = cb else { return 0 };
        if ui_runtime::init_runtime(cstr(app_dir_utf8), func, user_data as usize) {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_shutdown() {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::shutdown_runtime();
    }));
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_show(show_json_utf8: *const c_char) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if ui_runtime::show_window(cstr(show_json_utf8)) {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_hide() {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::hide_window();
    }));
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_focus() {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::focus_window();
    }));
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_set_favorites(items_json_utf8: *const c_char) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::update_favorites(cstr(items_json_utf8));
    }));
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_set_results(results_json_utf8: *const c_char) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::update_results(cstr(results_json_utf8));
    }));
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_notify(key_utf8: *const c_char) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        ui_runtime::notify(cstr(key_utf8));
    }));
}

#[no_mangle]
pub extern "C" fn t3k_launcher_ui_is_visible() -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if ui_runtime::is_visible() {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}
