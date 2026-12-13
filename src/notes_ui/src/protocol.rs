// ─────────────────────────────────────────────────────────────────────────────
// protocol.rs — C++ ↔ Slint 桌面便签的 JSON 负载（字段全部容错，缺省即空）
// ─────────────────────────────────────────────────────────────────────────────

use serde::Deserialize;

#[derive(Deserialize, Default, Clone)]
#[serde(rename_all = "camelCase", default)]
pub struct NoteDto {
    pub id: String,
    pub title: String,
    pub content: String,
    pub tags: Vec<String>,
    pub favorite: bool,
    pub archived: bool,
    pub deleted_at: i64,
    pub docked: bool,
    pub dock_side: String,
    pub dock_slot: i32,
    pub collapsed: bool,
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
    pub created_at: i64,
    pub updated_at: i64,
}

#[derive(Deserialize, Default, Clone)]
#[serde(rename_all = "camelCase", default)]
pub struct TodoDto {
    pub id: String,
    pub title: String,
    pub tags: Vec<String>,
    pub due_at: i64,
    pub remind_before_minutes: i32,
    pub important: bool,
    pub done: bool,
    pub created_at: i64,
    pub updated_at: i64,
}

#[derive(Deserialize, Default, Clone)]
#[serde(rename_all = "camelCase", default)]
pub struct NotesSettingsDto {
    pub reminders_enabled: bool,
    pub default_remind_before_minutes: i32,
    pub show_lines: bool,
}

#[derive(Deserialize, Default)]
#[serde(rename_all = "camelCase", default)]
pub struct NotesStatePayload {
    pub lang: String,
    pub theme: String,
    pub scale: f32,
    pub entry_visible: bool,
    pub panel_visible: bool,
    pub entry_top: i32,
    pub tab: i32,
    pub settings: NotesSettingsDto,
    pub notes: Vec<NoteDto>,
    pub todos: Vec<TodoDto>,
}
