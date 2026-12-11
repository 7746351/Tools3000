/* ─────────────────────────────────────────────────────────────────────────────
 * NotesApp — 随笔与待办独立管理窗口
 *
 * 独立 WebView2 表面（#/notes），不依赖设置中心外壳；
 * 数据读写全部走 notes.* IPC，自动保存，删除等破坏性操作二次确认。
 * ───────────────────────────────────────────────────────────────────────────── */

import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { toast } from 'sonner';
import {
  BellRing,
  Check,
  CheckSquare,
  Pin,
  PinOff,
  Plus,
  StickyNote,
  Trash2,
} from 'lucide-react';
import { bridgeRequest } from './hooks/useBridge';
import './pages/NotesPage.css';

interface NoteItem {
  id: string;
  title: string;
  content: string;
  color: string;
  pinned: boolean;
  createdAt: number;
  updatedAt: number;
}

interface TodoItem {
  id: string;
  title: string;
  dueAt: number;
  remindBeforeMinutes: number;
  done: boolean;
  createdAt: number;
  updatedAt: number;
}

interface NotesSettingsState {
  remindersEnabled: boolean;
  defaultRemindBeforeMinutes: number;
}

interface NotesState {
  notes: NoteItem[];
  todos: TodoItem[];
  settings: NotesSettingsState;
}

interface NotesResponse {
  success?: boolean;
  id?: string;
  state?: NotesState;
}

const EMPTY_STATE: NotesState = {
  notes: [],
  todos: [],
  settings: { remindersEnabled: true, defaultRemindBeforeMinutes: 10 },
};

const REMIND_OPTIONS = [0, 5, 10, 30, 60, 1440] as const;

