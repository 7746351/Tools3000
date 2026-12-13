// ─────────────────────────────────────────────────────────────────────────────
// i18n.rs — 16 语种零 I/O 词典（由 build.rs 从 ui/src/i18n/locales/*.json 生成）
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

/// 取文案；缺失时回退英文，再缺失返回空串。
pub fn tr(lang: &str, key: &str) -> &'static str {
    let variant = normalize_tag(lang);
    let value = lookup(variant, key);
    if value.is_empty() {
        lookup("EnUS", key)
    } else {
        value
    }
}
