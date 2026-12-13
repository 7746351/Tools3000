// ─────────────────────────────────────────────────────────────────────────────
// build.rs — 编译 Slint 桌面便签界面 + 从 16 语种单一事实源 JSON 生成零 I/O 词典
// ─────────────────────────────────────────────────────────────────────────────

use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

const LOCALE_BUNDLES: [(&str, &str); 16] = [
    ("ZhCN", "zh.json"),
    ("ZhTW", "zh-TW.json"),
    ("EnUS", "en.json"),
    ("JaJP", "ja.json"),
    ("KoKR", "ko.json"),
    ("RuRU", "ru.json"),
    ("PtBR", "pt-BR.json"),
    ("EsES", "es.json"),
    ("DeDE", "de.json"),
    ("FrFR", "fr.json"),
    ("PlPL", "pl.json"),
    ("TrTR", "tr.json"),
    ("ViVN", "vi.json"),
    ("ItIT", "it.json"),
    ("IdID", "id.json"),
    ("ArSA", "ar.json"),
];

const NOTES_KEYS: &[(&str, &str)] = &[
    ("notes.title", "title"),
    ("notes.tabNotes", "tabNotes"),
    ("notes.tabTodos", "tabTodos"),
    ("notes.newNote", "newNote"),
    ("notes.newTodo", "newTodo"),
    ("notes.untitledNote", "untitledNote"),
    ("notes.emptyNotes", "emptyNotes"),
    ("notes.emptyTodos", "emptyTodos"),
    ("notes.emptyPreview", "emptyPreview"),
    ("notes.titlePlaceholder", "titlePlaceholder"),
    ("notes.contentPlaceholder", "contentPlaceholder"),
    ("notes.todoPlaceholder", "todoPlaceholder"),
    ("notes.dueAt", "dueAt"),
    ("notes.remind", "remind"),
    ("notes.remindOnTime", "remindOnTime"),
    ("notes.remindMinutes5", "remindMinutes5"),
    ("notes.remindMinutes10", "remindMinutes10"),
    ("notes.remindMinutes30", "remindMinutes30"),
    ("notes.remindHours1", "remindHours1"),
    ("notes.remindDays1", "remindDays1"),
    ("notes.overdue", "overdue"),
    ("notes.remindersEnabled", "remindersEnabled"),
    ("notes.remindersEnabledDesc", "remindersEnabledDesc"),
    ("notes.boardAll", "boardAll"),
    ("notes.boardToday", "boardToday"),
    ("notes.boardOverdue", "boardOverdue"),
    ("notes.boardImportant", "boardImportant"),
    ("notes.boardDone", "boardDone"),
    ("notes.markImportant", "markImportant"),
    ("notes.addTag", "addTag"),
];

const COMMON_KEYS: &[(&str, &str)] = &[
    ("common.add", "add"),
    ("common.delete", "delete"),
    ("common.done", "done"),
    ("common.save", "save"),
    ("common.cancel", "cancel"),
    ("common.close", "close"),
    ("common.confirm", "confirm"),
];

fn find_windows_rc_exe() -> Option<PathBuf> {
    if let Ok(rc) = std::env::var("RC") {
        let p = PathBuf::from(rc);
        if p.is_file() {
            return Some(p);
        }
    }
    let kits_root = Path::new(r"C:\Program Files (x86)\Windows Kits\10\bin");
    if kits_root.is_dir() {
        let mut versions: Vec<PathBuf> = fs::read_dir(kits_root)
            .ok()?
            .filter_map(|e| e.ok().map(|e| e.path()))
            .filter(|p| p.is_dir())
            .collect();
        versions.sort();
        versions.reverse();
        let host_arch = if cfg!(target_arch = "aarch64") {
            "arm64"
        } else {
            "x64"
        };
        for ver in &versions {
            for arch in [host_arch, "x64", "x86"] {
                let candidate = ver.join(arch).join("rc.exe");
                if candidate.is_file() {
                    return Some(candidate);
                }
            }
        }
    }
    Some(PathBuf::from("rc.exe"))
}