function toDateTimeInput(unixSeconds: number): string {
  if (!unixSeconds) return '';
  const date = new Date(unixSeconds * 1000);
  const pad = (value: number) => String(value).padStart(2, '0');
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}T${pad(date.getHours())}:${pad(date.getMinutes())}`;
}

function fromDateTimeInput(value: string): number {
  if (!value) return 0;
  const ts = new Date(value).getTime();
  return Number.isFinite(ts) ? Math.floor(ts / 1000) : 0;
}

export function NotesApp() {
  const { t, i18n } = useTranslation();
  const [state, setState] = useState<NotesState>(EMPTY_STATE);
  const stateRef = useRef(state);
  const [tab, setTab] = useState<'notes' | 'todos'>('notes');
  const [activeNoteId, setActiveNoteId] = useState('');
  const [todoDraft, setTodoDraft] = useState('');
  const pendingSaves = useRef(new Map<string, NoteItem>());
  const saveTimer = useRef<number | null>(null);
  const todoTitleTimers = useRef(new Map<string, number>());

  useEffect(() => {
    return () => {
      todoTitleTimers.current.forEach((timer) => window.clearTimeout(timer));
      todoTitleTimers.current.clear();
    };
  }, []);

  useEffect(() => {
    stateRef.current = state;
  }, [state]);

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

  useEffect(() => {
    return () => {
      if (saveTimer.current !== null) {
        window.clearTimeout(saveTimer.current);
      }
    };
  }, []);

  const activeNote = useMemo(
    () => state.notes.find((note) => note.id === activeNoteId) ?? null,
    [state.notes, activeNoteId],
  );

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
          pinned: note.pinned,
        });
      } catch (error) {
        toast.error(t('common.saveFailed'), { description: String(error) });
      }
    }
  }, [t]);

  const scheduleNoteSave = useCallback((note: NoteItem) => {
    pendingSaves.current.set(note.id, note);
    if (saveTimer.current !== null) {
      window.clearTimeout(saveTimer.current);
    }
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

  const handleAddNote = useCallback(async () => {
    try {
      const result = await bridgeRequest<NotesResponse>('notes.upsertNote', {
        title: '',
        content: '',
      });
      if (!result?.success || !result.id) {
        throw new Error('failed to create note');
      }
      await refresh();
      setActiveNoteId(result.id);
      setTab('notes');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [refresh, t]);

  const handleDeleteNote = useCallback(async (id: string) => {
    if (!window.confirm(t('notes.deleteConfirm'))) return;
    try {
      const result = await bridgeRequest<NotesResponse>('notes.deleteNote', { id });
      if (result?.state) setState(result.state);
      if (activeNoteId === id) setActiveNoteId('');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [activeNoteId, t]);

  const handleAddTodo = useCallback(async () => {
    const title = todoDraft.trim();
    if (!title) return;
    try {
      const result = await bridgeRequest<NotesResponse>('notes.upsertTodo', {
        title,
        dueAt: 0,
        remindBeforeMinutes: state.settings.defaultRemindBeforeMinutes,
        done: false,
      });
      if (!result?.success) throw new Error('failed to create todo');
      setTodoDraft('');
      if (result.state) setState(result.state);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [state.settings.defaultRemindBeforeMinutes, t, todoDraft]);

  const patchTodo = useCallback(async (id: string, patch: Partial<TodoItem>) => {
    const current = stateRef.current.todos.find((todo) => todo.id === id);
    if (!current) return;
    const next = { ...current, ...patch };
    setState((prev) => ({
      ...prev,
      todos: prev.todos.map((item) => (item.id === id ? next : item)),
    }));
    try {
      const result = await bridgeRequest<NotesResponse>('notes.upsertTodo', {
        id: next.id,
        title: next.title,
        dueAt: next.dueAt,
        remindBeforeMinutes: next.remindBeforeMinutes,
        done: next.done,
      });
      if (!result?.success) throw new Error('failed to save todo');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
      void refresh();
    }
  }, [refresh, t]);

  const scheduleTodoTitleSave = useCallback((id: string, title: string) => {
    const existing = todoTitleTimers.current.get(id);
    if (existing !== undefined) {
      window.clearTimeout(existing);
    }
    const timer = window.setTimeout(() => {
      todoTitleTimers.current.delete(id);
      void patchTodo(id, { title });
    }, 500);
    todoTitleTimers.current.set(id, timer);
  }, [patchTodo]);

  const toggleTodoDone = useCallback(async (todo: TodoItem) => {
    setState((prev) => ({
      ...prev,
      todos: prev.todos.map((item) => (item.id === todo.id ? { ...item, done: !item.done } : item)),
    }));
    try {
      const result = await bridgeRequest<NotesResponse>('notes.setTodoDone', {
        id: todo.id,
        done: !todo.done,
      });
      if (!result?.success) throw new Error('failed to update todo');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
      void refresh();
    }
  }, [refresh, t]);

  const handleDeleteTodo = useCallback(async (id: string) => {
    try {
      const result = await bridgeRequest<NotesResponse>('notes.deleteTodo', { id });
      if (result?.state) setState(result.state);
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [t]);

  const updateSettings = useCallback(async (patch: Partial<NotesSettingsState>) => {
    const next = { ...state.settings, ...patch };
    setState((prev) => ({ ...prev, settings: next }));
    try {
      const result = await bridgeRequest<NotesResponse>('notes.updateSettings', patch);
      if (!result?.success) throw new Error('failed to update settings');
    } catch (error) {
      toast.error(t('common.saveFailed'), { description: String(error) });
    }
  }, [state.settings, t]);

  const remindLabel = useCallback((minutes: number) => {
    switch (minutes) {
      case 0: return t('notes.remindOnTime');
      case 5: return t('notes.remindMinutes5');
      case 10: return t('notes.remindMinutes10');
      case 30: return t('notes.remindMinutes30');
      case 60: return t('notes.remindHours1');
      case 1440: return t('notes.remindDays1');
      default: return t('notes.remindOnTime');
    }
  }, [t]);

  const formatDue = useCallback((unixSeconds: number) => {
    if (!unixSeconds) return '';
    return new Date(unixSeconds * 1000).toLocaleString(i18n.language, {
      month: '2-digit',
      day: '2-digit',
      hour: '2-digit',
      minute: '2-digit',
    });
  }, [i18n.language]);

  const now = Math.floor(Date.now() / 1000);

  return (
    <div className="notes-app">
      <header className="notes-header">
        <div className="notes-title">
          <StickyNote size={20} />
          <h1>{t('notes.title')}</h1>
        </div>
        <div className="notes-header-actions">
          <label className="notes-reminder-switch" title={t('notes.remindersEnabledDesc')}>
            <BellRing size={16} />
            <input
              type="checkbox"
              checked={state.settings.remindersEnabled}
              onChange={(event) => void updateSettings({ remindersEnabled: event.target.checked })}
            />
            <span>{t('notes.remindersEnabled')}</span>
          </label>
          <button type="button" className="notes-primary-btn" onClick={() => void (tab === 'notes' ? handleAddNote() : handleAddTodo())}>
            <Plus size={16} />
            {tab === 'notes' ? t('notes.newNote') : t('notes.newTodo')}
          </button>
        </div>
      </header>

      <nav className="notes-tabs" role="tablist">
        <button
          type="button"
          role="tab"
          aria-selected={tab === 'notes'}
          className={tab === 'notes' ? 'is-active' : ''}
          onClick={() => setTab('notes')}
        >
          <StickyNote size={15} /> {t('notes.tabNotes')}
        </button>
        <button
          type="button"
          role="tab"
          aria-selected={tab === 'todos'}
          className={tab === 'todos' ? 'is-active' : ''}
          onClick={() => setTab('todos')}
        >
          <CheckSquare size={15} /> {t('notes.tabTodos')}
        </button>
      </nav>

      {tab === 'notes' ? (
        <div className="notes-split">
          <aside className="notes-list">
            {state.notes.length === 0 && <p className="notes-empty">{t('notes.emptyNotes')}</p>}
            {state.notes.map((note) => (
              <button
                type="button"
                key={note.id}
                className={`notes-list-item${note.id === activeNoteId ? ' is-active' : ''}`}
                onClick={() => setActiveNoteId(note.id)}
              >
                <span className="notes-list-item-title">
                  {note.pinned && <Pin size={12} />}
                  {note.title.trim() || t('notes.untitledNote')}
                </span>
                <span className="notes-list-item-preview">
                  {note.content.trim().split('\n')[0]?.slice(0, 48) || t('notes.emptyPreview')}
                </span>
              </button>
            ))}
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
                    onChange={(event) => patchNote(activeNote.id, { title: event.target.value })}
                  />
                  <button
                    type="button"
                    className="notes-icon-btn"
                    title={activeNote.pinned ? t('notes.unpin') : t('notes.pin')}
                    onClick={() => patchNote(activeNote.id, { pinned: !activeNote.pinned })}
                  >
                    {activeNote.pinned ? <PinOff size={16} /> : <Pin size={16} />}
                  </button>
                  <button
                    type="button"
                    className="notes-icon-btn is-danger"
                    title={t('common.delete')}
                    onClick={() => void handleDeleteNote(activeNote.id)}
                  >
                    <Trash2 size={16} />
                  </button>
                </div>
                <textarea
                  className="notes-editor-content"
                  value={activeNote.content}
                  placeholder={t('notes.contentPlaceholder')}
                  onChange={(event) => patchNote(activeNote.id, { content: event.target.value })}
                  onBlur={() => void flushNoteSaves()}
                />
              </>
            )}
          </section>
        </div>
      ) : (
        <div className="notes-todos">
          <div className="notes-todo-add">
            <input
              value={todoDraft}
              placeholder={t('notes.todoPlaceholder')}
              onChange={(event) => setTodoDraft(event.target.value)}
              onKeyDown={(event) => {
                if (event.key === 'Enter') void handleAddTodo();
              }}
            />
            <button type="button" className="notes-primary-btn" onClick={() => void handleAddTodo()}>
              <Plus size={16} /> {t('common.add')}
            </button>
          </div>

          {state.todos.length === 0 && <p className="notes-empty">{t('notes.emptyTodos')}</p>}

          <ul className="notes-todo-list">
            {state.todos.map((todo) => {
              const overdue = !todo.done && todo.dueAt > 0 && todo.dueAt <= now;
              return (
                <li key={todo.id} className={`notes-todo-item${todo.done ? ' is-done' : ''}${overdue ? ' is-overdue' : ''}`}>
                  <button
                    type="button"
                    className="notes-check"
                    aria-label={t('common.done')}
                    onClick={() => void toggleTodoDone(todo)}
                  >
                    {todo.done ? <Check size={14} /> : null}
                  </button>
                  <input
                    className="notes-todo-title"
                    value={todo.title}
                    placeholder={t('notes.todoPlaceholder')}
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
                  <label className="notes-todo-field">
                    <span>{t('notes.dueAt')}</span>
                    <input
                      type="datetime-local"
                      value={toDateTimeInput(todo.dueAt)}
                      onChange={(event) => void patchTodo(todo.id, { dueAt: fromDateTimeInput(event.target.value) })}
                    />
                  </label>
                  <label className="notes-todo-field">
                    <span>{t('notes.remind')}</span>
                    <select
                      value={todo.remindBeforeMinutes}
                      onChange={(event) => void patchTodo(todo.id, { remindBeforeMinutes: Number(event.target.value) })}
                    >
                      {REMIND_OPTIONS.map((minutes) => (
                        <option key={minutes} value={minutes}>{remindLabel(minutes)}</option>
                      ))}
                      {!REMIND_OPTIONS.includes(todo.remindBeforeMinutes as (typeof REMIND_OPTIONS)[number]) && (
                        <option value={todo.remindBeforeMinutes}>{remindLabel(todo.remindBeforeMinutes)}</option>
                      )}
                    </select>
                  </label>
                  {todo.dueAt > 0 && (
                    <span className={`notes-due${overdue ? ' is-overdue' : ''}`}>
                      {overdue ? `${t('notes.overdue')} · ` : ''}
                      {formatDue(todo.dueAt)}
                    </span>
                  )}
                  <button
                    type="button"
                    className="notes-icon-btn is-danger"
                    title={t('common.delete')}
                    onClick={() => void handleDeleteTodo(todo.id)}
                  >
                    <Trash2 size={16} />
                  </button>
                </li>
              );
            })}
          </ul>

          <div className="notes-settings-row">
            <label>
              <span>{t('notes.defaultRemind')}</span>
              <select
                value={state.settings.defaultRemindBeforeMinutes}
                onChange={(event) => void updateSettings({ defaultRemindBeforeMinutes: Number(event.target.value) })}
              >
                {REMIND_OPTIONS.map((minutes) => (
                  <option key={minutes} value={minutes}>{remindLabel(minutes)}</option>
                ))}
              </select>
            </label>
          </div>
        </div>
      )}
    </div>
  );
}

export default NotesApp;
