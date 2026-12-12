import {
  useCallback,
  useEffect,
  useMemo,
  useRef,
  useState,
  type DragEvent as ReactDragEvent,
  type KeyboardEvent,
} from 'react';
import { useTranslation } from 'react-i18next';
import {
  AppWindow,
  ArrowLeft,
  Calculator,
  CornerDownLeft,
  Globe,
  LayoutGrid,
  Plus,
  Search,
  Sparkles,
  Terminal,
  X,
} from 'lucide-react';
import { bridgeRequest, useBridgeEvent } from './hooks/useBridge';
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
  col?: number;
  row?: number;
}

interface PositionedFavorite extends FavoriteItem {
  col: number;
  row: number;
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

interface GridCell {
  col: number;
  row: number;
}

interface DroppedFileWithPath extends File {
  path?: string;
}

const RECENT_KEY = 'tools3000:launcher-recent';
const RECENT_LIMIT = 6;
const FAVORITES_LIMIT = 24;
const GRID_MIN_CELL_WIDTH = 88;
const GRID_GAP = 8;
const GRID_ROW_HEIGHT = 96;

const cellKey = (col: number, row: number) => `${col}:${row}`;

/** 为没有坐标的旧数据/新增数据寻找最小的空闲网格位置。 */
function positionFavorites(items: FavoriteItem[], cols: number): PositionedFavorite[] {
  const occupied = new Set<string>();
  const positioned: PositionedFavorite[] = [];
  const deferred: FavoriteItem[] = [];
  const normalizedCols = Math.max(1, cols);

  const isFree = (col: number, row: number) =>
    col >= 0 && col < normalizedCols && row >= 0 && !occupied.has(cellKey(col, row));

  for (const item of items) {
    const col = Number(item.col);
    const row = Number(item.row);
    if (Number.isInteger(col) && Number.isInteger(row) && isFree(col, row)) {
      occupied.add(cellKey(col, row));
      positioned.push({ ...item, col, row });
    } else {
      deferred.push(item);
    }
  }

  for (const item of deferred) {
    let placed = false;
    for (let row = 0; row < 2000 && !placed; row += 1) {
      for (let col = 0; col < normalizedCols; col += 1) {
        if (!isFree(col, row)) continue;
        occupied.add(cellKey(col, row));
        positioned.push({ ...item, col, row });
        placed = true;
        break;
      }
    }
  }

  return positioned;
}

/** 从锚点开始（含锚点所在行）依次寻找空闲格，不会覆盖已有图标。 */
function freeCellsFrom(
  items: PositionedFavorite[],
  cols: number,
  anchor: GridCell,
  count: number,
): GridCell[] {
  const occupied = new Set(items.map((item) => cellKey(item.col, item.row)));
  const cells: GridCell[] = [];
  const startRow = Math.max(0, anchor.row);
  const startCol = Math.max(0, Math.min(cols - 1, anchor.col));

  for (let row = startRow; row < startRow + 2000 && cells.length < count; row += 1) {
    const firstCol = row === startRow ? startCol : 0;
    for (let col = firstCol; col < cols && cells.length < count; col += 1) {
      if (occupied.has(cellKey(col, row))) continue;
      occupied.add(cellKey(col, row));
      cells.push({ col, row });
    }
  }
  return cells;
}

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
  const [mode, setMode] = useState<'apps' | 'search'>('apps');
  const [query, setQuery] = useState('');
  const [apps, setApps] = useState<AppResult[]>([]);
  const [commands, setCommands] = useState<AppResult[]>([]);
  const [selected, setSelected] = useState(0);
  const [shortcut, setShortcut] = useState('Alt+Space');
  const [recent, setRecent] = useState<RecentEntry[]>(() => loadRecent());
  const [favorites, setFavorites] = useState<FavoriteItem[]>([]);
  const [cols, setCols] = useState(7);
  const [dragActive, setDragActive] = useState(false);
  const [hoverCell, setHoverCell] = useState<GridCell | null>(null);
  const [draggingPath, setDraggingPath] = useState<string | null>(null);
  const [notice, setNotice] = useState('');
  const inputRef = useRef<HTMLInputElement>(null);
  const listRef = useRef<HTMLDivElement>(null);
  const boardRef = useRef<HTMLDivElement>(null);
  const gridRef = useRef<HTMLDivElement>(null);
  const draggingPathRef = useRef<string | null>(null);
  const dropAnchorRef = useRef<GridCell>({ col: 0, row: 0 });
  const noticeTimerRef = useRef<number | null>(null);

