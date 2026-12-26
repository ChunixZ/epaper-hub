import { useEffect, useRef, useState } from "react";
import { api, apiJson, toast } from "./api";

const DEFAULT_AI_MODELS = {
  openai: [
    ["chatgpt-4o-latest", "chatgpt-4o-latest（ChatGPT 网页端同款对话模型）"],
    ["gpt-5-chat-latest", "gpt-5-chat-latest（ChatGPT GPT-5 对话模型）"],
    ["gpt-4o", "gpt-4o（旗舰全能，支持工具调用）"],
    ["gpt-4o-mini", "gpt-4o-mini（低延迟高性价比，支持工具调用）"],
    ["gpt-5", "gpt-5（旗舰推理与全能）"],
    ["gpt-5-mini", "gpt-5-mini"],
    ["gpt-4.1", "gpt-4.1"],
    ["gpt-4.1-mini", "gpt-4.1-mini"],
  ],
  deepseek: [
    ["deepseek-chat", "deepseek-chat（DeepSeek-V3，支持工具调用）"],
    ["deepseek-reasoner", "deepseek-reasoner（DeepSeek-R1 深度推理）"],
  ],
};

export default function Ai({ overview, onChanged }) {
  const s = overview?.settings?.ai || {};
  const sec = overview?.secrets_status || {};
  const u = overview?.ai_usage || {};

  const [provider, setProvider] = useState(s.provider || "openai");
  const [model, setModel] = useState(
    (s.provider || "openai") === "deepseek" ? s.deepseek_model || "deepseek-chat" : s.model || "chatgpt-4o-latest",
  );
  const [stt, setStt] = useState(s.stt_model || "free-google");
  const [tts, setTts] = useState(s.tts_engine || "edge-tts");
  const [voice, setVoice] = useState(s.tts_voice || "zh-CN-XiaoxiaoNeural");
  const [openaiBase, setOpenaiBase] = useState(sec.openai_base_url || "https://api.openai.com/v1");
  const [dsBase, setDsBase] = useState(sec.deepseek_base_url || "https://api.deepseek.com/v1");
  const [openaiKey, setOpenaiKey] = useState("");
  const [dsKey, setDsKey] = useState("");
  const [adminKey, setAdminKey] = useState("");
  const [prompt, setPrompt] = useState(s.system_prompt || "");
  const [tools, setTools] = useState(s.enable_tools !== false);

  const [fetched, setFetched] = useState({});
  const [fetching, setFetching] = useState(false);
  const [saving, setSaving] = useState(false);
  const [testInput, setTestInput] = useState("");
  const [testOut, setTestOut] = useState("");
  const [testing, setTesting] = useState(false);
  const [audioUrl, setAudioUrl] = useState("");
  const audioRef = useRef(null);
  const hydrated = useRef(false);

  useEffect(() => {
    if (!overview || hydrated.current) return;
    hydrated.current = true;
    const aiCfg = overview.settings?.ai || {};
    const secSt = overview.secrets_status || {};
    const prov = aiCfg.provider || "openai";
    setProvider(prov);
    setModel(prov === "deepseek" ? aiCfg.deepseek_model || "deepseek-chat" : aiCfg.model || "chatgpt-4o-latest");
    setStt(aiCfg.stt_model || "free-google");
    setTts(aiCfg.tts_engine || "edge-tts");
    setVoice(aiCfg.tts_voice || "zh-CN-XiaoxiaoNeural");
    setOpenaiBase(secSt.openai_base_url || "https://api.openai.com/v1");
    setDsBase(secSt.deepseek_base_url || "https://api.deepseek.com/v1");
    setPrompt(aiCfg.system_prompt || "");
    setTools(aiCfg.enable_tools !== false);
  }, [overview]);

  useEffect(() => {
    return () => {
      if (audioUrl) URL.revokeObjectURL(audioUrl);
    };
  }, [audioUrl]);

  const rawOptions = fetched[provider]?.length ? fetched[provider] : DEFAULT_AI_MODELS[provider] || DEFAULT_AI_MODELS.openai;
  const options = rawOptions.map((o) => (Array.isArray(o) ? o : [o, o]));
  const optionValues = options.map(([v]) => v);
  const isCustom = !optionValues.includes(model);

  function onProviderChange(nextProv) {
    setProvider(nextProv);
    const target = nextProv === "deepseek" ? s.deepseek_model || "deepseek-chat" : s.model || "chatgpt-4o-latest";
    setModel(target);
  }

  async function fetchModels() {
    setFetching(true);
    try {
      const apiKey = provider === "deepseek" ? dsKey.trim() : openaiKey.trim();
      const baseUrl = provider === "deepseek" ? dsBase.trim() : openaiBase.trim();
      const res = await apiJson("/api/admin/ai/models", "POST", {
        provider,
        api_key: apiKey || undefined,
        base_url: baseUrl || undefined,
      });
      const list = res.models || [];
      setFetched((prev) => ({ ...prev, [provider]: list }));
      if (list.length && !list.includes(model)) setModel(list[0]);
      toast(`已从 ${provider.toUpperCase()} 拉取 ${list.length} 个可用模型并填入下拉框`);
    } catch (err) {
      toast("拉取模型失败: " + err.message);
    } finally {
      setFetching(false);
    }
  }

  async function saveAI(e) {
    e.preventDefault();
    setSaving(true);
    try {
      await apiJson("/api/admin/settings/ai", "PUT", {
        value: {
          provider,
          model: provider === "openai" ? model.trim() || "chatgpt-4o-latest" : s.model || "chatgpt-4o-latest",
          deepseek_model: provider === "deepseek" ? model.trim() || "deepseek-chat" : s.deepseek_model || "deepseek-chat",
          stt_model: stt,
          tts_engine: tts,
          tts_voice: voice,
          enable_tools: tools,
          system_prompt: prompt,
        },
      });
      await apiJson("/api/admin/secrets", "PUT", {
        openai_api_key: openaiKey || undefined,
        openai_admin_key: adminKey || undefined,
        openai_base_url: openaiBase.trim(),
        deepseek_api_key: dsKey || undefined,
        deepseek_base_url: dsBase.trim(),
      });
      setOpenaiKey("");
      setDsKey("");
      setAdminKey("");
      toast("AI 配置已加密保存");
      onChanged?.();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setSaving(false);
    }
  }

  async function previewTTS() {
    try {
      const res = await api("/api/admin/tts/preview", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ text: "你好，我是你的桌面黑白墨水屏智能语音助手。" }),
        timeoutMs: 30000,
      });
      const blob = await res.blob();
      const nextUrl = URL.createObjectURL(blob);
      setAudioUrl((prev) => {
        if (prev) URL.revokeObjectURL(prev);
        return nextUrl;
      });
      setTimeout(() => audioRef.current?.play().catch(() => {}), 50);
    } catch (err) {
      toast("试听失败: " + err.message);
    }
  }

  async function testAI() {
    if (!testInput.trim()) return;
    setTesting(true);
    setTestOut("正在调用大模型...");
    try {
      const res = await apiJson("/api/admin/ai/test", "POST", { text: testInput }, { timeoutMs: 60000 });
      setTestOut(JSON.stringify(res, null, 2));
      onChanged?.();
    } catch (err) {
      setTestOut("调用失败: " + err.message);
    } finally {
      setTesting(false);
    }
  }

  return (
    <div className="stack">
      <div className="card">
        <h3>大模型对话 (OpenAI / DeepSeek) 与语音播报设置</h3>
        <form className="form-grid" onSubmit={saveAI}>
          <label>
            对话服务商
            <select value={provider} onChange={(e) => onProviderChange(e.target.value)}>
              <option value="openai">OpenAI (ChatGPT / 兼容代理)</option>
              <option value="deepseek">DeepSeek (深度求索)</option>
            </select>
          </label>
          <label>
            语音识别 (STT)
            <select value={stt} onChange={(e) => setStt(e.target.value)}>
              <option value="free-google">免费免 Key 语音识别（中英混说，推荐）</option>
              <option value="gpt-4o-mini-transcribe">OpenAI gpt-4o-mini-transcribe</option>
              <option value="whisper-1">OpenAI whisper-1</option>
            </select>
          </label>
          <label className="span-2">
            对话模型（下拉选择，或点击右侧自动拉取账号可用模型）
            <div className="btn-group" style={{ marginTop: 4 }}>
              <select
                style={{ flex: 1 }}
                value={isCustom ? "__custom__" : model}
                onChange={(e) => {
                  if (e.target.value === "__custom__") setModel("");
                  else setModel(e.target.value);
                }}
              >
                {options.map(([val, lbl]) => (
                  <option key={val} value={val}>
                    {lbl}
                  </option>
                ))}
                <option value="__custom__">✏️ 手动输入自定义模型名...</option>
              </select>
              <button type="button" className="btn" disabled={fetching} onClick={fetchModels}>
                {fetching ? "拉取中..." : "🔄 自动拉取模型"}
              </button>
            </div>
            {isCustom && (
              <input
                style={{ marginTop: 6 }}
                value={model}
                placeholder="输入自定义模型名，如 chatgpt-4o-latest / deepseek-chat"
                onChange={(e) => setModel(e.target.value)}
              />
            )}
            {!!fetched[provider]?.length && (
              <div className="pill-row" style={{ marginTop: 6 }}>
                {fetched[provider].slice(0, 12).map((m) => (
                  <button
                    key={m}
                    type="button"
                    className={"pill" + (model === m ? " active" : "")}
                    onClick={() => setModel(m)}
                  >
                    {m}
                  </button>
                ))}
                {fetched[provider].length > 12 && (
                  <span className="muted" style={{ fontSize: 12, alignSelf: "center" }}>
                    共 {fetched[provider].length} 个（上方下拉框可选全部）
                  </span>
                )}
              </div>
            )}
          </label>
          <label>
            TTS 播报引擎
            <select value={tts} onChange={(e) => setTts(e.target.value)}>
              <option value="edge-tts">edge-tts（免费高质量中文）</option>
              <option value="openai-tts">OpenAI gpt-4o-mini-tts</option>
            </select>
          </label>
          <label>
            edge-tts 音色
            <select value={voice} onChange={(e) => setVoice(e.target.value)}>
              <option value="zh-CN-XiaoxiaoNeural">晓晓 (自然女声)</option>
              <option value="zh-CN-YunxiNeural">云希 (自然男声)</option>
              <option value="zh-CN-XiaoyiNeural">晓伊 (温和女声)</option>
              <option value="zh-CN-YunjianNeural">云健 (沉稳男声)</option>
            </select>
          </label>
          <label>
            OpenAI API Key <span className="muted">{sec.has_openai_api_key ? "(已配置 ✓)" : "(未配置)"}</span>
            <input
              type="password"
              value={openaiKey}
              placeholder="sk-proj-...（留空保持已保存的 Key）"
              onChange={(e) => setOpenaiKey(e.target.value)}
            />
          </label>
          <label>
            OpenAI Base URL（官方或兼容代理）
            <input value={openaiBase} placeholder="https://api.openai.com/v1" onChange={(e) => setOpenaiBase(e.target.value)} />
          </label>
          <label>
            DeepSeek API Key <span className="muted">{sec.has_deepseek_api_key ? "(已配置 ✓)" : "(未配置)"}</span>
            <input
              type="password"
              value={dsKey}
              placeholder="sk-...（留空保持已保存的 Key）"
              onChange={(e) => setDsKey(e.target.value)}
            />
          </label>
          <label>
            DeepSeek Base URL
            <input value={dsBase} placeholder="https://api.deepseek.com/v1" onChange={(e) => setDsBase(e.target.value)} />
          </label>
          <label className="span-2">
            OpenAI Admin Key（选填，查全账号官方美元费用）{" "}
            <span className="muted">{sec.has_openai_admin_key ? "(已配置 ✓)" : "(未配置)"}</span>
            <input type="password" value={adminKey} placeholder="sk-admin-..." onChange={(e) => setAdminKey(e.target.value)} />
          </label>
          <label className="span-2">
            System Prompt
            <textarea rows="3" value={prompt} onChange={(e) => setPrompt(e.target.value)} />
          </label>
          <div className="span-2 check-row">
            <label className="inline">
              <input type="checkbox" checked={tools} onChange={(e) => setTools(e.target.checked)} /> 启用 Tool
              Call（语音控白名单米家、查局域网主机、查温湿度、加生词本；DeepSeek-V3 与 GPT-4o 均支持）
            </label>
          </div>
          <div className="span-2 btn-group">
            <button type="submit" className="btn btn-primary" disabled={saving}>
              {saving ? "保存中..." : "保存 AI 配置"}
            </button>
            <button type="button" className="btn" onClick={previewTTS}>
              ▶ 试听当前 TTS 音色
            </button>
          </div>
        </form>
        {audioUrl && (
          <audio ref={audioRef} controls src={audioUrl} style={{ marginTop: 10, width: "100%" }} />
        )}
      </div>

      <div className="card">
        <h3>网页端直接测试当前大模型 + 工具调用</h3>
        <div className="btn-group">
          <input
            style={{ flex: 1 }}
            value={testInput}
            placeholder="试着输入：树莓派现在CPU和温度多少？ / 把 ephemeral 加入生词本"
            onChange={(e) => setTestInput(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "Enter") {
                e.preventDefault();
                testAI();
              }
            }}
          />
          <button type="button" className="btn btn-primary" disabled={testing} onClick={testAI}>
            {testing ? "请求中..." : "发送测试"}
          </button>
        </div>
        {testOut && <pre className="code-out">{testOut}</pre>}
        <div className="info-box" style={{ marginTop: 12 }}>
          <strong>API 用量统计（{u.source || "local"}）</strong>：今日 {u.today_calls || 0} 次 / {u.today_tokens || 0} tokens / $
          {u.official_today_usd ?? u.today_usd ?? 0}；本月 ${u.official_month_usd ?? u.month_usd ?? 0}
        </div>
      </div>
    </div>
  );
}
