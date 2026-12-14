const labels = {
  brief: "每日晨报",
  dashboard: "家庭看板",
  calendar: "月历",
  mijia: "米家",
  words: "背单词",
  photos: "电子相框",
};

export const defaultMenu = { order: Object.keys(labels), hidden: [], selected: "brief" };

export default function X4MenuSettings({ menu, onChange }) {
  const { order, hidden, selected } = menu;
  const visible = order.filter((id) => !hidden.includes(id));

  function move(index, direction) {
    const next = order.slice();
    const target = index + direction;
    [next[index], next[target]] = [next[target], next[index]];
    onChange({ ...menu, order: next });
  }

  function toggle(id, checked) {
    const next = checked ? hidden.filter((item) => item !== id) : [...hidden, id];
    const first = order.find((item) => !next.includes(item));
    if (!first) return;
    onChange({ ...menu, hidden: next, selected: next.includes(selected) ? first : selected });
  }

  return (
    <section aria-label="功能菜单" className="x4-menu-settings">
      <h4>功能菜单</h4>
      <p className="muted">适用于 v0.9.17 及以上。至少显示一项。X4 在菜单长按确认可同步，短按返回可续读。</p>
      <div className="x4-options">
        <label>
          打开菜单时默认选中
          <select value={selected} onChange={(event) => onChange({ ...menu, selected: event.target.value })}>
            {visible.map((id) => (
              <option key={id} value={id}>
                {labels[id]}
              </option>
            ))}
          </select>
        </label>
      </div>
      {order.map((id, index) => {
        const shown = visible.includes(id);
        return (
          <div className="x4-host" key={id}>
            <label>
              <input
                type="checkbox"
                checked={shown}
                disabled={shown && visible.length === 1}
                onChange={(event) => toggle(id, event.target.checked)}
              />
              <span>{labels[id]}</span>
            </label>
            <button
              type="button"
              className="btn btn-sm"
              aria-label={"上移 " + labels[id]}
              disabled={index === 0}
              onClick={() => move(index, -1)}
            >
              ↑
            </button>
            <button
              type="button"
              className="btn btn-sm"
              aria-label={"下移 " + labels[id]}
              disabled={index === order.length - 1}
              onClick={() => move(index, 1)}
            >
              ↓
            </button>
          </div>
        );
      })}
      <button type="button" className="btn btn-sm" onClick={() => onChange(defaultMenu)}>
        恢复默认菜单
      </button>
    </section>
  );
}