  const preferChinese = i18n.language.toLowerCase().startsWith('zh');

  const positioned = useMemo(() => positionFavorites(favorites, cols), [favorites, cols]);

  const showNotice = useCallback((message: string) => {
    setNotice(message);
    if (noticeTimerRef.current !== null) {
      window.clearTimeout(noticeTimerRef.current);
    }
    noticeTimerRef.current = window.setTimeout(() => setNotice(''), 3200);
  }, []);

  useEffect(() => () => {
    if (noticeTimerRef.current !== null) window.clearTimeout(noticeTimerRef.current);
  }, []);

  const applyFavorites = useCallback((result: { items?: FavoriteItem[] } | null) => {
    if (Array.isArray(result?.items)) setFavorites(result.items);
  }, []);

  const reloadFavorites = useCallback(() => {
    bridgeRequest<{ items?: FavoriteItem[] }>('launcher.getFavorites')
      .then(applyFavorites)
      .catch(() => {});
  }, [applyFavorites]);

  useEffect(() => {
    bridgeRequest<{ shortcut?: string }>('launcher.getShortcut')
      .then((result) => {
        if (result?.shortcut) setShortcut(result.shortcut);
      })
      .catch(() => {});
    reloadFavorites();
  }, [reloadFavorites]);

  // 根据实际宽度计算列数，确保拖拽坐标与 CSS 网格一致。
  useEffect(() => {
    if (mode !== 'apps') return;
    const board = boardRef.current;
    if (!board) return;
    const updateCols = () => {
      const style = window.getComputedStyle(board);
      const width = board.clientWidth
        - Number.parseFloat(style.paddingLeft || '0')
        - Number.parseFloat(style.paddingRight || '0');
      const next = Math.max(
        1,
        Math.floor((width + GRID_GAP) / (GRID_MIN_CELL_WIDTH + GRID_GAP)),
      );
      setCols((prev) => (prev === next ? prev : next));
    };
    updateCols();
    const observer = new ResizeObserver(updateCols);
    observer.observe(board);
    return () => observer.disconnect();
  }, [mode]);

  // 阻止 WebView2 把拖入的文件当成导航打开。
  useEffect(() => {
    const hasFiles = (event: DragEvent) =>
      Array.from(event.dataTransfer?.types ?? []).includes('Files');
    const preventFileNavigation = (event: DragEvent) => {
      if (hasFiles(event)) event.preventDefault();
    };
    window.addEventListener('dragover', preventFileNavigation, true);
    window.addEventListener('drop', preventFileNavigation, true);
    return () => {
      window.removeEventListener('dragover', preventFileNavigation, true);
      window.removeEventListener('drop', preventFileNavigation, true);
    };
  }, []);

  const persistLayout = useCallback((items: PositionedFavorite[]) => {
    bridgeRequest('launcher.saveLayout', {
      items: items.map((item) => ({ path: item.path, col: item.col, row: item.row })),
    }).catch(() => {});
  }, []);

