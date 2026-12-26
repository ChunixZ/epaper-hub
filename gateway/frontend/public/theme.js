// Run before styles load, including on the login screen.
(() => {
  const root = document.documentElement;
  const { themeKey, themeDefault } = root.dataset;
  const system = matchMedia("(prefers-color-scheme: dark)");

  function apply(value) {
    const preference = ["light", "dark", "system"].includes(value) ? value : themeDefault;
    root.dataset.theme = preference;
    root.dataset.scheme = preference === "system" ? (system.matches ? "dark" : "light") : preference;
    window.dispatchEvent(new Event("hub-theme"));
  }

  let saved;
  try { saved = localStorage.getItem(themeKey); } catch { /* Storage can be disabled. */ }
  apply(saved);
  system.addEventListener("change", () => {
    if (root.dataset.theme === "system") apply("system");
  });
  window.addEventListener("storage", (event) => {
    if (event.key === themeKey || event.key === null) apply(event.newValue);
  });
  window.setHubTheme = (value) => {
    apply(value);
    try { localStorage.setItem(themeKey, root.dataset.theme); } catch { /* Keep the session choice. */ }
  };
})();