fn generate_i18n_catalog(manifest_dir: &Path, out_dir: &Path) {
    let locales_dir = manifest_dir
        .join("..")
        .join("..")
        .join("ui")
        .join("src")
        .join("i18n")
        .join("locales");
    let mut en_map: BTreeMap<String, String> = BTreeMap::new();
    let mut all_langs: Vec<(&str, BTreeMap<String, String>)> =
        Vec::with_capacity(LOCALE_BUNDLES.len());

    for &(variant, filename) in &LOCALE_BUNDLES {
        let path = locales_dir.join(filename);
        println!("cargo:rerun-if-changed={}", path.display());
        let raw = fs::read_to_string(&path)
            .unwrap_or_else(|e| panic!("读取语言包失败 {}: {e}", path.display()));
        let parsed: serde_json::Value = serde_json::from_str(&raw)
            .unwrap_or_else(|e| panic!("解析语言包 JSON 失败 {}: {e}", path.display()));

        let mut map = BTreeMap::new();
        for &(flat_key, key) in NOTES_KEYS {
            let value = parsed
                .get("notes")
                .and_then(|v| v.get(key))
                .and_then(|v| v.as_str())
                .unwrap_or("");
            map.insert(flat_key.to_string(), value.to_string());
        }
        for &(flat_key, key) in COMMON_KEYS {
            let value = parsed
                .get("common")
                .and_then(|v| v.get(key))
                .and_then(|v| v.as_str())
                .unwrap_or("");
            map.insert(flat_key.to_string(), value.to_string());
        }
        if variant == "EnUS" {
            en_map = map.clone();
        }
        all_langs.push((variant, map));
    }

    assert!(!en_map.is_empty(), "en.json notes 词典为空");

    let mut code = String::with_capacity(48 * 1024);
    code.push_str("// AUTO-GENERATED BY build.rs FROM ui/src/i18n/locales/*.json (16-Language SSOT)\n");
    code.push_str("pub const VARIANTS: &[&str] = &[\n");
    for (variant, _) in &all_langs {
        code.push_str(&format!("    \"{variant}\",\n"));
    }
    code.push_str("];\n\n");
    code.push_str("pub fn lookup(variant: &str, key: &str) -> &'static str {\n");
    code.push_str("    match variant {\n");
    for (variant, map) in &all_langs {
        code.push_str(&format!("        \"{variant}\" => match key {{\n"));
        for (k, en_val) in &en_map {
            let val = map.get(k).unwrap_or(en_val);
            let key_lit = serde_json::to_string(k).unwrap();
            let val_lit = serde_json::to_string(val).unwrap();
            code.push_str(&format!("            {key_lit} => {val_lit},\n"));
        }
        code.push_str("            _ => \"\",\n");
        code.push_str("        },\n");
    }
    code.push_str("        _ => \"\",\n");
    code.push_str("    }\n}\n");

    let dest = out_dir.join("generated_i18n.rs");
    fs::write(&dest, code).expect("写入 generated_i18n.rs 失败");
}

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=notes_ui.rc");
    println!("cargo:rerun-if-changed=ui/notes.slint");
    println!("cargo:rerun-if-changed=ui/tokens.slint");

    let manifest_dir = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let out_dir = PathBuf::from(std::env::var("OUT_DIR").unwrap());

    generate_i18n_catalog(&manifest_dir, &out_dir);

    let slint_cfg = slint_build::CompilerConfiguration::new()
        .with_style("fluent".into())
        .embed_resources(slint_build::EmbedResourcesKind::EmbedFiles);
    slint_build::compile_with_config("ui/notes.slint", slint_cfg)
        .expect("编译 Slint UI (ui/notes.slint) 失败");

    let target_os = std::env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    if target_os != "windows" {
        return;
    }
    let rc_path = manifest_dir.join("notes_ui.rc");
    if rc_path.is_file() {
        if let Some(rc_exe) = find_windows_rc_exe() {
            let res_path = out_dir.join("notes_ui.res");
            let status = Command::new(&rc_exe)
                .current_dir(&manifest_dir)
                .arg("/nologo")
                .arg("/c65001")
                .arg("/fo")
                .arg(&res_path)
                .arg(&rc_path)
                .status();
            if let Ok(st) = status {
                if st.success() && res_path.is_file() {
                    println!("cargo:rustc-link-arg={}", res_path.display());
                }
            }
        }
    }
}