  const addPaths = useCallback(async (paths: string[], anchor: GridCell) => {
    const unique = Array.from(new Set(paths.filter(Boolean)));
    if (unique.length === 0) return;
    if (favorites.length >= FAVORITES_LIMIT) {
      showNotice(t('launcher.favoritesFull', { limit: FAVORITES_LIMIT }));
      return;
    }
    const available = Math.max(0, FAVORITES_LIMIT - favorites.length);
    const accepted = unique.slice(0, available);
    const cells = freeCellsFrom(positioned, cols, anchor, accepted.length);
    const entries = accepted.map((path, index) => ({
      path,
      col: cells[index]?.col ?? 0,
      row: cells[index]?.row ?? index,
    }));
    try {
      const result = await bridgeRequest<{
        success?: boolean;
        added?: number;
        failed?: number;
        items?: FavoriteItem[];
      }>('launcher.addFavorite', { paths: entries });
      applyFavorites(result);
      if (result?.failed && result.failed > 0) {
        showNotice(t('launcher.addFailed'));
      } else if (unique.length > accepted.length) {
        showNotice(t('launcher.favoritesFull', { limit: FAVORITES_LIMIT }));
      }
    } catch {
      showNotice(t('launcher.addFailed'));
    }
  }, [applyFavorites, cols, favorites.length, positioned, showNotice, t]);

  useBridgeEvent('launcher.filesDropped', (data) => {
    const record = data && typeof data === 'object' ? data as { paths?: unknown } : null;
    const paths = Array.isArray(record?.paths)
      ? record.paths.filter((value): value is string => typeof value === 'string')
      : [];
    void addPaths(paths, dropAnchorRef.current);
  });

  const removeFavorite = useCallback(async (path: string) => {
    try {
      const result = await bridgeRequest<{ items?: FavoriteItem[] }>(
        'launcher.removeFavorite',
        { path },
      );
      applyFavorites(result);
    } catch {
      // 忽略单次失败，保持操作不中断
    }
  }, [applyFavorites]);

  const pickFavorite = useCallback(async () => {
    if (favorites.length >= FAVORITES_LIMIT) {
      showNotice(t('launcher.favoritesFull', { limit: FAVORITES_LIMIT }));
      return;
    }
    try {
      const picked = await bridgeRequest<{
        success?: boolean;
        path?: string;
        paths?: string[];
        name?: string;
      }>('launcher.pickFavorite');
      if (!picked?.success) return;
      const paths = Array.isArray(picked.paths) && picked.paths.length > 0
        ? picked.paths
        : picked.path ? [picked.path] : [];
      const anchor = freeCellsFrom(positioned, cols, { col: 0, row: 0 }, 1)[0] ?? { col: 0, row: 0 };
      await addPaths(paths, anchor);
    } catch {
      // 用户取消或对话框不可用时静默
    }
  }, [addPaths, cols, favorites.length, positioned, showNotice, t]);

  const openSearch = useCallback(() => {
    setMode('search');
    window.setTimeout(() => inputRef.current?.focus(), 30);
  }, []);

  const backToApps = useCallback(() => {
    setMode('apps');
    setQuery('');
    setApps([]);
    setCommands([]);
  }, []);

