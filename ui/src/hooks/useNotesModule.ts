import { useEffect, useState } from 'react';
import { bridgeRequest } from './useBridge';

/**
 * 内置模块「随笔与待办」开关的跨组件单一事实源。
 * 同一 WebView 内通过轻量订阅即时同步；跨窗口依赖各自重新读取 /notes/moduleEnabled。
 */

type Listener = (enabled: boolean) => void;

let cached: boolean | null = null;
const listeners = new Set<Listener>();

function publish(enabled: boolean) {
  cached = enabled;
  listeners.forEach((listener) => listener(enabled));
}

async function loadFromConfig(): Promise<boolean | null> {
  try {
    const value = await bridgeRequest<boolean | null>(
      'config.get',
      { key: '/notes/moduleEnabled' },
      { silent: true },
    );
    return value !== false;
  } catch {
    return null;
  }
}

export function useNotesModuleEnabled(): boolean {
  const [enabled, setEnabled] = useState(cached ?? true);

  useEffect(() => {
    let alive = true;
    if (cached === null) {
      void loadFromConfig().then((value) => {
        if (!alive || value === null || cached !== null) return;
        cached = value;
        setEnabled(value);
      });
    }
    const listener: Listener = (next) => {
      if (alive) setEnabled(next);
    };
    listeners.add(listener);
    return () => {
      alive = false;
      listeners.delete(listener);
    };
  }, []);

  return enabled;
}

export function setNotesModuleEnabled(enabled: boolean) {
  publish(enabled);
  void bridgeRequest('config.set', { key: '/notes/moduleEnabled', value: enabled }).catch(() => {
    publish(!enabled);
  });
  window.dispatchEvent(
    new CustomEvent('tools3000:module-toggle', { detail: { id: 'notes', enabled } }),
  );
}
