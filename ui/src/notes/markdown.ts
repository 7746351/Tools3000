/**
 * 轻量 Markdown 渲染器（无第三方依赖，避免改动 pnpm-lock.yaml）。
 *
 * 支持：标题、粗体/斜体/删除线、行内代码、围栏代码块、引用、无序/有序列表、
 * 任务列表 `- [ ]` / `- [x]`、分隔线、链接（仅 http/https/mailto）。
 * 安全策略：先整体 HTML 转义，再按语法生成标签，因此正文里的 HTML/脚本永远不会被执行。
 */

const ESCAPE_MAP: Record<string, string> = {
  '&': '&amp;',
  '<': '&lt;',
  '>': '&gt;',
  '"': '&quot;',
  "'": '&#39;',
};

function escapeHtml(input: string): string {
  return input.replace(/[&<>"']/g, (char) => ESCAPE_MAP[char] ?? char);
}

function sanitizeUrl(raw: string): string | null {
  const url = raw.trim();
  if (!url) return null;
  const lower = url.toLowerCase();
  if (lower.startsWith('http://') || lower.startsWith('https://') || lower.startsWith('mailto:')) {
    return url;
  }
  if (url.startsWith('#')) return url;
  return null;
}

function renderInline(text: string): string {
  const codeSpans: string[] = [];
  let output = text.replace(/`([^`\n]+)`/g, (_match, code: string) => {
    codeSpans.push(`<code>${code}</code>`);
    return `\u0000CODE${codeSpans.length - 1}\u0000`;
  });

  output = output.replace(/\[([^\]\n]+)\]\(([^)\s]+)\)/g, (match, label: string, href: string) => {
    const safe = sanitizeUrl(href);
    if (!safe) return match;
    const external = /^https?:\/\//i.test(safe);
    const attrs = external ? ' target="_blank" rel="noreferrer noopener"' : '';
    return `<a href="${safe}"${attrs}>${label}</a>`;
  });

  output = output
    .replace(/\*\*([^*\n]+)\*\*/g, '<strong>$1</strong>')
    .replace(/__([^_\n]+)__/g, '<strong>$1</strong>')
    .replace(/~~([^~\n]+)~~/g, '<del>$1</del>')
    .replace(/(^|[^\w*])\*([^*\n]+)\*(?!\w)/g, '$1<em>$2</em>')
    .replace(/(^|[^\w_])_([^_\n]+)_(?!\w)/g, '$1<em>$2</em>');

  output = output.replace(/\u0000CODE(\d+)\u0000/g, (_match, index: string) => codeSpans[Number(index)] ?? '');
  return output;
}

type ListKind = 'ul' | 'ol' | 'task';

function closeList(state: { kind: ListKind | null }, parts: string[]): void {
  if (!state.kind) return;
  parts.push(state.kind === 'ol' ? '</ol>' : '</ul>');
  state.kind = null;
}

export function renderMarkdown(source: string): string {
  const lines = escapeHtml(source.replace(/\r\n?/g, '\n')).split('\n');
  const parts: string[] = [];
  const listState: { kind: ListKind | null } = { kind: null };
  let paragraph: string[] = [];
  let inCodeBlock = false;
  let codeLines: string[] = [];
  let codeLanguage = '';

  const flushParagraph = () => {
    if (paragraph.length === 0) return;
    parts.push(`<p>${paragraph.map(renderInline).join('<br>')}</p>`);
    paragraph = [];
  };

  for (const line of lines) {
    const fence = line.match(/^```(\w*)\s*$/);
    if (fence) {
      if (inCodeBlock) {
        const langClass = codeLanguage ? ` class="language-${codeLanguage}"` : '';
        parts.push(`<pre><code${langClass}>${codeLines.join('\n')}</code></pre>`);
        inCodeBlock = false;
        codeLines = [];
        codeLanguage = '';
      } else {
        flushParagraph();
        closeList(listState, parts);
        inCodeBlock = true;
        codeLanguage = fence[1] ?? '';
      }
      continue;
    }
    if (inCodeBlock) {
      codeLines.push(line);
      continue;
    }

    if (!line.trim()) {
      flushParagraph();
      closeList(listState, parts);
      continue;
    }

    const heading = line.match(/^(#{1,6})\s+(.*)$/);
    if (heading) {
      flushParagraph();
      closeList(listState, parts);
      const level = heading[1].length;
      parts.push(`<h${level}>${renderInline(heading[2].trim())}</h${level}>`);
      continue;
    }

    if (/^(-{3,}|\*{3,}|_{3,})$/.test(line.trim())) {
      flushParagraph();
      closeList(listState, parts);
      parts.push('<hr>');
      continue;
    }

    const quote = line.match(/^&gt;\s?(.*)$/);
    if (quote) {
      flushParagraph();
      closeList(listState, parts);
      parts.push(`<blockquote>${renderInline(quote[1])}</blockquote>`);
      continue;
    }

    const task = line.match(/^\s*[-*]\s+\[([ xX])\]\s+(.*)$/);
    if (task) {
      flushParagraph();
      if (listState.kind !== 'task') {
        closeList(listState, parts);
        listState.kind = 'task';
        parts.push('<ul class="md-tasks">');
      }
      const checked = task[1].toLowerCase() === 'x';
      parts.push(
        `<li class="md-task${checked ? ' is-done' : ''}"><input type="checkbox" disabled${checked ? ' checked' : ''}>` +
        `<span>${renderInline(task[2])}</span></li>`,
      );
      continue;
    }

    const bullet = line.match(/^\s*[-*]\s+(.*)$/);
    if (bullet) {
      flushParagraph();
      if (listState.kind !== 'ul') {
        closeList(listState, parts);
        listState.kind = 'ul';
        parts.push('<ul>');
      }
      parts.push(`<li>${renderInline(bullet[1])}</li>`);
      continue;
    }

    const ordered = line.match(/^\s*\d+\.\s+(.*)$/);
    if (ordered) {
      flushParagraph();
      if (listState.kind !== 'ol') {
        closeList(listState, parts);
        listState.kind = 'ol';
        parts.push('<ol>');
      }
      parts.push(`<li>${renderInline(ordered[1])}</li>`);
      continue;
    }

    if (listState.kind) {
      closeList(listState, parts);
    }
    paragraph.push(line);
  }

  flushParagraph();
  closeList(listState, parts);
  if (inCodeBlock) {
    // 未闭合的代码块按普通代码输出，避免内容消失
    parts.push(`<pre><code>${codeLines.join('\n')}</code></pre>`);
  }
  return parts.join('\n');
}

/** 从正文提取纯文本摘要，用于列表预览 */
export function markdownExcerpt(source: string, limit = 80): string {
  const plain = source
    .replace(/```[\s\S]*?```/g, ' ')
    .replace(/^\s*[-*]\s+\[[ xX]\]\s*/gm, '')
    .replace(/^\s*[-*]\s+/gm, '')
    .replace(/[#>*_~`\[\]()]/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
  if (plain.length <= limit) return plain;
  return `${plain.slice(0, limit)}…`;
}
