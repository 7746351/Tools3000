// ─────────────────────────────────────────────────────────────────────────────
// protocol.rs — C++ ↔ Slint 启动器的 JSON 负载（全部字段容错，缺省即空）
// ─────────────────────────────────────────────────────────────────────────────

use serde::Deserialize;

#[derive(Deserialize, Default, Clone, Copy)]
pub struct RectDto {
    #[serde(default)]
    pub left: i32,
    #[serde(default)]
    pub top: i32,
    #[serde(default)]
    pub right: i32,
    #[serde(default)]
    pub bottom: i32,
}

#[derive(Deserialize, Default, Clone)]
pub struct FavoriteDto {
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub path: String,
    #[serde(default)]
    pub icon: String,
    #[serde(default = "minus_one")]
    pub col: i32,
    #[serde(default = "minus_one")]
    pub row: i32,
}

fn minus_one() -> i32 {
    -1
}

#[derive(Deserialize, Default)]
pub struct FavoritesPayload {
    #[serde(default)]
    pub items: Vec<FavoriteDto>,
}

#[derive(Deserialize, Default, Clone)]
pub struct AppDto {
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub path: String,
    #[serde(default)]
    pub app_source: String,
}

#[derive(Deserialize, Default, Clone)]
pub struct CommandDto {
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub path: String,
    #[serde(default)]
    pub command_id: String,
    #[serde(default)]
    pub command_hint: String,
}

#[derive(Deserialize, Default)]
pub struct SearchPayload {
    #[serde(default)]
    pub query: String,
    #[serde(default)]
    pub apps: Vec<AppDto>,
    #[serde(default)]
    pub commands: Vec<CommandDto>,
}

#[derive(Deserialize, Default)]
pub struct ShowPayload {
    #[serde(default)]
    pub rect: RectDto,
    #[serde(default)]
    pub dpi: f32,
    #[serde(default)]
    pub dark: bool,
    #[serde(default)]
    pub accent: String,
    #[serde(default)]
    pub lang: String,
    #[serde(default)]
    pub shortcut: String,
    #[serde(default)]
    pub width_dip: f32,
    #[serde(default)]
    pub height_dip: f32,
    #[serde(default)]
    pub favorites: Vec<FavoriteDto>,
}