  useEffect(() => {
    if (mode !== 'apps') return;
    const onKeyDown = (event: globalThis.KeyboardEvent) => {
      if (event.key === 'Escape') {
        event.preventDefault();
        void bridgeRequest('launcher.hide');
      } else if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'f') {
        event.preventDefault();
        openSearch();
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [mode, openSearch]);

  useEffect(() => {
    let alive = true;
    if (mode !== 'search') return () => { alive = false; };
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
  }, [query, preferChinese, mode]);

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

  const onSearchKeyDown = (event: KeyboardEvent<HTMLInputElement>) => {
    if (event.key === 'Escape') {
      event.preventDefault();
      if (query) {
        setQuery('');
      } else {
        backToApps();
      }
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

  const cellFromPoint = useCallback((clientX: number, clientY: number): GridCell | null => {
    const grid = gridRef.current;
    if (!grid) return null;
    const rect = grid.getBoundingClientRect();
    if (rect.width <= 0) return null;
    const gap = Number.parseFloat(window.getComputedStyle(grid).columnGap || '') || GRID_GAP;
    const cellWidth = (rect.width - (cols - 1) * gap) / cols;
    if (cellWidth <= 0) return null;
    const col = Math.floor((clientX - rect.left) / (cellWidth + gap));
    const row = Math.floor((clientY - rect.top) / (GRID_ROW_HEIGHT + gap));
    if (col < 0 || col >= cols || row < 0) return null;
    return { col, row };
  }, [cols]);

  const moveDraggedTo = useCallback((target: GridCell) => {
    const draggedPath = draggingPathRef.current;
    if (!draggedPath) return;
    const dragged = positioned.find((item) => item.path === draggedPath);
    if (!dragged) return;
    const targetItem = positioned.find(
      (item) => item.col === target.col && item.row === target.row,
    );
    let next: PositionedFavorite[];
    if (targetItem && targetItem.path !== draggedPath) {
      next = positioned.map((item) => {
        if (item.path === draggedPath) return { ...item, col: target.col, row: target.row };
        if (item.path === targetItem.path) return { ...item, col: dragged.col, row: dragged.row };
        return item;
      });
    } else if (!targetItem) {
      next = positioned.map((item) => (
        item.path === draggedPath ? { ...item, col: target.col, row: target.row } : item
      ));
    } else {
      return;
    }
    setFavorites(next);
    persistLayout(next);
  }, [positioned, persistLayout]);

  const resetDragState = useCallback(() => {
    setDragActive(false);
    setHoverCell(null);
    setDraggingPath(null);
    draggingPathRef.current = null;
  }, []);

  const onBoardDragOver = (event: ReactDragEvent<HTMLDivElement>) => {
    const types = Array.from(event.dataTransfer.types ?? []);
    const hasFiles = types.includes('Files');
    if (!hasFiles && !draggingPathRef.current) return;
    event.preventDefault();
    event.dataTransfer.dropEffect = hasFiles ? 'copy' : 'move';
    if (hasFiles) setDragActive(true);
    const cell = cellFromPoint(event.clientX, event.clientY);
    setHoverCell((prev) => (
      prev && cell && prev.col === cell.col && prev.row === cell.row ? prev : cell
    ));
  };

  const onBoardDragLeave = (event: ReactDragEvent<HTMLDivElement>) => {
    const nextTarget = event.relatedTarget as Node | null;
    if (nextTarget && event.currentTarget.contains(nextTarget)) return;
    setDragActive(false);
    setHoverCell(null);
  };

  const onBoardDrop = (event: ReactDragEvent<HTMLDivElement>) => {
    event.preventDefault();
    event.stopPropagation();
    const cell = cellFromPoint(event.clientX, event.clientY) ?? { col: 0, row: 0 };
    const files = Array.from(event.dataTransfer.files ?? []) as DroppedFileWithPath[];
    if (files.length > 0) {
      dropAnchorRef.current = cell;
      const directPaths = files.map((file) => file.path ?? '').filter(Boolean);
      if (directPaths.length === files.length) {
        void addPaths(directPaths, cell);
      } else {
        const webview = window.chrome?.webview;
        if (webview?.postMessageWithAdditionalObjects) {
          try {
            webview.postMessageWithAdditionalObjects(
              JSON.stringify({ method: 'launcher.filesDropped' }),
              files,
            );
          } catch {
            showNotice(t('launcher.dropUnsupported'));
          }
        } else {
          showNotice(t('launcher.dropUnsupported'));
        }
      }
      resetDragState();
      return;
    }
    if (draggingPathRef.current) moveDraggedTo(cell);
    resetDragState();
  };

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
      {mode === 'apps' ? (
        <div className="launcher-topbar">
          <div className="launcher-brand">
            <LayoutGrid size={16} />
            <span>{t('launcher.favorites')}</span>
          </div>
          <div className="launcher-topbar__actions">
            <button
              type="button"
              className="launcher-iconbtn"
              title={t('launcher.searchApps')}
              aria-label={t('launcher.searchApps')}
              onClick={openSearch}
            >
              <Search size={17} />
            </button>
            <button
              type="button"
              className="launcher-iconbtn launcher-iconbtn--accent"
              title={t('launcher.addFavorite')}
              aria-label={t('launcher.addFavorite')}
              onClick={() => void pickFavorite()}
            >
              <Plus size={18} />
            </button>
          </div>
        </div>
      ) : (
        <div className="launcher-search">
          <Search size={18} className="launcher-search__icon" />
          <input
            ref={inputRef}
            className="launcher-search__input"
            value={query}
            placeholder={t('launcher.placeholder')}
            onChange={(event) => setQuery(event.target.value)}
            onKeyDown={onSearchKeyDown}
            spellCheck={false}
            autoComplete="off"
          />
          <button
            type="button"
            className="launcher-iconbtn launcher-search__back"
            title={t('launcher.backToApps')}
            aria-label={t('launcher.backToApps')}
            onClick={backToApps}
          >
            <ArrowLeft size={17} />
          </button>
          <kbd className="launcher-search__kbd">{shortcut}</kbd>
        </div>
      )}

      {mode === 'apps' ? (
        <div
          ref={boardRef}
          className="launcher-board"
          onDragOver={onBoardDragOver}
          onDragLeave={onBoardDragLeave}
          onDrop={onBoardDrop}
        >
          {favorites.length === 0 ? (
            <button type="button" className="launcher-empty-board" onClick={() => void pickFavorite()}>
              <span className="launcher-empty-board__icon"><Plus size={28} /></span>
              <strong>{t('launcher.emptyBoard')}</strong>
              <span>{t('launcher.dropHint')}</span>
            </button>
          ) : (
            <div
              ref={gridRef}
              className="launcher-grid"
              style={{
                gridTemplateColumns: `repeat(${cols}, minmax(0, 1fr))`,
                gridAutoRows: `${GRID_ROW_HEIGHT}px`,
              }}
            >
              {positioned.map((favorite) => {
                const isDragging = draggingPath === favorite.path;
                const isDropTarget = hoverCell?.col === favorite.col && hoverCell?.row === favorite.row;
                return (
                  <div
                    key={favorite.path}
                    className={[
                      'launcher-fav',
                      isDragging ? 'is-dragging' : '',
                      isDropTarget ? 'is-drop-target' : '',
                    ].filter(Boolean).join(' ')}
                    style={{
                      gridColumnStart: favorite.col + 1,
                      gridRowStart: favorite.row + 1,
                    }}
                    draggable
                    onDragStart={(event) => {
                      draggingPathRef.current = favorite.path;
                      setDraggingPath(favorite.path);
                      event.dataTransfer.effectAllowed = 'move';
                      try {
                        event.dataTransfer.setData('text/plain', favorite.path);
                      } catch {
                        // 部分 WebView 环境限制 dataTransfer 写入
                      }
                    }}
                    onDragEnd={resetDragState}
                  >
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
                        <img className="launcher-fav__icon" src={favorite.icon} alt="" draggable={false} />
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
                );
              })}
            </div>
          )}
          {dragActive && (
            <div className="launcher-drop-overlay" aria-hidden="true">
              <Plus size={30} />
              <span>{t('launcher.dropToAdd')}</span>
            </div>
          )}
          {notice && <div className="launcher-notice">{notice}</div>}
        </div>
      ) : (
        <div className="launcher-list" ref={listRef} role="listbox" aria-label={t('launcher.placeholder')}>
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
                    void bridgeRequest<{ items?: FavoriteItem[] }>('launcher.addFavorite', {
                      path: item.payload,
                      name: item.title,
                    }).then(applyFavorites).catch(() => {});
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
      )}

      <div className="launcher-footer">
        {mode === 'apps' ? (
          <>
            <span className="launcher-footer__hint">{t('launcher.reorderHint')}</span>
            <span className="launcher-footer__hint">{t('launcher.dropHint')}</span>
            <span className="launcher-footer__hint">{t('launcher.hintClose')}</span>
          </>
        ) : (
          <>
            <span className="launcher-footer__hint">{t('launcher.hintNavigate')}</span>
            <span className="launcher-footer__hint">{t('launcher.hintRun')}</span>
            <span className="launcher-footer__hint">{t('launcher.hintClose')}</span>
          </>
        )}
      </div>
    </div>
  );
}

export default LauncherApp;
