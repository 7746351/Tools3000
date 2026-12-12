import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { toast } from 'sonner';
import {
  Archive,
  ArchiveRestore,
  BellRing,
  Check,
  Clock,
  Eye,
  FileText,
  History,
  ListTodo,
  Maximize2,
  PanelRight,
  Pencil,
  Pin,
  Plus,
  Star,
  StickyNote,
  Tag,
  Trash2,
  X,
} from 'lucide-react';
import { bridgeRequest, useBridgeEvent } from './hooks/useBridge';
import { parseQuickInput, previewQuickInput } from './notes/quickSyntax';
import { markdownExcerpt, renderMarkdown } from './notes/markdown';
import './pages/NotesPage.css';

interface NoteItem {
  id: string;
  title: string;
  content: string;
  color: string;
  tags: string[];
  pinned: boolean;
  favorite: boolean;
  archived: boolean;
  deletedAt: number;
  createdAt: number;
  updatedAt: number;
}

interface TodoItem {
  id: string;
  title: string;
  tags: string[];
  dueAt: number;
  remindBeforeMinutes: number;
  important: boolean;
  done: boolean;
  createdAt: number;
  updatedAt: number;
}

interface NotesSettings {
  remindersEnabled: boolean;
  defaultRemindBeforeMinutes: number;
}

interface NotesState {
  notes: NoteItem[];
  todos: TodoItem[];
  settings: NotesSettings;
}

interface NotesResponse {
  success: boolean;
  id?: string;
  state?: NotesState;
  error?: string;
}

interface SnapshotInfo {
  name: string;
  createdAt: number;
  noteCount: number;
  todoCount: number;
}

interface SnapshotListResponse {
  success: boolean;
  snapshots?: SnapshotInfo[];
}

type Tab = 'notes' | 'todos';
type Scope = 'all' | 'favorite' | 'archived' | 'trash';
type NoteView = 'edit' | 'preview';
type DisplayMode = 'windowed' | 'pin' | 'dock';
type TodoBoard = 'all' | 'today' | 'overdue' | 'important' | 'done';

const TODO_BOARDS = [
  { id: 'all', key: 'notes.boardAll' },
  { id: 'today', key: 'notes.boardToday' },
  { id: 'overdue', key: 'notes.boardOverdue' },
  { id: 'important', key: 'notes.boardImportant' },
  { id: 'done', key: 'notes.boardDone' },
] as const;

const DEFAULT_SETTINGS: NotesSettings = { remindersEnabled: true, defaultRemindBeforeMinutes: 10 };
const EMPTY_STATE: NotesState = { notes: [], todos: [], settings: DEFAULT_SETTINGS };

const REMIND_OPTIONS = [
  { minutes: 0, key: 'notes.remindOnTime' },
  { minutes: 5, key: 'notes.remindMinutes5' },
  { minutes: 10, key: 'notes.remindMinutes10' },
  { minutes: 30, key: 'notes.remindMinutes30' },
  { minutes: 60, key: 'notes.remindHours1' },
  { minutes: 1440, key: 'notes.remindDays1' },
] as const;

const SCOPE_OPTIONS = [
  { scope: 'all', key: 'notes.scopeAll' },
  { scope: 'favorite', key: 'notes.scopeFavorite' },
  { scope: 'archived', key: 'notes.scopeArchived' },
  { scope: 'trash', key: 'notes.scopeTrash' },
] as const;

