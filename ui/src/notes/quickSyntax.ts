/**
 * 速记语法解析：把一行输入拆成「待办/随笔 + 标签 + 提醒时间」。
 *
 * 语法（与 InkPin 的速记习惯保持一致，但实现完全独立）：
 *   [] 检查安装包 #发布 @30m       → 待办，标签「发布」，30 分钟后提醒
 *   - [ ] 给客户回邮件 #工作 @明天 9:00
 *   随手记一句话 #灵感              → 普通随笔
 *
 * 约定：时间token 只认 @ 开头；标签只认 # 开头；两者都被从标题里剔除。
 * 解析失败时保持原样，绝不吞掉用户输入。
 */

export interface QuickParseInputOptions {
  /** 未显式给出时间时的默认提前提醒分钟数 */
  defaultRemindBeforeMinutes?: number;
}

export interface QuickParseResult {
  kind: 'note' | 'todo';
  title: string;
  tags: string[];
  /** epoch 秒，0 表示没有时间 */
  dueAt: number;
  remindBeforeMinutes: number;
  /** 命中并已从标题移除的时间原文，便于 UI 回显 */
  matchedTimeToken: string | null;
}

const TAG_PATTERN = /(^|\s)#([\p{L}\p{N}_-]{1,32})/gu;
const TODO_PREFIX = /^\s*(?:-\s*)?(?:\[\s?\]|\[x\]|□)\s*/i;

/** 中文/英文星期 → 0..6（周日=0） */
const WEEKDAY_INDEX: Record<string, number> = {
  日: 0, 天: 0, 一: 1, 二: 2, 三: 3, 四: 4, 五: 5, 六: 6,
  sun: 0, mon: 1, tue: 2, wed: 3, thu: 4, fri: 5, sat: 6,
};

function startOfDay(date: Date): Date {
  const next = new Date(date);
  next.setHours(0, 0, 0, 0);
  return next;
}

function withTime(day: Date, hour: number, minute: number): Date {
  const next = new Date(day);
  next.setHours(hour, minute, 0, 0);
  return next;
}

function toEpochSeconds(date: Date): number {
  return Math.floor(date.getTime() / 1000);
}

function validHourMinute(hour: number, minute: number): boolean {
  return hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59;
}

/**
 * 解析单个时间表达式，支持：
 *   30m / 2h / 3d / 1w、今天/明天/后天 [9:00]、周五 [9:00]、
 *   12-20 [9:00]、12月20日 [9:00]、18:00、now
 */
export function parseWhen(raw: string, now: Date = new Date()): number | null {
  const token = raw.trim().toLowerCase().replace(/：/g, ':');
  if (!token) return null;

  const relative = token.match(/^(\d{1,4})\s*(m|min|mins|minute|minutes|分钟|分|h|hr|hour|hours|小时|时|d|day|days|天|日|w|week|weeks|周|星期)$/);
  if (relative) {
    const amount = Number(relative[1]);
    const unit = relative[2];
    const unitMs = /^(m|min|mins|minute|minutes|分钟|分)$/.test(unit)
      ? 60_000
      : /^(h|hr|hour|hours|小时|时)$/.test(unit)
        ? 3_600_000
        : /^(w|week|weeks|周|星期)$/.test(unit)
          ? 604_800_000
          : 86_400_000;
    if (!Number.isFinite(amount) || amount <= 0) return null;
    return toEpochSeconds(new Date(now.getTime() + amount * unitMs));
  }

  if (token === 'now' || token === '现在') return toEpochSeconds(now);

  const dayOffsetMatch = token.match(/^(今天|今日|today|明天|明日|tomorrow|后天|dayafter)(?:\s*(\d{1,2}):(\d{2}))?$/);
  if (dayOffsetMatch) {
    const word = dayOffsetMatch[1];
    const offset = /^(明天|明日|tomorrow)$/.test(word) ? 1 : /^(后天|dayafter)$/.test(word) ? 2 : 0;
    const hour = dayOffsetMatch[2] ? Number(dayOffsetMatch[2]) : 9;
    const minute = dayOffsetMatch[3] ? Number(dayOffsetMatch[3]) : 0;
    if (!validHourMinute(hour, minute)) return null;
    return toEpochSeconds(withTime(new Date(startOfDay(now).getTime() + offset * 86_400_000), hour, minute));
  }

  const weekdayMatch = token.match(/^(?:周|星期|weekday\s*)([一二三四五六日天1-7])(?:\s*(\d{1,2}):(\d{2}))?$/);
  if (weekdayMatch) {
    const key = weekdayMatch[1];
    const target = WEEKDAY_INDEX[key] ?? (Number(key) % 7);
    if (!Number.isFinite(target)) return null;
    const hour = weekdayMatch[2] ? Number(weekdayMatch[2]) : 9;
    const minute = weekdayMatch[3] ? Number(weekdayMatch[3]) : 0;
    if (!validHourMinute(hour, minute)) return null;
    const base = startOfDay(now);
    let delta = (target - base.getDay() + 7) % 7;
    let candidate = withTime(new Date(base.getTime() + delta * 86_400_000), hour, minute);
    if (delta === 0 && candidate.getTime() <= now.getTime()) {
      candidate = withTime(new Date(base.getTime() + 7 * 86_400_000), hour, minute);
    }
    return toEpochSeconds(candidate);
  }

  const monthDayMatch = token.match(/^(\d{1,2})\s*(?:-|\/|月)\s*(\d{1,2})\s*[日号]?(?:\s*(\d{1,2}):(\d{2}))?$/);
  if (monthDayMatch) {
    const month = Number(monthDayMatch[1]);
    const day = Number(monthDayMatch[2]);
    const hour = monthDayMatch[3] ? Number(monthDayMatch[3]) : 9;
    const minute = monthDayMatch[4] ? Number(monthDayMatch[4]) : 0;
    if (month < 1 || month > 12 || day < 1 || day > 31 || !validHourMinute(hour, minute)) return null;
    let candidate = new Date(now.getFullYear(), month - 1, day, hour, minute, 0, 0);
    if (candidate.getTime() <= now.getTime()) {
      candidate = new Date(now.getFullYear() + 1, month - 1, day, hour, minute, 0, 0);
    }
    return toEpochSeconds(candidate);
  }

  const clockMatch = token.match(/^(\d{1,2}):(\d{2})$/);
  if (clockMatch) {
    const hour = Number(clockMatch[1]);
    const minute = Number(clockMatch[2]);
    if (!validHourMinute(hour, minute)) return null;
    let candidate = withTime(startOfDay(now), hour, minute);
    if (candidate.getTime() <= now.getTime()) {
      candidate = withTime(new Date(startOfDay(now).getTime() + 86_400_000), hour, minute);
    }
    return toEpochSeconds(candidate);
  }

  return null;
}

