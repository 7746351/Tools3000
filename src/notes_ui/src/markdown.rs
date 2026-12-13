// ─────────────────────────────────────────────────────────────────────────────
// markdown.rs — 便签 Markdown 预览（块级排版 + 行内标记剥离 + 高度预估）
//
//   Slint 的 Text 不支持富文本，因此这里把 Markdown 解析成「块」模型：
//   标题 / 段落 / 列表 / 引用 / 代码块 / 分隔线，分别用不同字号与颜色绘制。
//   行内强调、链接、行内代码剥离为纯文本；高度按字符宽度预先估算，保证滚动准确。
// ─────────────────────────────────────────────────────────────────────────────

use slint::SharedString;

use crate::ui_runtime::MdBlock;

const BODY_WIDTH_PX: f32 = 268.0;
const MAX_BLOCKS: usize = 300;

fn font_size(kind: i32) -> f32 {
    match kind {
        1 => 17.0,
        2 => 15.0,
        3 => 14.0,
        7 => 11.0,
        _ => 12.0,
    }
}

fn display_units(text: &str) -> usize {
    text.chars()
        .map(|c| if (c as u32) > 0x2E80 { 2 } else { 1 })
        .sum()
}

fn wrapped_lines(text: &str, font: f32) -> i32 {
    let per_line = ((BODY_WIDTH_PX / (font * 0.56)).max(8.0)) as usize;
    let mut total = 0usize;
    for segment in text.split('\n') {
        let units = display_units(segment);
        total += ((units + per_line - 1) / per_line).max(1);
    }
    total.max(1) as i32
}

fn make_block(kind: i32, text: String) -> MdBlock {
    let font = font_size(kind);
    let lines = wrapped_lines(&text, font);
    let padding = match kind {
        1 => 12.0,
        2 => 10.0,
        3 => 8.0,
        6 => 6.0,
        7 => 10.0,
        _ => 5.0,
    };
    let height = (lines as f32 * font * 1.5 + padding).round() as i32;
    MdBlock {
        kind,
        text: SharedString::from(text),
        height,
    }
}

fn make_rule() -> MdBlock {
    MdBlock {
        kind: 8,
        text: SharedString::default(),
        height: 14,
    }
}

fn is_rule(line: &str) -> bool {
    let trimmed = line.trim();
    if trimmed.len() < 3 {
        return false;
    }
    let first = trimmed.chars().next().unwrap_or(' ');
    if first != '-' && first != '*' && first != '_' {
        return false;
    }
    trimmed.chars().all(|c| c == first || c == ' ')
}

fn heading(line: &str) -> Option<String> {
    let hashes = line.chars().take_while(|c| *c == '#').count();
    if hashes == 0 || hashes > 3 {
        return None;
    }
    let rest = line[hashes..].trim_start();
    if !rest.starts_with(' ') && !rest.is_empty() {
        return None;
    }
    Some(strip_inline(rest))
}

fn bullet(line: &str) -> Option<String> {
    for prefix in ["- ", "* ", "+ "] {
        if let Some(rest) = line.strip_prefix(prefix) {
            let body = rest.trim();
            let text = if let Some(item) = body.strip_prefix("[ ] ") {
                format!("☐ {item}")
            } else if let Some(item) = body
                .strip_prefix("[x] ")
                .or_else(|| body.strip_prefix("[X] "))
            {
                format!("☑ {item}")
            } else {
                format!("• {body}")
            };
            return Some(strip_inline(&text));
        }
    }
    None
}

fn numbered(line: &str) -> bool {
    let mut chars = line.chars().peekable();
    let mut digits = 0;
    while let Some(c) = chars.peek() {
        if c.is_ascii_digit() {
            digits += 1;
            chars.next();
        } else {
            break;
        }
    }
    digits > 0 && chars.next() == Some('.') && chars.next() == Some(' ')
}

/// 剥离行内 Markdown 标记，保留可读文本。
fn strip_inline(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let mut chars = input.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            '`' | '*' | '_' | '~' => {}
            '!' if chars.peek() == Some(&'[') => {
                chars.next();
            }
            '[' => {
                let mut label = String::new();
                for ch in chars.by_ref() {
                    if ch == ']' {
                        break;
                    }
                    label.push(ch);
                }
                if chars.peek() == Some(&'(') {
                    chars.next();
                    for ch in chars.by_ref() {
                        if ch == ')' {
                            break;
                        }
                    }
                }
                out.push_str(&label);
            }
            _ => out.push(c),
        }
    }
    out
}

fn push_code(out: &mut Vec<MdBlock>, code: &str) {
    if code.trim().is_empty() {
        return;
    }
    out.push(make_block(7, code.to_string()));
}

fn flush_paragraph(out: &mut Vec<MdBlock>, paragraph: &mut String) {
    let text = paragraph.trim();
    if !text.is_empty() {
        out.push(make_block(0, strip_inline(text)));
    }
    paragraph.clear();
}

pub fn render(content: &str) -> Vec<MdBlock> {
    let mut out: Vec<MdBlock> = Vec::new();
    let mut paragraph = String::new();
    let mut in_code = false;
    let mut code = String::new();

    for raw in content.lines() {
        if out.len() >= MAX_BLOCKS {
            break;
        }
        let line = raw.trim_end();
        if line.trim_start().starts_with("```") {
            if in_code {
                push_code(&mut out, &code);
                code.clear();
                in_code = false;
            } else {
                flush_paragraph(&mut out, &mut paragraph);
                in_code = true;
            }
            continue;
        }
        if in_code {
            if !code.is_empty() {
                code.push('\n');
            }
            code.push_str(line);
            continue;
        }
        let trimmed = line.trim();
        if trimmed.is_empty() {
            flush_paragraph(&mut out, &mut paragraph);
            continue;
        }
        if is_rule(trimmed) {
            flush_paragraph(&mut out, &mut paragraph);
            out.push(make_rule());
            continue;
        }
        if let Some(text) = heading(trimmed) {
            flush_paragraph(&mut out, &mut paragraph);
            let level = trimmed.chars().take_while(|c| *c == '#').count() as i32;
            out.push(make_block(level, text));
            continue;
        }
        if let Some(text) = trimmed.strip_prefix("> ").or_else(|| trimmed.strip_prefix('>')) {
            flush_paragraph(&mut out, &mut paragraph);
            out.push(make_block(6, strip_inline(text.trim())));
            continue;
        }
        if let Some(text) = bullet(trimmed) {
            flush_paragraph(&mut out, &mut paragraph);
            out.push(make_block(4, text));
            continue;
        }
        if numbered(trimmed) {
            flush_paragraph(&mut out, &mut paragraph);
            out.push(make_block(5, strip_inline(trimmed)));
            continue;
        }
        if !paragraph.is_empty() {
            paragraph.push(' ');
        }
        paragraph.push_str(trimmed);
    }

    if in_code {
        push_code(&mut out, &code);
    }
    flush_paragraph(&mut out, &mut paragraph);
    out.truncate(MAX_BLOCKS);
    out
}
