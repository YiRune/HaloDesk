// HaloDesk custom geometric SVG icon set (consistent 24x24 grid, 1.75px stroke).

export const HALODESK_LOGO = `<svg viewBox="0 0 512 512" aria-hidden="true"><path fill="none" stroke="currentColor" stroke-width="48.6" stroke-linecap="round" d="M 413.58 160.38 A 184.32 184.32 0 0 1 160.38 413.58 M 98.42 351.62 A 184.32 184.32 0 0 1 351.62 98.42"/><rect x="165.10" y="165.10" width="181.80" height="181.80" rx="25.1" ry="25.1" transform="rotate(45 256 256)" fill="currentColor"/></svg>`;

const svg = (inner, className = "hd-icon") =>
  `<svg class="${className}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${inner}</svg>`;

const iconPaths = {
  // Navigation & UI
  controlCenter: `<rect x="2" y="4" width="20" height="6" rx="3"/><circle cx="7" cy="7" r="1" fill="currentColor"/><rect x="2" y="14" width="20" height="6" rx="3"/><circle cx="17" cy="17" r="1" fill="currentColor"/>`,
  notifications: `<path d="M5 10a7 7 0 0 1 14 0c0 4 2 5 2 7H3c0-2 2-3 2-7ZM10 20q2 2 4 0"/>`,
  overview: `<rect x="3" y="3" width="7.5" height="9" rx="2"/><rect x="13.5" y="3" width="7.5" height="5" rx="2"/><rect x="13.5" y="11" width="7.5" height="10" rx="2"/><rect x="3" y="15" width="7.5" height="6" rx="2"/>`,
  beauty: `<path d="M12 3l1.9 5.1L19 10l-5.1 1.9L12 17l-1.9-5.1L5 10l5.1-1.9L12 3z"/><path d="M19 16l.8 2.2L22 19l-2.2.8L19 22l-.8-2.2L16 19l2.2-.8L19 16z"/>`,
  widgets: `<rect x="3" y="3" width="8" height="8" rx="2"/><rect x="13" y="3" width="8" height="8" rx="2"/><rect x="3" y="13" width="8" height="8" rx="2"/><circle cx="17" cy="17" r="4"/>`,
  settings: `<circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33h.01a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82v.01a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/>`,
  search: `<circle cx="11" cy="11" r="7"/><path d="m20 20-3.8-3.8"/>`,
  sun: `<circle cx="12" cy="12" r="4"/><path d="M12 2v2m0 16v2M4.93 4.93l1.41 1.41m11.32 11.32 1.41 1.41M2 12h2m16 0h2M4.93 19.07l1.41-1.41m11.32-11.32 1.41-1.41"/>`,
  moon: `<path d="M21 12.8A9 9 0 1 1 11.2 3a7 7 0 0 0 9.8 9.8z"/>`,
  monitor: `<rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8m-4-4v4"/>`,
  arrowRight: `<path d="M5 12h14m-6-6 6 6-6 6"/>`,
  shield: `<path d="M12 3l7 3v5c0 4.9-3 8.8-7 10-4-1.2-7-5.1-7-10V6l7-3z"/><path d="m9 12 2 2 4-4"/>`,

  // Modules
  taskbar: `<rect x="2" y="4" width="20" height="16" rx="3"/><line x1="2" y1="15.5" x2="22" y2="15.5"/><circle cx="7" cy="17.8" r="0.8" fill="currentColor" stroke="none"/><circle cx="10.5" cy="17.8" r="0.8" fill="currentColor" stroke="none"/><rect x="14" y="17.1" width="5" height="1.4" rx="0.7" fill="currentColor" stroke="none"/>`,
  icons: `<path d="M17.9 17.9A10.1 10.1 0 0 1 12 20c-7 0-11-8-11-8a18.5 18.5 0 0 1 5.1-5.9"/><path d="M9.9 4.2A9.1 9.1 0 0 1 12 4c7 0 11 8 11 8a18.5 18.5 0 0 1-2.2 3.2"/><path d="M14.1 14.1a3 3 0 1 1-4.2-4.2"/><path d="m3 3 18 18"/>`,
  dock: `<rect x="2" y="4" width="20" height="16" rx="3"/><rect x="5" y="14" width="14" height="4" rx="2"/><circle cx="8.2" cy="16" r="0.85" fill="currentColor" stroke="none"/><circle cx="12" cy="16" r="0.85" fill="currentColor" stroke="none"/><circle cx="15.8" cy="16" r="0.85" fill="currentColor" stroke="none"/>`,
  dynamicIsland: `<rect x="3" y="8" width="18" height="8" rx="4"/><circle cx="7.5" cy="12" r="1.4" fill="currentColor" stroke="none"/><line x1="11.5" y1="12" x2="17" y2="12"/>`,
  radial: `<circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="3"/><path d="M12 3v6m0 6v6M3 12h6m6 0h6"/>`,
  minimize: `<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M9 20h6m-3-4v4"/>`,

  // Widgets
  clock: `<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.5 2"/>`,
  calendar: `<rect x="3" y="4.5" width="18" height="16.5" rx="2.5"/><path d="M16 2.5v4M8 2.5v4M3 9.5h18"/><rect x="7" y="13" width="3" height="3" rx="0.6" fill="currentColor" stroke="none"/>`,
  weather: `<path d="M17.5 19H7a4 4 0 0 1-.8-7.9A5.5 5.5 0 0 1 16.9 9.5a3.8 3.8 0 0 1 .6 9.5z"/><path d="M12 2v1.5M5.5 5l1 1"/>`,
  todayTodo: `<rect x="3.5" y="3.5" width="17" height="17" rx="3"/><path d="m7.5 9.5 1.8 1.8 3.2-3.2M14.5 9.5h2.5M7.5 15h9.5"/>`,
  almanac: `<path d="M4 5.5A2.5 2.5 0 0 1 6.5 3H20v16.5H6.5A2.5 2.5 0 0 0 4 21V5.5z"/><path d="M6.5 16.5H20"/><path d="M9.5 7.5h6M9.5 11h4"/>`,
  performance: `<path d="M3 16.5a9 9 0 1 1 18 0"/><path d="m12 16 4.2-4.8"/><circle cx="12" cy="16" r="1.4" fill="currentColor" stroke="none"/>`,
  deviceBattery: `<rect x="2.5" y="7" width="16.5" height="10" rx="2.2"/><path d="M21 10.5v3"/><path d="M6.5 10.5v3m3.2-3v3m3.2-3v3"/>`,
  music: `<path d="M9 18V5l11-2v13"/><circle cx="6.5" cy="18" r="2.5"/><circle cx="17.5" cy="16" r="2.5"/>`,
  spectrum: `<path d="M4 14v-4m4 8V6m4 11V7m4 10V5m4 11v-6"/>`,
  pomodoro: `<circle cx="12" cy="13.5" r="7.5"/><path d="M12 9.5v4l2.5 1.5M9.5 3.5h5M12 3.5V6"/>`,
  moments: `<rect x="3" y="4" width="18" height="16" rx="2.5"/><circle cx="8.5" cy="9.5" r="1.5"/><path d="m21 15.5-4.8-4.5a1.5 1.5 0 0 0-2.1 0L7 18"/>`,
  countdown: `<path d="M6 3h12M6 21h12"/><path d="M7.5 3c0 4 4.5 5.5 4.5 9s-4.5 5-4.5 9M16.5 3c0 4-4.5 5.5-4.5 9s4.5 5 4.5 9"/>`,
  notes: `<path d="M14 3H6.5A2.5 2.5 0 0 0 4 5.5v13A2.5 2.5 0 0 0 6.5 21H14l6-6V5.5A2.5 2.5 0 0 0 17.5 3H14z"/><path d="M14 15h6l-6 6v-6z"/><path d="M8 9h8M8 12.5h4.5"/>`,
  organizer: `<path d="M3 7.5A2.5 2.5 0 0 1 5.5 5H10l2 2.5h6.5A2.5 2.5 0 0 1 21 10v7.5A2.5 2.5 0 0 1 18.5 20h-13A2.5 2.5 0 0 1 3 17.5v-10z"/><path d="M8 13.5h8"/>`,
};

export function hdIcon(name, className = "hd-icon") {
  return svg(iconPaths[name] || iconPaths.widgets, className);
}

// Per-item accent tones for subtle icon badge identity (kept cohesive across dark & light).
export const itemTones = {
  taskbar: "sky",
  icons: "indigo",
  dock: "cyan",
  dynamicIsland: "violet",
  widgets: "emerald",
  clock: "sky",
  calendar: "rose",
  weather: "amber",
  todayTodo: "emerald",
  almanac: "orange",
  performance: "cyan",
  deviceBattery: "emerald",
  music: "indigo",
  spectrum: "violet",
  pomodoro: "rose",
  moments: "amber",
  countdown: "sky",
  organizer: "cyan",
  notes: "amber",
};
