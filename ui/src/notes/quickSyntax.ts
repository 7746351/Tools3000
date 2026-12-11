/**
 * 速记语法解析：把一行输入拆成「待办/随笔 + 标签 + 提醒时间」。
 *
 * 语法（与 InkPin 的速记习惯保持一致，但实现完全独立）：
 *   [] 检查安装包 #发布 @30m       → 待办，标签「发布」，30 分钟后提醒
 *   - [ ] 给客户回邮件 #工作 @明天 9:00
 *   随手记一句话 #灵感              → 普通随笔
 *
 * 时间支持：
 *   相对   30m / 2小时 / 半小时 / 一个半小时 / 3天后
 *   日     今天 / 明天 / 后天 / 大后天 / 今晚 / 明早 / 下周X / 周五 / 周末
 *   日期   20号 / 下个月5号 / 12-20 / 12月20日 / 2026-12-20
 *   钟点   18:00 / 9点 / 9点半 / 9点一刻 / 9点15 / 下午3点 / 晚上8点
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

interface ClockParts {
  hour: number;
  minute: number;
}

const CN_DIGITS: Record<string, number> = {
  零: 0, 一: 1, 二: 2, 两: 2, 三: 3, 四: 4,
  五: 5, 六: 6, 七: 7, 八: 8, 九: 9,
};

/** 中文数字转整数，支持 0-99（十、十五、二十、二十三） */
function cnToInt(text: string): number | null {
  if (!text) return null;
  if (/^\d+$/.test(text)) return Number(text);
  if (text === '十') return 10;
  if (text.length === 1 && text in CN_DIGITS) return CN_DIGITS[text];
  const match = text.match(/^([一二两三四五六七八九])?十([一二三四五六七八九])?$/);
  if (match) {
    return (match[1] ? CN_DIGITS[match[1]] : 1) * 10 + (match[2] ? CN_DIGITS[match[2]] : 0);
  }
  return null;
}

/** 统一大小写、全角数字/冒号、中文数字，以及「半小时」「一刻钟」等口语 */
function normalizeToken(raw: string): string {
  let token = raw.trim().toLowerCase().replace(/：/g, ':').replace(/\u3000/g, ' ');
  token = token.replace(/[０-９]/g, (ch) => String(ch.charCodeAt(0) - 0xfee0));
  token = token
    .replace(/([零一二两三四五六七八九十]{1,3})\s*点/g, (whole, num: string) => {
      const value = cnToInt(num);
      return value === null ? whole : `${value}点`;
    })
    .replace(/([零一二两三四五六七八九十]{1,3})\s*[号日]/g, (whole, num: string) => {
      const value = cnToInt(num);
      return value === null ? whole : `${value}${whole.slice(-1)}`;
    })
    .replace(/([零一二两三四五六七八九十]{1,3})\s*月/g, (whole, num: string) => {
      const value = cnToInt(num);
      return value === null ? whole : `${value}月`;
    });
  return token
    .replace(/一个半小时|一个半钟头/g, '90分')
    .replace(/半个小时|半小时|半钟头/g, '30分')
    .replace(/一刻钟/g, '15分');
}

/** 时钟片段：9:30 / 9点 / 9点半 / 9点一刻 / 9点15分 */
const CLOCK_CORE = String.raw`(\d{1,2})\s*(?::\s*(\d{2})|点\s*(?:(半)|(一刻)|(三刻)|(\d{1,2})\s*分?)?)?`;
const PERIOD_SRC = '凌晨|清晨|早晨|早上|上午|中午|下午|傍晚|晚上|夜里|夜间';
const DAY_WORDS_SRC = '大后天|dayaftertomorrow|后天|dayafter|明天|明日|tomorrow|今天|今日|today';

const DAY_OFFSETS: Record<string, number> = {
  大后天: 3, dayaftertomorrow: 3,
  后天: 2, dayafter: 2,
  明天: 1, 明日: 1, tomorrow: 1,
  今天: 0, 今日: 0, today: 0,
};

function clockFromMatch(match: RegExpMatchArray, hourIndex: number): ClockParts | null {
  const hourText = match[hourIndex];
  if (!hourText) return null;
  const hour = Number(hourText);
  let minute = 0;
  const colonMinute = match[hourIndex + 1];
  const half = match[hourIndex + 2];
  const quarter = match[hourIndex + 3];
  const threeQuarter = match[hourIndex + 4];
  const minuteAfterPoint = match[hourIndex + 5];
  if (colonMinute) minute = Number(colonMinute);
  else if (minuteAfterPoint) minute = Number(minuteAfterPoint);
  else if (half) minute = 30;
  else if (quarter) minute = 15;
  else if (threeQuarter) minute = 45;
  if (!validHourMinute(hour, minute)) return null;
  return { hour, minute };
}

