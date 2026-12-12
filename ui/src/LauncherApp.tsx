import { useCallback, useEffect, useMemo, useRef, useState, type KeyboardEvent } from 'react';
import { useTranslation } from 'react-i18next';
import {
  AppWindow,
  Calculator,
  CornerDownLeft,
  Globe,
  Plus,
  Search,
  Sparkles,
  Terminal,
  X,
} from 'lucide-react';
import { bridgeRequest } from './hooks/useBridge';
import './pages/LauncherPage.css';

interface AppResult {
  name: string;
  path: string;
  resultType?: string;
  commandId?: string;
  commandHint?: string;
  appSource?: string;
}

interface FavoriteItem {
  name: string;
  path: string;
  icon?: string;
}

interface LauncherResponse {
  success?: boolean;
  apps?: AppResult[];
  commands?: AppResult[];
}

type ItemKind = 'app' | 'command' | 'calc' | 'web' | 'url';

interface LauncherItem {
  key: string;
  kind: ItemKind;
  title: string;
  subtitle: string;
  payload: string;
  commandId?: string;
}

interface RecentEntry {
  title: string;
  kind: ItemKind;
  payload: string;
  commandId?: string;
}

const RECENT_KEY = 'tools3000:launcher-recent';
const RECENT_LIMIT = 6;

/** 安全算式求值：仅支持 + - * / % ^ 与括号，不经过 eval。 */
function evaluateExpression(raw: string): number | null {
  const input = raw.replace(/[×✕]/g, '*').replace(/[÷]/g, '/').replace(/，/g, ',').trim();
  if (!/^[\d\s+\-*/%^().]+$/.test(input)) return null;
  if (!/[+\-*/%^]/.test(input)) return null;
  let index = 0;

  const skipSpaces = () => {
    while (index < input.length && input[index] === ' ') index += 1;
  };

  const parseFactor = (): number => {
    skipSpaces();
    if (input[index] === '(') {
      index += 1;
      const value = parseSum();
      skipSpaces();
      if (input[index] === ')') index += 1;
      return value;
    }
    if (input[index] === '-') {
      index += 1;
      return -parseFactor();
    }
    if (input[index] === '+') {
      index += 1;
      return parseFactor();
    }
    const start = index;
    while (index < input.length && /[\d.]/.test(input[index])) index += 1;
    if (start === index) throw new Error('invalid expression');
    const value = Number.parseFloat(input.slice(start, index));
    if (!Number.isFinite(value)) throw new Error('invalid number');
    skipSpaces();
    if (input[index] === '%') {
      index += 1;
      return value / 100;
    }
    return value;
  };

  const parsePower = (): number => {
    const base = parseFactor();
    skipSpaces();
    if (input[index] === '^') {
      index += 1;
      return base ** parsePower();
    }
    return base;
  };

  const parseProduct = (): number => {
    let value = parsePower();
    for (;;) {
      skipSpaces();
      const op = input[index];
      if (op !== '*' && op !== '/' && op !== '%') break;
      index += 1;
      const rhs = parsePower();
      if (op === '*') value *= rhs;
      else if (op === '/') value /= rhs;
      else value %= rhs;
    }
    return value;
  };

  const parseSum = (): number => {
    let value = parseProduct();
    for (;;) {
      skipSpaces();
      const op = input[index];
      if (op !== '+' && op !== '-') break;
      index += 1;
      const rhs = parseProduct();
      value = op === '+' ? value + rhs : value - rhs;
    }
    return value;
  };

  try {
    const result = parseSum();
    skipSpaces();
    if (index !== input.length || !Number.isFinite(result)) return null;
    return result;
  } catch {
    return null;
  }
}

function formatNumber(value: number): string {
  if (Number.isInteger(value)) return String(value);
  return String(Number.parseFloat(value.toFixed(10)));
}

function looksLikeUrl(text: string): boolean {
  return /^(https?:\/\/|www\.)\S+$/i.test(text.trim());
}

