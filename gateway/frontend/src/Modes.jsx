import { memo } from "react";
export default memo(function Modes() {
  return (
    <>
      <div className="card">
        <h3>免费天气源（Open-Meteo）与刷新省电策略</h3>
        <div className="btn-group">
          <input id="city-q" placeholder="搜索城市名（如：上海 / 北京 / 深圳）" style={{ flex: "1" }} />
          <button
            className="btn"
            onClick={(event) => {
              searchCity();
            }}
          >
            搜索城市
          </button>
        </div>
        <div id="city-results" className="pill-row" style={{ marginTop: "8px" }}></div>
        <form
          className="form-grid"
          style={{ marginTop: "12px" }}
          onSubmit={(event) => {
            saveWeatherAndRefresh(event);
          }}
        >
          <label>
            城市
            <input id="w-city" />
          </label>
          <label>
            时区
            <input id="w-tz" defaultValue="Asia/Shanghai" />
          </label>
          <label>
            纬度
            <input id="w-lat" type="number" step="0.0001" />
          </label>
          <label>
            经度
            <input id="w-lon" type="number" step="0.0001" />
          </label>
          <label>
            时钟局刷间隔 (分)
            <input id="r-clk" type="number" defaultValue="1" />
          </label>
          <label>
            全刷消残影周期 (次)
            <input id="r-full" type="number" defaultValue="30" />
          </label>
          <label>
            联网同步周期 (分)
            <input id="r-sync" type="number" defaultValue="30" />
          </label>
          <label>
            夜间降频间隔 (分)
            <input id="r-nint" type="number" defaultValue="15" />
          </label>
          <div className="span-2 check-row">
            <label className="inline">
              <input type="checkbox" id="r-night" defaultChecked /> 启用夜间省电（00:00 - 07:00）
            </label>
          </div>
          <div className="span-2">
            <button type="submit" className="btn btn-primary">
              保存天气与刷新策略
            </button>
          </div>
        </form>
      </div>

      <div className="card" style={{ marginTop: "16px" }}>
        <h3>v3 墨水屏显示与交互偏好（同步下发给设备）</h3>
        <form
          className="form-grid"
          onSubmit={(event) => {
            saveDisplayPrefs(event);
          }}
        >
          <label>
            系统语言
            <select id="dp-lang">
              <option value="zh">中文（默认）</option>
              <option value="en">English</option>
            </select>
          </label>
          <label>
            屏幕外观（替代无背光亮度调节）
            <select id="dp-dark">
              <option value="0">浅色（白底黑字）</option>
              <option value="1">深色（黑底白字反色）</option>
            </select>
          </label>
          <label>
            屏幕旋转
            <select id="dp-rot">
              <option value="0">0°（标准）</option>
              <option value="1">90°</option>
              <option value="2">180°</option>
              <option value="3">270°</option>
            </select>
          </label>
          <label>
            系统字号（全局生效）
            <select id="dp-fsize">
              <option value="16">16px（紧凑）</option>
              <option value="20">20px（标准推荐）</option>
              <option value="24">24px（护眼大字）</option>
            </select>
          </label>
          <label>
            自动休眠时长
            <select id="dp-sleep">
              <option value="10">10 秒</option>
              <option value="30">30 秒</option>
              <option value="60">60 秒</option>
            </select>
          </label>
          <label>
            语音音量
            <select id="dp-vol">
              <option value="0">静音</option>
              <option value="40">40%</option>
              <option value="70">70%</option>
              <option value="100">100%</option>
            </select>
          </label>
          <div className="span-2 check-row">
            <label className="inline">
              <input type="checkbox" id="dp-topbar" defaultChecked /> 显示顶部 18px 常驻状态栏（时间 · 日期 ·
              天气 · 电量）
            </label>
            <label className="inline">
              <input type="checkbox" id="dp-led" defaultChecked /> 启用板载状态指示灯 (GPIO3)
            </label>
          </div>
          <div className="span-2">
            <button type="submit" className="btn btn-primary">
              保存 v3 屏幕显示偏好
            </button>
          </div>
        </form>
      </div>

      <div className="card" style={{ marginTop: "16px" }}>
        <div className="card-header">
          <h3>7 大模式编排（支持拖拽或 ↑/↓ 自定义排序与开关）</h3>
          <button
            type="button"
            className="btn btn-sm"
            onClick={(event) => {
              resetDefaultModes();
            }}
          >
            恢复默认顺序
          </button>
        </div>
        <div className="muted" style={{ marginBottom: "10px", fontSize: "12px" }}>
          调整顺序并保存后，在墨水屏「设置 → 同步资源」即可同步新的 PWR
          按键切换顺序（系统设置始终保留防误锁）。
        </div>
        <div id="modes-list" className="stack"></div>
        <button
          className="btn btn-primary"
          style={{ marginTop: "12px" }}
          onClick={(event) => {
            saveModes();
          }}
        >
          保存模式编排
        </button>
      </div>
    </>
  );
});