/** 上午/下午等词对小时数的修正 */
function applyPeriod(hour: number, period?: string | null): number {
  if (!period) return hour;
  if (/下午|傍晚/.test(period)) return hour < 12 ? hour + 12 : hour;
  if (/晚上|夜里|夜间/.test(period)) {
    if (hour === 12) return 0;
    return hour < 12 ? hour + 12 : hour;
  }
  if (/中午/.test(period)) return hour < 11 ? hour + 12 : hour;
  if (/凌晨/.test(period)) return hour === 12 ? 0 : hour;
  return hour;
}

/** 只给时段不给钟点时，取一个有意义的默认时刻 */
function defaultHourForPeriod(period: string | undefined | null, fallback: number): number {
  if (!period) return fallback;
  if (/凌晨/.test(period)) return 6;
  if (/清晨|早晨|早上|上午/.test(period)) return 9;
  if (/中午/.test(period)) return 12;
  if (/下午/.test(period)) return 15;
  if (/傍晚/.test(period)) return 18;
  if (/晚上|夜里|夜间/.test(period)) return 20;
  return fallback;
}

function shiftDays(date: Date, days: number): Date {
  return new Date(date.getTime() + days * 86_400_000);
}

function buildMoment(day: Date, clock: ClockParts | null, fallbackHour: number, period?: string | null): Date | null {
  const hour = clock ? applyPeriod(clock.hour, period) : defaultHourForPeriod(period, fallbackHour);
  const minute = clock ? clock.minute : 0;
  if (!validHourMinute(hour, minute)) return null;
  return withTime(day, hour, minute);
}

function daysToNextMonday(base: Date): number {
  const mondayBasedToday = (base.getDay() + 6) % 7;
  return 7 - mondayBasedToday;
}

/**
 * 解析单个时间表达式，支持：
 *   相对：30m / 2小时 / 半小时 / 一个半小时 / 3天后
 *   日：今天 / 明天 / 后天 / 大后天 / 今晚 / 明早 / 下周X / 周五 / 周末
 *   日期：20号 / 下个月5号 / 12-20 / 12月20日 / 2026-12-20
 *   钟点：18:00 / 9点 / 9点半 / 9点一刻 / 9点15 / 下午3点 / 晚上8点
 */