function loadRecent(): RecentEntry[] {
  try {
    const raw = localStorage.getItem(RECENT_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw) as RecentEntry[];
    return Array.isArray(parsed) ? parsed.filter((item) => item && item.title && item.payload) : [];
  } catch {
    return [];
  }
}

function saveRecent(entries: RecentEntry[]) {
  try {
    localStorage.setItem(RECENT_KEY, JSON.stringify(entries.slice(0, RECENT_LIMIT)));
  } catch {
    // 存储不可用时仅丢弃历史，不影响启动
  }
}

async function copyText(text: string) {
  try {
    await navigator.clipboard.writeText(text);
    return;
  } catch {
    const area = document.createElement('textarea');
    area.value = text;
    area.style.position = 'fixed';
    area.style.opacity = '0';
    document.body.appendChild(area);
    area.select();
    document.execCommand('copy');
    document.body.removeChild(area);
  }
}

export function LauncherApp() {
  const { t, i18n } = useTranslation();
  const [query, setQuery] = useState('');
  const [apps, setApps] = useState<AppResult[]>([]);
  const [commands, setCommands] = useState<AppResult[]>([]);
  const [selected, setSelected] = useState(0);
  const [shortcut, setShortcut] = useState('Alt+Space');
  const [recent, setRecent] = useState<RecentEntry[]>(() => loadRecent());
  const [favorites, setFavorites] = useState<FavoriteItem[]>([]);
  const inputRef = useRef<HTMLInputElement>(null);
  const listRef = useRef<HTMLDivElement>(null);

  const preferChinese = i18n.language.toLowerCase().startsWith('zh');

  const applyFavorites = useCallback((result: { items?: FavoriteItem[] } | null) => {
    if (Array.isArray(result?.items)) setFavorites(result.items);
  }, []);

  const reloadFavorites = useCallback(() => {
    bridgeRequest<{ items?: FavoriteItem[] }>('launcher.getFavorites')
      .then(applyFavorites)
      .catch(() => {});
  }, [applyFavorites]);

  useEffect(() => {
    inputRef.current?.focus();
    bridgeRequest<{ shortcut?: string }>('launcher.getShortcut')
      .then((result) => {
        if (result?.shortcut) setShortcut(result.shortcut);
      })
      .catch(() => {});
    reloadFavorites();
  }, [reloadFavorites]);

  const addFavorite = useCallback(async (path: string, name?: string) => {
    try {
      const result = await bridgeRequest<{ success?: boolean; items?: FavoriteItem[] }>(
        'launcher.addFavorite',
        { path, name: name ?? '' },
      );
      applyFavorites(result);
    } catch {
      // 忽略单次失败，保持输入不中断
    }
  }, [applyFavorites]);

  const removeFavorite = useCallback(async (path: string) => {
    try {
      const result = await bridgeRequest<{ items?: FavoriteItem[] }>(
        'launcher.removeFavorite',
        { path },
      );
      applyFavorites(result);
    } catch {
      // 同上
    }
  }, [applyFavorites]);

  const pickFavorite = useCallback(async () => {
    try {
      const picked = await bridgeRequest<{ success?: boolean; path?: string; name?: string }>(
        'launcher.pickFavorite',
      );
      if (picked?.success && picked.path) {
        await addFavorite(picked.path, picked.name);
      }
    } catch {
      // 用户取消或对话框不可用时静默
    }
  }, [addFavorite]);

  useEffect(() => {
    let alive = true;
    const timer = window.setTimeout(() => {
      bridgeRequest<LauncherResponse>('launcher.search', {
        query: query.trim(),
        limit: 12,
        preferChinese,
      })
        .then((result) => {
          if (!alive) return;
          setApps(Array.isArray(result?.apps) ? result.apps : []);
          setCommands(Array.isArray(result?.commands) ? result.commands : []);
        })
        .catch(() => {
          if (!alive) return;
          setApps([]);
          setCommands([]);
        });
    }, 110);
    return () => {
      alive = false;
      window.clearTimeout(timer);
    };
  }, [query, preferChinese]);

  const trimmed = query.trim();

  const items = useMemo(() => {
    const list: LauncherItem[] = [];
    const calcValue = trimmed ? evaluateExpression(trimmed) : null;
    if (calcValue !== null) {
      list.push({
        key: 'calc',
        kind: 'calc',
        title: formatNumber(calcValue),
        subtitle: t('launcher.calcCopy'),
        payload: formatNumber(calcValue),
      });
    }
    if (trimmed && looksLikeUrl(trimmed)) {
      const url = /^https?:\/\//i.test(trimmed) ? trimmed : `https://${trimmed}`;
      list.push({
        key: 'url',
        kind: 'url',
        title: trimmed,
        subtitle: t('launcher.openUrl'),
        payload: url,
      });
    }
    commands.forEach((command) => {
      list.push({
        key: `cmd:${command.commandId ?? command.path}`,
        kind: 'command',
        title: command.name,
        subtitle: command.commandHint || t('launcher.groupCommands'),
        payload: command.path,
        commandId: command.commandId,
      });
    });
    apps.forEach((app) => {
      list.push({
        key: `app:${app.path}`,
        kind: 'app',
        title: app.name,
        subtitle: app.path,
        payload: app.path,
      });
    });
    if (trimmed) {
      list.push({
        key: 'web',
        kind: 'web',
        title: t('launcher.webSearch', { query: trimmed }),
        subtitle: t('launcher.webHint'),
        payload: `https://www.bing.com/search?q=${encodeURIComponent(trimmed)}`,
      });
    }
    return list;
  }, [apps, commands, t, trimmed]);

  const visibleItems = useMemo(() => {
    if (trimmed) return items;
    return recent.slice(0, 8).map<LauncherItem>((entry) => ({
      key: `recent:${entry.kind}:${entry.payload}`,
      kind: entry.kind,
      title: entry.title,
      subtitle: t('launcher.groupRecent'),
      payload: entry.payload,
      commandId: entry.commandId,
    }));
  }, [items, recent, t, trimmed]);

  useEffect(() => {
    setSelected(0);
  }, [query, visibleItems.length]);

  const pushRecent = useCallback((item: LauncherItem) => {
    if (item.kind === 'web' && trimmed === '') return;
    const entry: RecentEntry = {
      title: item.title,
      kind: item.kind,
      payload: item.payload,
      commandId: item.commandId,
    };
    setRecent((prev) => {
      const next = [entry, ...prev.filter((item2) => item2.payload !== entry.payload)].slice(0, RECENT_LIMIT);
      saveRecent(next);
      return next;
    });
  }, [trimmed]);

  const execute = useCallback(async (item: LauncherItem) => {
    if (item.kind === 'calc') {
      await copyText(item.payload);
      window.setTimeout(() => void bridgeRequest('launcher.hide'), 60);
      return;
    }
    pushRecent(item);
    if (item.kind === 'web' || item.kind === 'url') {
      await bridgeRequest('launcher.openUrl', { url: item.payload });
      return;
    }
    await bridgeRequest('launcher.open', {
      path: item.payload,
      resultType: item.kind === 'command' ? 'command' : 'app',
      commandId: item.commandId ?? '',
    });
  }, [pushRecent]);

  const onKeyDown = (event: KeyboardEvent<HTMLInputElement>) => {
    if (event.key === 'Escape') {
      event.preventDefault();
      void bridgeRequest('launcher.hide');
      return;
    }
    if (event.key === 'ArrowDown') {
      event.preventDefault();
      setSelected((prev) => (visibleItems.length === 0 ? 0 : (prev + 1) % visibleItems.length));
      return;
    }
    if (event.key === 'ArrowUp') {
      event.preventDefault();
      setSelected((prev) => (visibleItems.length === 0 ? 0 : (prev - 1 + visibleItems.length) % visibleItems.length));
      return;
    }
    if (event.key === 'Enter') {
      event.preventDefault();
      const item = visibleItems[selected];
      if (item) void execute(item);
    }
  };

  useEffect(() => {
    const node = listRef.current?.querySelector<HTMLElement>(`[data-index="${selected}"]`);
    node?.scrollIntoView({ block: 'nearest' });
  }, [selected]);

  const iconFor = (kind: ItemKind) => {
    switch (kind) {
      case 'command':
        return <Terminal size={16} />;
      case 'calc':
        return <Calculator size={16} />;
      case 'web':
      case 'url':
        return <Globe size={16} />;
      default:
        return <AppWindow size={16} />;
    }
  };

  return (
    <div className="launcher-app">
      <div className="launcher-search">
        <Search size={18} className="launcher-search__icon" />
        <input
          ref={inputRef}
          className="launcher-search__input"
          value={query}
          placeholder={t('launcher.placeholder')}
          onChange={(event) => setQuery(event.target.value)}
          onKeyDown={onKeyDown}
          spellCheck={false}
          autoComplete="off"
        />
        <kbd className="launcher-search__kbd">{shortcut}</kbd>
      </div>

      <div className="launcher-list" ref={listRef} role="listbox" aria-label={t('launcher.placeholder')}>
        {!trimmed && (
          <div className="launcher-favorites">
            <div className="launcher-section-title">{t('launcher.favorites')}</div>
            <div className="launcher-favorites__grid">
              {favorites.map((favorite) => (
                <div className="launcher-fav" key={favorite.path}>
                  <button
                    type="button"
                    className="launcher-fav__main"
                    title={favorite.path}
                    onClick={() => void execute({
                      key: `fav:${favorite.path}`,
                      kind: 'app',
                      title: favorite.name,
                      subtitle: favorite.path,
                      payload: favorite.path,
                    })}
                  >
                    {favorite.icon ? (
                      <img className="launcher-fav__icon" src={favorite.icon} alt="" />
                    ) : (
                      <span className="launcher-fav__letter">{favorite.name.slice(0, 1)}</span>
                    )}
                    <span className="launcher-fav__name">{favorite.name}</span>
                  </button>
                  <button
                    type="button"
                    className="launcher-fav__remove"
                    title={t('launcher.removeFavorite')}
                    aria-label={t('launcher.removeFavorite')}
                    onClick={() => void removeFavorite(favorite.path)}
                  >
                    <X size={12} />
                  </button>
                </div>
              ))}
              <button type="button" className="launcher-fav launcher-fav--add" onClick={() => void pickFavorite()}>
                <Plus size={18} />
                <span className="launcher-fav__name">{t('launcher.addFavorite')}</span>
              </button>
            </div>
          </div>
        )}
        {visibleItems.length === 0 && (
          <p className="launcher-empty">{t('launcher.empty')}</p>
        )}
        {visibleItems.map((item, index) => (
          <button
            key={item.key}
            type="button"
            role="option"
            aria-selected={index === selected}
            data-index={index}
            className={`launcher-item${index === selected ? ' is-active' : ''}`}
            onMouseEnter={() => setSelected(index)}
            onClick={() => void execute(item)}
          >
            <span className={`launcher-item__icon launcher-item__icon--${item.kind}`} aria-hidden="true">
              {iconFor(item.kind)}
            </span>
            <span className="launcher-item__text">
              <span className="launcher-item__title">{item.title}</span>
              <span className="launcher-item__subtitle">{item.subtitle}</span>
            </span>
            {item.kind === 'app' && (
              <span
                role="button"
                tabIndex={-1}
                className="launcher-item__pin"
                title={t('launcher.addFavorite')}
                onClick={(event) => {
                  event.stopPropagation();
                  void addFavorite(item.payload, item.title);
                }}
              >
                <Plus size={13} />
              </span>
            )}
            {item.kind === 'calc' && <Sparkles size={14} className="launcher-item__hint" />}
            {index === selected && <CornerDownLeft size={14} className="launcher-item__hint" />}
          </button>
        ))}
      </div>

      <div className="launcher-footer">
        <span className="launcher-footer__hint">{t('launcher.hintNavigate')}</span>
        <span className="launcher-footer__hint">{t('launcher.hintRun')}</span>
        <span className="launcher-footer__hint">{t('launcher.hintClose')}</span>
      </div>
    </div>
  );
}

export default LauncherApp;
