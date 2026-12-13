// ─────────────────────────────────────────────────────────────────────────────
// i18n.rs — 16 语种零 I/O 词典；新增侧笺专属文案走 zh/en 双写回退
// ─────────────────────────────────────────────────────────────────────────────

include!(concat!(env!("OUT_DIR"), "/generated_i18n.rs"));

/// 将 BCP-47 标签归一到生成表中的语种变体名。
pub fn normalize_tag(tag: &str) -> &'static str {
    let lower = tag.to_ascii_lowercase();
    let lower = lower.replace('_', "-");
    if lower.starts_with("zh-tw") || lower.starts_with("zh-hk") || lower.starts_with("zh-hant") {
        return "ZhTW";
    }
    if lower.starts_with("zh") {
        return "ZhCN";
    }
    if lower.starts_with("pt") {
        return "PtBR";
    }
    let primary = lower.split('-').next().unwrap_or("");
    match primary {
        "en" => "EnUS",
        "ja" => "JaJP",
        "ko" => "KoKR",
        "ru" => "RuRU",
        "es" => "EsES",
        "de" => "DeDE",
        "fr" => "FrFR",
        "pl" => "PlPL",
        "tr" => "TrTR",
        "vi" => "ViVN",
        "it" => "ItIT",
        "id" => "IdID",
        "ar" => "ArSA",
        _ => "EnUS",
    }
}

/// 取 16 语种文案；缺失时回退英文。
pub fn tr(lang: &str, key: &str) -> &'static str {
    let variant = normalize_tag(lang);
    let value = lookup(variant, key);
    if value.is_empty() {
        lookup("EnUS", key)
    } else {
        value
    }
}

pub fn is_chinese(lang: &str) -> bool {
    matches!(normalize_tag(lang), "ZhCN" | "ZhTW")
}

/// 侧笺新增文案（语言包尚无键时按 zh/en 回退，避免 16 份 JSON 同步阻塞）
pub fn extra(lang: &str, key: &str) -> &'static str {
    let zh = is_chinese(lang);
    match key {
        "app_title" => {
            if zh { "侧笺" } else { "Side Notes" }
        }
        "settings" => {
            if zh { "外观设置" } else { "Appearance" }
        }
        "theme" => {
            if zh { "主题" } else { "Theme" }
        }
        "show_lines" => {
            if zh { "显示便签横线" } else { "Show ruled lines" }
        }
        "clear_date" => {
            if zh { "清除" } else { "Clear" }
        }
        "today" => {
            if zh { "今天" } else { "Today" }
        }
        "tomorrow" => {
            if zh { "明天" } else { "Tomorrow" }
        }
        "day_after" => {
            if zh { "后天" } else { "In 2 days" }
        }
        "next_week" => {
            if zh { "下周一" } else { "Next Mon" }
        }
        "theme_graphite" => {
            if zh { "石墨" } else { "Graphite" }
        }
        "theme_cloud" => {
            if zh { "云纸" } else { "Cloud" }
        }
        "theme_rain" => {
            if zh { "雨蓝" } else { "Rain" }
        }
        "theme_amber" => {
            if zh { "暖黄" } else { "Amber" }
        }
        "collapse" => {
            if zh { "收起为书签" } else { "Collapse to bookmark" }
        }
        "expand" => {
            if zh { "展开便签" } else { "Expand note" }
        }
        "favorite" => {
            if zh { "收藏" } else { "Favorite" }
        }
        "pick_date" => {
            if zh { "日期与提醒" } else { "Date & reminder" }
        }
        "pending_one" => {
            if zh { "1 待完成" } else { "1 to do" }
        }
        _ => "",
    }
}

/// 组装一条「N 待完成」摘要，中英文各自自然表达。
pub fn pending_summary(lang: &str, count: usize) -> String {
    if is_chinese(lang) {
        format!("{count} 待完成")
    } else if count == 1 {
        "1 to do".to_string()
    } else {
        format!("{count} to do")
    }
}

/// 待办行日期标签：今天/明天用相对词，其余用「月-日 时:分」。
pub fn due_label(lang: &str, due_at: i64, today_epoch: i64) -> String {
    if due_at <= 0 {
        return String::new();
    }
    let (y, mo, d, h, mi) = crate::win32_host::local_civil_from_epoch(due_at);
    let (_, tm, td, _, _) = crate::win32_host::local_civil_from_epoch(today_epoch);
    let (_, ym, yd, _, _) = crate::win32_host::local_civil_from_epoch(today_epoch + 86_400);
    let day = format!("{mo:02}-{d:02}");
    let clock = format!("{h:02}:{mi:02}");
    if y != 0 && (mo, d) == (tm, td) {
        format!("{} {clock}", extra(lang, "today"))
    } else if y != 0 && (mo, d) == (ym, yd) {
        format!("{} {clock}", extra(lang, "tomorrow"))
    } else {
        format!("{day} {clock}")
    }
}

/// 提醒提前量文案。
pub fn remind_label(lang: &str, minutes: i32) -> &'static str {
    match minutes {
        0 => tr(lang, "notes.remindOnTime"),
        5 => tr(lang, "notes.remindMinutes5"),
        10 => tr(lang, "notes.remindMinutes10"),
        30 => tr(lang, "notes.remindMinutes30"),
        60 => tr(lang, "notes.remindHours1"),
        1440 => tr(lang, "notes.remindDays1"),
        _ => tr(lang, "notes.remind"),
    }
}