export function parseWhen(raw: string, now: Date = new Date()): number | null {
  const token = normalizeToken(raw);
  if (!token) return null;

  // 1) 相对时长：30m / 2小时 / 3天后 / 1.5h
  const relative = token.match(
    /^(\d+(?:\.\d+)?)\s*(m|min|mins|minute|minutes|分钟|分|h|hr|hour|hours|小时|时|d|day|days|天|日|w|week|weeks|周|星期|s|sec|second|seconds|秒)(后|之后|以后)?$/,
  );
  // 「3日」默认指 3 号，只有「3日后」才按三天后处理
  if (relative && !(relative[2] === '日' && !relative[3])) {
    const amount = Number(relative[1]);
    const unit = relative[2];
    const unitMs = /^(m|min|mins|minute|minutes|分钟|分)$/.test(unit)
      ? 60_000
      : /^(h|hr|hour|hours|小时|时)$/.test(unit)
        ? 3_600_000
        : /^(w|week|weeks|周|星期)$/.test(unit)
          ? 604_800_000
          : /^(s|sec|second|seconds|秒)$/.test(unit)
            ? 1_000
            : 86_400_000;
    if (!Number.isFinite(amount) || amount <= 0) return null;
    return toEpochSeconds(new Date(now.getTime() + amount * unitMs));
  }

  if (/^(now|现在|此刻|马上)$/.test(token)) return toEpochSeconds(now);

  // 2) 今天/明天/后天/大后天 + 时段 + 钟点
  const dayMatch = token.match(
    new RegExp(`^(${DAY_WORDS_SRC})(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (dayMatch) {
    const offset = DAY_OFFSETS[dayMatch[1]] ?? 0;
    const clock = clockFromMatch(dayMatch, 3);
    const moment = buildMoment(shiftDays(startOfDay(now), offset), clock, 9, dayMatch[2]);
    return moment ? toEpochSeconds(moment) : null;
  }

  // 3) 今晚/明晚/今早/明早（口语短形式，可再跟时段或钟点）
  const shortMatch = token.match(
    new RegExp(`^(今晚|今夜|明晚|明早|今早)(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (shortMatch) {
    const table: Record<string, { offset: number; hour: number }> = {
      今晚: { offset: 0, hour: 20 },
      今夜: { offset: 0, hour: 20 },
      明晚: { offset: 1, hour: 20 },
      明早: { offset: 1, hour: 9 },
      今早: { offset: 0, hour: 9 },
    };
    const spec = table[shortMatch[1]];
    const clock = clockFromMatch(shortMatch, 3);
    // 「今晚 8 点」里的 8 点按晚上理解，不能当成早上 8 点
    const periodHint = shortMatch[2] ?? (/晚|夜/.test(shortMatch[1]) ? '晚上' : '早上');
    let moment = buildMoment(shiftDays(startOfDay(now), spec.offset), clock, spec.hour, periodHint);
    if (!moment) return null;
    // 「今晚 8 点」如果已经过了，顺延到明天同一时刻，避免一创建就是逾期
    if (spec.offset === 0 && moment.getTime() <= now.getTime()) {
      moment = shiftDays(moment, 1);
    }
    return toEpochSeconds(moment);
  }

  // 4) 下周一 / 下星期天
  const nextWeekMatch = token.match(
    new RegExp(`^下\\s*(?:周|星期|礼拜)\\s*([一二三四五六日天1-7])(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (nextWeekMatch) {
    const key = nextWeekMatch[1];
    const target = WEEKDAY_INDEX[key] ?? Number(key) % 7;
    if (!Number.isFinite(target)) return null;
    const base = startOfDay(now);
    const delta = daysToNextMonday(base) + ((target + 6) % 7);
    const clock = clockFromMatch(nextWeekMatch, 3);
    const moment = buildMoment(shiftDays(base, delta), clock, 9, nextWeekMatch[2]);
    return moment ? toEpochSeconds(moment) : null;
  }

  // 5) 周五 / 星期五 / 礼拜天
  const weekdayMatch = token.match(
    new RegExp(`^(?:周|星期|礼拜)\\s*([一二三四五六日天1-7])(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (weekdayMatch) {
    const key = weekdayMatch[1];
    const target = WEEKDAY_INDEX[key] ?? Number(key) % 7;
    if (!Number.isFinite(target)) return null;
    const base = startOfDay(now);
    const clock = clockFromMatch(weekdayMatch, 3);
    let delta = (target - base.getDay() + 7) % 7;
    let moment = buildMoment(shiftDays(base, delta), clock, 9, weekdayMatch[2]);
    if (!moment) return null;
    if (delta === 0 && moment.getTime() <= now.getTime()) {
      delta = 7;
      moment = buildMoment(shiftDays(base, delta), clock, 9, weekdayMatch[2]);
      if (!moment) return null;
    }
    return toEpochSeconds(moment);
  }

  // 6) 周末 / 下周末（默认周六）
  const weekendMatch = token.match(
    new RegExp(`^(下)?\\s*周末(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (weekendMatch) {
    const base = startOfDay(now);
    const isNext = Boolean(weekendMatch[1]);
    let delta = isNext
      ? daysToNextMonday(base) + 5
      : (6 - base.getDay() + 7) % 7;
    const clock = clockFromMatch(weekendMatch, 3);
    let moment = buildMoment(shiftDays(base, delta), clock, 9, weekendMatch[2]);
    if (!moment) return null;
    if (!isNext && delta === 0 && moment.getTime() <= now.getTime()) {
      delta = 7;
      moment = buildMoment(shiftDays(base, delta), clock, 9, weekendMatch[2]);
      if (!moment) return null;
    }
    return toEpochSeconds(moment);
  }

  // 7) 下个月5号
  const nextMonthDayMatch = token.match(
    new RegExp(`^下\\s*个?\\s*月\\s*(\\d{1,2})\\s*[号日](?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (nextMonthDayMatch) {
    const day = Number(nextMonthDayMatch[1]);
    if (day < 1 || day > 31) return null;
    const year = now.getFullYear();
    const month = now.getMonth() + 1;
    const lastDay = new Date(year, month + 1, 0).getDate();
    const clock = clockFromMatch(nextMonthDayMatch, 3);
    const moment = buildMoment(
      new Date(year, month, Math.min(day, lastDay)),
      clock,
      9,
      nextMonthDayMatch[2],
    );
    return moment ? toEpochSeconds(moment) : null;
  }

  // 8) 本月的 20 号 / 20 日
  const dayOfMonthMatch = token.match(
    new RegExp(`^(\\d{1,2})\\s*[号日](?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (dayOfMonthMatch) {
    const day = Number(dayOfMonthMatch[1]);
    if (day < 1 || day > 31) return null;
    const clock = clockFromMatch(dayOfMonthMatch, 3);
    const lastDayThisMonth = new Date(now.getFullYear(), now.getMonth() + 1, 0).getDate();
    let moment = buildMoment(
      new Date(now.getFullYear(), now.getMonth(), Math.min(day, lastDayThisMonth)),
      clock,
      9,
      dayOfMonthMatch[2],
    );
    if (!moment) return null;
    if (moment.getTime() <= now.getTime()) {
      const nextMonth = now.getMonth() + 1;
      const lastDayNextMonth = new Date(now.getFullYear(), nextMonth + 1, 0).getDate();
      moment = buildMoment(
        new Date(now.getFullYear(), nextMonth, Math.min(day, lastDayNextMonth)),
        clock,
        9,
        dayOfMonthMatch[2],
      );
      if (!moment) return null;
    }
    return toEpochSeconds(moment);
  }

  // 9) 2026-12-20 [14:30]
  const fullDateMatch = token.match(
    new RegExp(`^(\\d{4})\\s*[-/.]\\s*(\\d{1,2})\\s*[-/.]\\s*(\\d{1,2})(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (fullDateMatch) {
    const year = Number(fullDateMatch[1]);
    const month = Number(fullDateMatch[2]);
    const day = Number(fullDateMatch[3]);
    if (month < 1 || month > 12 || day < 1 || day > 31) return null;
    const clock = clockFromMatch(fullDateMatch, 5);
    const moment = buildMoment(new Date(year, month - 1, day), clock, 9, fullDateMatch[4]);
    return moment ? toEpochSeconds(moment) : null;
  }

  // 10) 12-20 / 12月20日 [14:30]
  const monthDayMatch = token.match(
    new RegExp(`^(\\d{1,2})\\s*(?:[-/]|月)\\s*(\\d{1,2})\\s*[日号]?(?:\\s*(${PERIOD_SRC}))?\\s*(?:${CLOCK_CORE})?$`, 'u'),
  );
  if (monthDayMatch) {
    const month = Number(monthDayMatch[1]);
    const day = Number(monthDayMatch[2]);
    if (month < 1 || month > 12 || day < 1 || day > 31) return null;
    const clock = clockFromMatch(monthDayMatch, 4);
    let moment = buildMoment(new Date(now.getFullYear(), month - 1, day), clock, 9, monthDayMatch[3]);
    if (!moment) return null;
    if (moment.getTime() <= now.getTime()) {
      moment = buildMoment(new Date(now.getFullYear() + 1, month - 1, day), clock, 9, monthDayMatch[3]);
      if (!moment) return null;
    }
    return toEpochSeconds(moment);
  }

  // 11) 下午3点 / 晚上8点半（没有日期，取最近一次）
  const periodClockMatch = token.match(new RegExp(`^(${PERIOD_SRC})\\s*(?:${CLOCK_CORE})$`, 'u'));
  if (periodClockMatch) {
    const clock = clockFromMatch(periodClockMatch, 2);
    if (!clock) return null;
    let moment = buildMoment(startOfDay(now), clock, 9, periodClockMatch[1]);
    if (!moment) return null;
    if (moment.getTime() <= now.getTime()) {
      moment = shiftDays(moment, 1);
    }
    return toEpochSeconds(moment);
  }

  // 12) 纯钟点：18:00 / 9点 / 9点半 / 9点一刻
  const clockOnlyMatch = token.match(new RegExp(`^(?:${CLOCK_CORE})$`, 'u'));
  if (clockOnlyMatch) {
    const clock = clockFromMatch(clockOnlyMatch, 1);
    if (!clock) return null;
    let moment = buildMoment(startOfDay(now), clock, 9, null);
    if (!moment) return null;
    if (moment.getTime() <= now.getTime()) {
      moment = shiftDays(moment, 1);
    }
    return toEpochSeconds(moment);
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
  rest = rest.replace(TAG_PATTERN, (_match, lead: string, tag: string) => {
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