/**
 * 从一段文本里抽取 @ 时间。允许时间 token 含一个空格（如「明天 9:00」），
 * 逐个缩短候选长度，直到解析成功，避免把后面的普通词吞进时间。
 */
export function extractTimeToken(
  text: string,
  now: Date = new Date(),
): { raw: string; dueAt: number } | null {
  const atIndex = text.indexOf('@');
  if (atIndex < 0) return null;
  const afterAt = text.slice(atIndex + 1);
  const hashIndex = afterAt.indexOf('#');
  const segment = (hashIndex >= 0 ? afterAt.slice(0, hashIndex) : afterAt).trim();
  if (!segment) return null;

  const words = segment.split(/\s+/);
  for (let take = words.length; take >= 1; take -= 1) {
    const candidate = words.slice(0, take).join(' ');
    const dueAt = parseWhen(candidate, now);
    if (dueAt !== null) {
      return { raw: `@${candidate}`, dueAt };
    }
  }
  return null;
}

/** 从文本中移除指定子串（只移除第一处），并清理多余空白 */
function removeToken(text: string, token: string): string {
  if (!token) return text;
  const index = text.indexOf(token);
  if (index < 0) return text;
  return `${text.slice(0, index)} ${text.slice(index + token.length)}`.replace(/\s+/g, ' ').trim();
}

export function parseQuickInput(
  input: string,
  now: Date = new Date(),
  options: QuickParseInputOptions = {},
): QuickParseResult {
  const defaultRemind = options.defaultRemindBeforeMinutes ?? 10;
  let rest = input.trim();
  let kind: 'note' | 'todo' = 'note';

  if (TODO_PREFIX.test(rest)) {
    kind = 'todo';
    rest = rest.replace(TODO_PREFIX, '');
  }

  const tags: string[] = [];
  const seen = new Set<string>();
  rest = rest.replace(TAG_PATTERN, (match, lead: string, tag: string) => {
    const normalized = tag.trim();
    const dedupeKey = normalized.toLowerCase();
    if (normalized && !seen.has(dedupeKey) && tags.length < 8) {
      seen.add(dedupeKey);
      tags.push(normalized);
    }
    return lead;
  }).replace(/\s+/g, ' ').trim();

  const time = extractTimeToken(rest, now);
  let dueAt = 0;
  let remindBeforeMinutes = defaultRemind;
  let matchedTimeToken: string | null = null;
  if (time) {
    dueAt = time.dueAt;
    matchedTimeToken = time.raw;
    // 显式写了时间，就按时间点提醒，避免再叠加提前量
    remindBeforeMinutes = 0;
    rest = removeToken(rest, time.raw);
  }

  rest = rest.replace(/\s+/g, ' ').trim();
  return {
    kind,
    title: rest,
    tags,
    dueAt,
    remindBeforeMinutes,
    matchedTimeToken,
  };
}

/** 供 UI 在输入框下方做即时提示：只解析不回写 */
export function previewQuickInput(
  input: string,
  now: Date = new Date(),
  options: QuickParseInputOptions = {},
): QuickParseResult | null {
  if (!input.trim()) return null;
  const parsed = parseQuickInput(input, now, options);
  if (parsed.kind === 'note' && parsed.tags.length === 0 && parsed.dueAt === 0) return null;
  return parsed;
}