function toLocalInput(epoch: number): string {
  if (!epoch) return '';
  const date = new Date(epoch * 1000);
  const pad = (value: number) => String(value).padStart(2, '0');
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}T${pad(date.getHours())}:${pad(date.getMinutes())}`;
}

function fromLocalInput(value: string): number {
  if (!value) return 0;
  const ms = new Date(value).getTime();
  return Number.isFinite(ms) ? Math.floor(ms / 1000) : 0;
}

function formatMoment(epoch: number): string {
  if (!epoch) return '';
  return new Date(epoch * 1000).toLocaleString();
}

export function NotesApp() {
  const { t } = useTranslation();
  const [state, setState] = useState<NotesState>(EMPTY_STATE);
  const [tab, setTab] = useState<Tab>('notes');
  const [scope, setScope] = useState<Scope>('all');
  const [tagFilter, setTagFilter] = useState('');
  const [activeNoteId, setActiveNoteId] = useState('');
  const [noteView, setNoteView] = useState<NoteView>('edit');
  const [quickDraft, setQuickDraft] = useState('');
  const [todoDraft, setTodoDraft] = useState('');
  const [tagDraft, setTagDraft] = useState('');
  const [snapshotsOpen, setSnapshotsOpen] = useState(false);
  const [snapshotItems, setSnapshotItems] = useState<SnapshotInfo[]>([]);
  const [displayMode, setDisplayMode] = useState<DisplayMode>('windowed');
  const [dockCollapsed, setDockCollapsed] = useState(false);
  const [todoBoard, setTodoBoard] = useState<TodoBoard>('all');

  const stateRef = useRef(state);
  const pendingSaves = useRef(new Map<string, NoteItem>());
  const saveTimer = useRef<number | null>(null);
  const todoTitleTimers = useRef(new Map<string, number>());

  useEffect(() => {
    stateRef.current = state;
  }, [state]);

  useEffect(() => {
    return () => {
      if (saveTimer.current !== null) window.clearTimeout(saveTimer.current);
      todoTitleTimers.current.forEach((timer) => window.clearTimeout(timer));
      todoTitleTimers.current.clear();
    };
  }, []);

  const refresh = useCallback(async () => {
    try {
      const result = await bridgeRequest<NotesState>('notes.getState');
      setState(result ?? EMPTY_STATE);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  useEffect(() => {
    void refresh();
  }, [refresh]);

  // 显示形态由原生窗口持有：查询一次即可与当前窗口形态保持一致
  useEffect(() => {
    bridgeRequest<{ success?: boolean; mode?: DisplayMode }>('notes.getDisplayMode')
      .then((result) => {
        if (result?.mode) setDisplayMode(result.mode);
      })
      .catch(() => {});
  }, []);

  // 停靠圆球：原生在收起/展开时推送状态，页面据此只渲染圆球或完整面板
  useBridgeEvent('notes:dockState', (data) => {
    const payload = data as { collapsed?: boolean } | null;
    setDockCollapsed(Boolean(payload?.collapsed));
  });

  useEffect(() => {
    bridgeRequest<{ success?: boolean; collapsed?: boolean }>('notes.getDockState')
      .then((result) => {
        if (result) setDockCollapsed(Boolean(result.collapsed));
      })
      .catch(() => {});
  }, []);

  const expandDock = useCallback(async () => {
    try {
      await bridgeRequest('notes.expandDock');
    } catch {
      // 已展开或非停靠形态时静默忽略
    }
  }, []);

  const changeDisplayMode = useCallback(async (mode: DisplayMode) => {
    if (mode === displayMode) return;
    try {
      const result = await bridgeRequest<{ success?: boolean; mode?: DisplayMode }>(
        'notes.setDisplayMode',
        { mode },
      );
      if (!result?.success) throw new Error('failed to switch display mode');
      setDisplayMode(result.mode ?? mode);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [displayMode, t]);

  const flushNoteSaves = useCallback(async () => {
    const pending = pendingSaves.current;
    if (pending.size === 0) return;
    pendingSaves.current = new Map();
    for (const note of pending.values()) {
      try {
        await bridgeRequest<NotesResponse>('notes.upsertNote', {
          id: note.id,
          title: note.title,
          content: note.content,
          color: note.color,
          tags: note.tags,
          pinned: note.pinned,
          favorite: note.favorite,
          archived: note.archived,
        });
      } catch (error) {
        toast.error(t('common.saveFailed'), { description: String(error) });
      }
    }
  }, [t]);

  const scheduleNoteSave = useCallback((note: NoteItem) => {
    pendingSaves.current.set(note.id, note);
    if (saveTimer.current !== null) window.clearTimeout(saveTimer.current);
    saveTimer.current = window.setTimeout(() => {
      saveTimer.current = null;
      void flushNoteSaves();
    }, 600);
  }, [flushNoteSaves]);

  const patchNote = useCallback((id: string, patch: Partial<NoteItem>) => {
    const current = stateRef.current.notes.find((note) => note.id === id);
    if (!current) return;
    const next = { ...current, ...patch, updatedAt: Math.floor(Date.now() / 1000) };
    setState((prev) => ({
      ...prev,
      notes: prev.notes.map((note) => (note.id === id ? next : note)),
    }));
    scheduleNoteSave(next);
  }, [scheduleNoteSave]);

  const patchTodo = useCallback(async (id: string, patch: Partial<TodoItem>) => {
    const current = stateRef.current.todos.find((todo) => todo.id === id);
    if (!current) return;
    const next = { ...current, ...patch };
    setState((prev) => ({
      ...prev,
      todos: prev.todos.map((todo) => (todo.id === id ? { ...todo, ...patch } : todo)),
    }));
    try {
      await bridgeRequest<NotesResponse>('notes.upsertTodo', {
        id: next.id,
        title: next.title,
        tags: next.tags,
        dueAt: next.dueAt,
        remindBeforeMinutes: next.remindBeforeMinutes,
        important: next.important,
        done: next.done,
      });
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const scheduleTodoTitleSave = useCallback((id: string, title: string) => {
    const existing = todoTitleTimers.current.get(id);
    if (existing !== undefined) window.clearTimeout(existing);
    const timer = window.setTimeout(() => {
      todoTitleTimers.current.delete(id);
      void patchTodo(id, { title });
    }, 500);
    todoTitleTimers.current.set(id, timer);
  }, [patchTodo]);

  const setNoteFlags = useCallback(async (
    id: string,
    flags: { favorite?: boolean; archived?: boolean; deletedAt?: number },
  ) => {
    try {
      const result = await bridgeRequest<NotesResponse>('notes.setNoteFlags', { id, ...flags });
      if (result?.state) setState(result.state);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const createNote = useCallback(async (title: string, tags: string[]) => {
    const result = await bridgeRequest<NotesResponse>('notes.upsertNote', {
      title,
      content: '',
      tags,
    });
    if (!result?.success || !result.id) throw new Error(result?.error ?? 'failed to create note');
    await refresh();
    setActiveNoteId(result.id);
    setScope('all');
    setTab('notes');
    return result.id;
  }, [refresh]);

  const createTodo = useCallback(async (
    title: string,
    tags: string[],
    dueAt: number,
    remindBeforeMinutes: number,
    important = false,
  ) => {
    const result = await bridgeRequest<NotesResponse>('notes.upsertTodo', {
      title,
      tags,
      dueAt,
      remindBeforeMinutes,
      important,
      done: false,
    });
    if (!result?.success) throw new Error(result?.error ?? 'failed to create todo');
    await refresh();
    setTab('todos');
  }, [refresh]);

  const submitQuick = useCallback(async () => {
    const parsed = parseQuickInput(quickDraft, new Date(), {
      defaultRemindBeforeMinutes: state.settings.defaultRemindBeforeMinutes,
    });
    if (!parsed.title && parsed.tags.length === 0) return;
    try {
      if (parsed.kind === 'todo' || parsed.dueAt > 0) {
        await createTodo(parsed.title, parsed.tags, parsed.dueAt, parsed.remindBeforeMinutes);
      } else {
        await createNote(parsed.title, parsed.tags);
      }
      setQuickDraft('');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [createNote, createTodo, quickDraft, state.settings.defaultRemindBeforeMinutes, t]);

  const handleAddNote = useCallback(async () => {
    try {
      setNoteView('edit');
      await createNote('', []);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [createNote, t]);

  const handleDeleteNote = useCallback(async (id: string) => {
    // 软删除：进回收站，可随时恢复，因此不再二次确认
    await setNoteFlags(id, { deletedAt: Math.floor(Date.now() / 1000) });
  }, [setNoteFlags]);

  const purgeNote = useCallback(async (id: string) => {
    if (!window.confirm(t('notes.purgeConfirm'))) return;
    try {
      const result = await bridgeRequest<NotesResponse>('notes.deleteNote', { id });
      if (result?.state) setState(result.state);
      if (activeNoteId === id) setActiveNoteId('');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [activeNoteId, t]);

  const handleAddTodo = useCallback(async () => {
    const parsed = parseQuickInput(todoDraft, new Date(), {
      defaultRemindBeforeMinutes: state.settings.defaultRemindBeforeMinutes,
    });
    if (!parsed.title && parsed.tags.length === 0) return;
    try {
      await createTodo(
        parsed.title,
        parsed.tags,
        parsed.dueAt,
        parsed.dueAt > 0 ? parsed.remindBeforeMinutes : state.settings.defaultRemindBeforeMinutes,
      );
      setTodoDraft('');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [createTodo, state.settings.defaultRemindBeforeMinutes, t, todoDraft]);

  const toggleTodoDone = useCallback(async (todo: TodoItem) => {
    setState((prev) => ({
      ...prev,
      todos: prev.todos.map((item) => (item.id === todo.id ? { ...item, done: !item.done } : item)),
    }));
    try {
      await bridgeRequest('notes.setTodoDone', { id: todo.id, done: !todo.done });
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const deleteTodo = useCallback(async (id: string) => {
    try {
      const result = await bridgeRequest<NotesResponse>('notes.deleteTodo', { id });
      if (result?.state) setState(result.state);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const updateSettings = useCallback(async (patch: Partial<NotesSettings>) => {
    const next = { ...stateRef.current.settings, ...patch };
    setState((prev) => ({ ...prev, settings: next }));
    try {
      await bridgeRequest('notes.updateSettings', next);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const openSnapshots = useCallback(async () => {
    setSnapshotsOpen(true);
    try {
      const result = await bridgeRequest<SnapshotListResponse>('notes.listSnapshots');
      setSnapshotItems(result?.snapshots ?? []);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const restoreSnapshot = useCallback(async (name: string) => {
    if (!window.confirm(t('notes.restoreConfirm'))) return;
    try {
      await flushNoteSaves();
      const result = await bridgeRequest<NotesResponse>('notes.restoreSnapshot', { name });
      if (result?.state) setState(result.state);
      setSnapshotsOpen(false);
      setActiveNoteId('');
      toast.success(t('notes.restored'));
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [flushNoteSaves, t]);

  useEffect(() => {
    setNoteView('edit');
    setTagDraft('');
  }, [activeNoteId]);

  const allTags = useMemo(() => {
    const seen = new Map<string, string>();
    for (const note of state.notes) {
      if (note.deletedAt > 0) continue;
      for (const tag of note.tags) if (!seen.has(tag.toLowerCase())) seen.set(tag.toLowerCase(), tag);
    }
    for (const todo of state.todos) {
      for (const tag of todo.tags) if (!seen.has(tag.toLowerCase())) seen.set(tag.toLowerCase(), tag);
    }
    return Array.from(seen.values()).sort((lhs, rhs) => lhs.localeCompare(rhs));
  }, [state.notes, state.todos]);

  const visibleNotes = useMemo(() => {
    const scoped = state.notes.filter((note) => {
      if (scope === 'trash') return note.deletedAt > 0;
      if (note.deletedAt > 0) return false;
      if (scope === 'archived') return note.archived;
      if (note.archived) return false;
      if (scope === 'favorite') return note.favorite;
      return true;
    });
    if (!tagFilter) return scoped;
    return scoped.filter((note) => note.tags.includes(tagFilter));
  }, [scope, state.notes, tagFilter]);

  const visibleTodos = useMemo(() => {
    if (!tagFilter) return state.todos;
    return state.todos.filter((todo) => todo.tags.includes(tagFilter));
  }, [state.todos, tagFilter]);

  // 待办看板：全部 / 今天 / 已逾期 / 重要 / 已完成（同一份数据五视图）
  const todoBoards = useMemo(() => {
    const now = Date.now();
    const startOfDay = new Date();
    startOfDay.setHours(0, 0, 0, 0);
    const startOfNextDay = new Date(startOfDay);
    startOfNextDay.setDate(startOfNextDay.getDate() + 1);
    const dayStart = Math.floor(startOfDay.getTime() / 1000);
    const dayEnd = Math.floor(startOfNextDay.getTime() / 1000);
    const pending = visibleTodos.filter((todo) => !todo.done);
    const result = {
      all: visibleTodos,
      today: pending.filter((todo) => todo.dueAt >= dayStart && todo.dueAt < dayEnd),
      overdue: pending.filter((todo) => todo.dueAt > 0 && todo.dueAt * 1000 < now),
      important: pending.filter((todo) => todo.important),
      done: visibleTodos.filter((todo) => todo.done),
    };
    return result;
  }, [visibleTodos]);

  const pendingTodoCount = useMemo(
    () => visibleTodos.filter((todo) => !todo.done).length,
    [visibleTodos],
  );

  const boardTodos = todoBoards[todoBoard];

  const activeNote = useMemo(
    () => state.notes.find((note) => note.id === activeNoteId) ?? null,
    [state.notes, activeNoteId],
  );

  useEffect(() => {
    if (tab !== 'notes') return;
    if (visibleNotes.length === 0) return;
    if (!visibleNotes.some((note) => note.id === activeNoteId)) {
      setActiveNoteId(visibleNotes[0].id);
    }
  }, [activeNoteId, tab, visibleNotes]);

  const quickPreview = useMemo(
    () => previewQuickInput(quickDraft, new Date(), {
      defaultRemindBeforeMinutes: state.settings.defaultRemindBeforeMinutes,
    }),
    [quickDraft, state.settings.defaultRemindBeforeMinutes],
  );

  const inTrash = (activeNote?.deletedAt ?? 0) > 0;
  const emptyNotesText = scope === 'trash'
    ? t('notes.emptyTrash')
    : scope === 'archived'
      ? t('notes.emptyArchived')
      : scope === 'favorite'
        ? t('notes.emptyFavorite')
        : t('notes.emptyNotes');

  const addTag = () => {
    const tag = tagDraft.trim().replace(/^#/, '');
    if (!activeNote || !tag) return;
    if (activeNote.tags.includes(tag)) {
      setTagDraft('');
      return;
    }
    patchNote(activeNote.id, { tags: [...activeNote.tags, tag].slice(0, 8) });
    setTagDraft('');
  };

  const orbVisible = displayMode === 'dock' && dockCollapsed;

  if (orbVisible) {
    return (
      <div className="notes-orb-wrap">
        <button
          type="button"
          className="notes-orb"
          title={t('notes.orbHint')}
          onClick={() => void expandDock()}
        >
          <StickyNote size={22} />
          {pendingTodoCount > 0 && (
            <span className="notes-orb-badge">
              {pendingTodoCount > 99 ? '99+' : pendingTodoCount}
            </span>
          )}
        </button>
      </div>
    );
  }

  return (
    <div className={`notes-app${displayMode === 'windowed' ? '' : ' notes-app--compact'}`} data-mode={displayMode}>
      <header className="notes-header">
        <div className="notes-title">
          <FileText size={18} />
          <h1>{t('notes.title')}</h1>
        </div>
        <div className="notes-header-actions">
          <div className="notes-mode-switch" role="group" aria-label={t('notes.displayMode')}>
            <button
              type="button"
              className={`notes-icon-btn${displayMode === 'windowed' ? ' is-active' : ''}`}
              title={t('notes.modeWindowed')}
              aria-pressed={displayMode === 'windowed'}
              onClick={() => void changeDisplayMode('windowed')}
            >
              <Maximize2 size={15} />
            </button>
            <button
              type="button"
              className={`notes-icon-btn${displayMode === 'pin' ? ' is-active' : ''}`}
              title={t('notes.modePin')}
              aria-pressed={displayMode === 'pin'}
              onClick={() => void changeDisplayMode('pin')}
            >
              <Pin size={15} />
            </button>
            <button
              type="button"
              className={`notes-icon-btn${displayMode === 'dock' ? ' is-active' : ''}`}
              title={t('notes.modeDock')}
              aria-pressed={displayMode === 'dock'}
              onClick={() => void changeDisplayMode('dock')}
            >
              <PanelRight size={15} />
            </button>
          </div>
          <button
            type="button"
            className="notes-icon-btn"
            title={t('notes.history')}
            onClick={() => void openSnapshots()}
          >
            <History size={16} />
          </button>
          <label className="notes-reminder-switch">
            <input
              type="checkbox"
              checked={state.settings.remindersEnabled}
              onChange={(event) => void updateSettings({ remindersEnabled: event.target.checked })}
            />
            {t('notes.remindersEnabled')}
          </label>
          <button type="button" className="notes-primary-btn" onClick={() => void handleAddNote()}>
            <Plus size={15} />
            {t('notes.newNote')}
          </button>
        </div>
      </header>

      <div className="notes-quick">
        <input
          value={quickDraft}
          placeholder={t('notes.quickPlaceholder')}
          onChange={(event) => setQuickDraft(event.target.value)}
          onKeyDown={(event) => {
            if (event.key === 'Enter' && !event.nativeEvent.isComposing) {
              event.preventDefault();
              void submitQuick();
            }
          }}
        />
        {quickPreview && (
          <div className="notes-quick-hints">
            <span className={`notes-hint${quickPreview.kind === 'todo' ? ' is-todo' : ''}`}>
              {quickPreview.kind === 'todo' ? <ListTodo size={12} /> : <FileText size={12} />}
              {quickPreview.kind === 'todo' ? t('notes.tabTodos') : t('notes.tabNotes')}
            </span>
            {quickPreview.tags.map((tag) => (
              <span key={tag} className="notes-hint">#{tag}</span>
            ))}
            {quickPreview.dueAt > 0 && (
              <span className="notes-hint">
                <Clock size={12} />
                {formatMoment(quickPreview.dueAt)}
              </span>
            )}
          </div>
        )}
      </div>

      <div className="notes-tabs">
        <button
          type="button"
          className={tab === 'notes' ? 'is-active' : ''}
          onClick={() => setTab('notes')}
        >
          <FileText size={14} />
          {t('notes.tabNotes')}
        </button>
        <button
          type="button"
          className={tab === 'todos' ? 'is-active' : ''}
          onClick={() => setTab('todos')}
        >
          <ListTodo size={14} />
          {t('notes.tabTodos')}
        </button>
        {tab === 'notes' && (
          <div className="notes-scopes">
            {SCOPE_OPTIONS.map((item) => (
              <button
                key={item.scope}
                type="button"
                className={scope === item.scope ? 'is-active' : ''}
                onClick={() => setScope(item.scope)}
              >
                {t(item.key)}
              </button>
            ))}
          </div>
        )}
      </div>

      {allTags.length > 0 && (
        <div className="notes-tagbar">
          <Tag size={13} />
          {allTags.map((tag) => (
            <button
              key={tag}
              type="button"
              className={`notes-tag-chip${tagFilter === tag ? ' is-active' : ''}`}
              onClick={() => setTagFilter((current) => (current === tag ? '' : tag))}
            >
              {tag}
            </button>
          ))}
          {tagFilter && (
            <button type="button" className="notes-tag-chip is-clear" onClick={() => setTagFilter('')}>
              <X size={11} />
            </button>
          )}
        </div>
      )}

      {tab === 'notes' ? (
        <div className="notes-split">
          <aside className="notes-list">
            {visibleNotes.map((note) => (
              <button
                key={note.id}
                type="button"
                className={`notes-list-item${note.id === activeNoteId ? ' is-active' : ''}`}
                onClick={() => setActiveNoteId(note.id)}
              >
                <span className="notes-list-item-title">
                  {note.favorite && <Star size={12} fill="currentColor" />}
                  {note.title || t('notes.untitledNote')}
                </span>
                <span className="notes-list-item-preview">
                  {markdownExcerpt(note.content) || t('notes.emptyPreview')}
                </span>
                {note.tags.length > 0 && (
                  <span className="notes-list-item-tags">
                    {note.tags.slice(0, 3).map((tag) => (
                      <span key={tag}>#{tag}</span>
                    ))}
                  </span>
                )}
              </button>
            ))}
            {visibleNotes.length === 0 && <p className="notes-empty">{emptyNotesText}</p>}
          </aside>

          <section className="notes-editor">
            {!activeNote ? (
              <div className="notes-editor-empty">{t('notes.selectNoteHint')}</div>
            ) : (
              <>
                <div className="notes-editor-toolbar">
                  <input
                    className="notes-editor-title"
                    value={activeNote.title}
                    placeholder={t('notes.titlePlaceholder')}
                    disabled={inTrash}
                    onChange={(event) => patchNote(activeNote.id, { title: event.target.value })}
                  />
                  <button
                    type="button"
                    className={`notes-icon-btn${noteView === 'preview' ? ' is-active' : ''}`}
                    title={noteView === 'edit' ? t('notes.preview') : t('notes.edit')}
                    onClick={() => setNoteView((current) => (current === 'edit' ? 'preview' : 'edit'))}
                  >
                    {noteView === 'edit' ? <Eye size={16} /> : <Pencil size={16} />}
                  </button>
                  <button
                    type="button"
                    className={`notes-icon-btn${activeNote.favorite ? ' is-active' : ''}`}
                    title={activeNote.favorite ? t('notes.unfavorite') : t('notes.favorite')}
                    onClick={() => void setNoteFlags(activeNote.id, { favorite: !activeNote.favorite })}
                  >
                    <Star size={16} fill={activeNote.favorite ? 'currentColor' : 'none'} />
                  </button>
                  <button
                    type="button"
                    className={`notes-icon-btn${activeNote.archived ? ' is-active' : ''}`}
                    title={activeNote.archived ? t('notes.unarchive') : t('notes.archive')}
                    onClick={() => void setNoteFlags(activeNote.id, { archived: !activeNote.archived })}
                  >
                    {activeNote.archived ? <ArchiveRestore size={16} /> : <Archive size={16} />}
                  </button>
                  {inTrash ? (
                    <>
                      <button
                        type="button"
                        className="notes-icon-btn"
                        title={t('notes.restore')}
                        onClick={() => void setNoteFlags(activeNote.id, { deletedAt: 0 })}
                      >
                        <ArchiveRestore size={16} />
                      </button>
                      <button
                        type="button"
                        className="notes-icon-btn is-danger"
                        title={t('notes.deleteForever')}
                        onClick={() => void purgeNote(activeNote.id)}
                      >
                        <Trash2 size={16} />
                      </button>
                    </>
                  ) : (
                    <button
                      type="button"
                      className="notes-icon-btn is-danger"
                      title={t('common.delete')}
                      onClick={() => void handleDeleteNote(activeNote.id)}
                    >
                      <Trash2 size={16} />
                    </button>
                  )}
                </div>

                {!inTrash && (
                  <div className="notes-editor-tags">
                    {activeNote.tags.map((tag) => (
                      <span key={tag} className="notes-tag-chip">
                        #{tag}
                        <button
                          type="button"
                          title={t('common.delete')}
                          onClick={() => patchNote(activeNote.id, {
                            tags: activeNote.tags.filter((item) => item !== tag),
                          })}
                        >
                          <X size={10} />
                        </button>
                      </span>
                    ))}
                    <input
                      value={tagDraft}
                      placeholder={t('notes.addTag')}
                      onChange={(event) => setTagDraft(event.target.value)}
                      onKeyDown={(event) => {
                        if (event.key === 'Enter' && !event.nativeEvent.isComposing) {
                          event.preventDefault();
                          addTag();
                        }
                      }}
                    />
                  </div>
                )}

                {noteView === 'preview' ? (
                  <div
                    className="notes-markdown"
                    dangerouslySetInnerHTML={{ __html: renderMarkdown(activeNote.content) }}
                  />
                ) : (
                  <textarea
                    className="notes-editor-content"
                    value={activeNote.content}
                    placeholder={t('notes.contentPlaceholder')}
                    disabled={inTrash}
                    onChange={(event) => patchNote(activeNote.id, { content: event.target.value })}
                  />
                )}
              </>
            )}
          </section>
        </div>
      ) : (
        <div className="notes-todos">
          <div className="notes-board-tabs" role="tablist" aria-label={t('notes.tabTodos')}>
            {TODO_BOARDS.map((board) => (
              <button
                key={board.id}
                type="button"
                role="tab"
                aria-selected={todoBoard === board.id}
                className={`notes-board-tab${todoBoard === board.id ? ' is-active' : ''}`}
                onClick={() => setTodoBoard(board.id)}
              >
                {t(board.key)}
                <span className="notes-board-count">{todoBoards[board.id].length}</span>
              </button>
            ))}
          </div>

          <div className="notes-todo-add">
            <input
              value={todoDraft}
              placeholder={t('notes.quickPlaceholder')}
              onChange={(event) => setTodoDraft(event.target.value)}
              onKeyDown={(event) => {
                if (event.key === 'Enter' && !event.nativeEvent.isComposing) {
                  event.preventDefault();
                  void handleAddTodo();
                }
              }}
            />
            <button type="button" className="notes-primary-btn" onClick={() => void handleAddTodo()}>
              <Plus size={15} />
              {t('common.add')}
            </button>
          </div>

          <ul className="notes-todo-list">
            {boardTodos.map((todo) => {
              const overdue = !todo.done && todo.dueAt > 0 && todo.dueAt * 1000 < Date.now();
              return (
                <li
                  key={todo.id}
                  className={`notes-todo-item${todo.done ? ' is-done' : ''}${overdue ? ' is-overdue' : ''}`}
                >
                  <button
                    type="button"
                    className="notes-check"
                    title={t('common.done')}
                    onClick={() => void toggleTodoDone(todo)}
                  >
                    {todo.done && <Check size={13} />}
                  </button>
                  <input
                    className="notes-todo-title"
                    value={todo.title}
                    placeholder={t('notes.titlePlaceholder')}
                    onChange={(event) => {
                      const title = event.target.value;
                      setState((prev) => ({
                        ...prev,
                        todos: prev.todos.map((item) =>
                          item.id === todo.id ? { ...item, title } : item),
                      }));
                      scheduleTodoTitleSave(todo.id, title);
                    }}
                    onBlur={() => void patchTodo(todo.id, {})}
                  />
                  {todo.tags.map((tag) => (
                    <span key={tag} className="notes-tag-chip">#{tag}</span>
                  ))}
                  <button
                    type="button"
                    className={`notes-icon-btn notes-important-btn${todo.important ? ' is-active' : ''}`}
                    title={t('notes.markImportant')}
                    aria-pressed={todo.important}
                    onClick={() => void patchTodo(todo.id, { important: !todo.important })}
                  >
                    <Star size={14} fill={todo.important ? 'currentColor' : 'none'} />
                  </button>
                  <span className="notes-todo-field">
                    <Clock size={12} />
                    <input
                      type="datetime-local"
                      value={toLocalInput(todo.dueAt)}
                      onChange={(event) =>
                        void patchTodo(todo.id, { dueAt: fromLocalInput(event.target.value) })}
                    />
                  </span>
                  <span className="notes-todo-field">
                    <BellRing size={12} />
                    <select
                      value={todo.remindBeforeMinutes}
                      onChange={(event) =>
                        void patchTodo(todo.id, { remindBeforeMinutes: Number(event.target.value) })}
                    >
                      {REMIND_OPTIONS.map((option) => (
                        <option key={option.minutes} value={option.minutes}>
                          {t(option.key)}
                        </option>
                      ))}
                    </select>
                  </span>
                  {overdue && <span className="notes-due is-overdue">{t('notes.overdue')}</span>}
                  <button
                    type="button"
                    className="notes-icon-btn is-danger"
                    title={t('common.delete')}
                    onClick={() => void deleteTodo(todo.id)}
                  >
                    <Trash2 size={15} />
                  </button>
                </li>
              );
            })}
          </ul>
          {boardTodos.length === 0 && (
            <p className="notes-empty">
              {todoBoard === 'done'
                ? t('notes.boardEmptyDone')
                : todoBoard === 'overdue'
                  ? t('notes.boardEmptyOverdue')
                  : t('notes.emptyTodos')}
            </p>
          )}
        </div>
      )}

      {snapshotsOpen && (
        <div className="notes-overlay" role="dialog" aria-modal="true">
          <div className="notes-overlay-card">
            <header>
              <h2>{t('notes.history')}</h2>
              <button type="button" className="notes-icon-btn" onClick={() => setSnapshotsOpen(false)}>
                <X size={16} />
              </button>
            </header>
            {snapshotItems.length === 0 ? (
              <p className="notes-empty">{t('notes.historyEmpty')}</p>
            ) : (
              <ul className="notes-snapshot-list">
                {snapshotItems.map((snapshot) => (
                  <li key={snapshot.name}>
                    <div>
                      <strong>{formatMoment(snapshot.createdAt)}</strong>
                      <small>
                        {t('notes.snapshotSummary', {
                          notes: snapshot.noteCount,
                          todos: snapshot.todoCount,
                        })}
                      </small>
                    </div>
                    <button
                      type="button"
                      className="notes-primary-btn"
                      onClick={() => void restoreSnapshot(snapshot.name)}
                    >
                      {t('notes.restore')}
                    </button>
                  </li>
                ))}
              </ul>
            )}
          </div>
        </div>
      )}
    </div>
  );
}

export default NotesApp;
