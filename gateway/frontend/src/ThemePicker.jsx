import { useSyncExternalStore } from "react";

const preference = () => document.documentElement.dataset.theme;
function subscribe(update) {
  window.addEventListener("hub-theme", update);
  return () => window.removeEventListener("hub-theme", update);
}

export default function ThemePicker() {
  const value = useSyncExternalStore(subscribe, preference);
  return (
    <label className="theme-picker">
      <svg aria-hidden="true" viewBox="0 0 24 24" width="16" height="16" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
        {value === "system" ? (
          <path d="M4 4h16a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2ZM12 17v4m-4 0h8" />
        ) : value === "dark" ? (
          <path d="M20.8 13.6A9 9 0 1 1 10.4 3.2a7.2 7.2 0 0 0 10.4 10.4Z" />
        ) : (
          <><circle cx="12" cy="12" r="4" /><path d="M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.5 1.5m11 11L19 19M5 19l1.5-1.5m11-11L19 5" /></>
        )}
      </svg>
      <select aria-label="界面主题" value={value} onChange={(e) => window.setHubTheme(e.target.value)}>
        <option value="system">跟随系统</option>
        <option value="light">浅色</option>
        <option value="dark">深色</option>
      </select>
    </label>
  );
}
