// HaloDesk dual-theme manager (dark / light / system), persisted locally in localStorage.
const STORAGE_KEY = "halodesk-ui-theme";
const VALID_MODES = new Set(["system", "dark", "light"]);

export function getSavedThemeMode(storage = globalThis.localStorage) {
  try {
    const value = storage?.getItem?.(STORAGE_KEY);
    return VALID_MODES.has(value) ? value : "dark";
  } catch {
    return "dark";
  }
}

export function resolveTheme(mode, win = globalThis.window) {
  if (mode === "light") return "halodesk-light";
  if (mode === "dark") return "halodesk-dark";
  try {
    return win?.matchMedia?.("(prefers-color-scheme: light)")?.matches
      ? "halodesk-light"
      : "halodesk-dark";
  } catch {
    return "halodesk-dark";
  }
}

export function applyTheme(mode, doc = globalThis.document, win = globalThis.window) {
  const safeMode = VALID_MODES.has(mode) ? mode : "dark";
  const resolved = resolveTheme(safeMode, win);
  if (doc?.documentElement) {
    doc.documentElement.dataset.uiTheme = resolved;
    doc.documentElement.dataset.hdThemeMode = safeMode;
  }
  return resolved;
}

export function createThemeController({ doc = globalThis.document, win = globalThis.window, storage = globalThis.localStorage, onChange = () => {} } = {}) {
  let mode = getSavedThemeMode(storage);
  let resolved = applyTheme(mode, doc, win);
  let media = null;

  const handleMediaChange = () => {
    if (mode !== "system") return;
    resolved = applyTheme(mode, doc, win);
    onChange({ mode, resolved });
  };

  try {
    media = win?.matchMedia?.("(prefers-color-scheme: light)") || null;
    media?.addEventListener?.("change", handleMediaChange);
  } catch {}

  function setMode(nextMode) {
    if (!VALID_MODES.has(nextMode)) return resolved;
    mode = nextMode;
    try {
      storage?.setItem?.(STORAGE_KEY, mode);
    } catch {}
    resolved = applyTheme(mode, doc, win);
    onChange({ mode, resolved });
    return resolved;
  }

  function toggle() {
    return setMode(resolved === "halodesk-dark" ? "light" : "dark");
  }

  return {
    getMode: () => mode,
    getResolved: () => resolved,
    isDark: () => resolved === "halodesk-dark",
    setMode,
    toggle,
    dispose() {
      try {
        media?.removeEventListener?.("change", handleMediaChange);
      } catch {}
    },
  };
}
