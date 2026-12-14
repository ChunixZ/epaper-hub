import { memo } from "react";
export default memo(function Ai() {
  return (
    <>
      <div className="card">
        <h3>大模型对话 (OpenAI / DeepSeek) 与语音播报设置</h3>
        <form
          className="form-grid"
          onSubmit={(event) => {
            saveAI(event);
          }}
        >
          <label>
            对话服务商
            <select
              id="ai-provider"
              onChange={(event) => {
                onProviderChange();
              }}
            >
              <option value="openai">OpenAI (ChatGPT / 兼容代理)</option>
              <option value="deepseek">DeepSeek (深度求索)</option>
            </select>
          </label>
          <label>
            语音识别 (STT)
            <select id="ai-stt">
              <option value="free-google">免费免 Key 语音识别（中英混说，推荐）</option>
              <option value="gpt-4o-mini-transcribe">OpenAI gpt-4o-mini-transcribe</option>
              <option value="whisper-1">OpenAI whisper-1</option>
            </select>
          </label>
          <label className="span-2">
            对话模型（下拉选择，或点击右侧自动拉取账号可用模型）
            <div className="btn-group" style={{ marginTop: "4px" }}>
              <select
                id="ai-model-select"
                style={{ flex: "1" }}
                onChange={(event) => {
                  onModelSelectChange();
                }}
              ></select>
              <button
                type="button"
                className="btn"
                id="btn-fetch-models"
                onClick={(event) => {
                  fetchAIModels();
                }}
              >
                🔄 自动拉取模型
              </button>
            </div>
            <input
              id="ai-model-custom"
              className="hidden"
              style={{ marginTop: "6px" }}
              placeholder="输入自定义模型名，如 chatgpt-4o-latest / deepseek-chat"
            />
            <div id="ai-models-pills" className="pill-row" style={{ marginTop: "6px" }}></div>
          </label>
          <label>
            TTS 播报引擎
            <select id="ai-tts">
              <option value="edge-tts">edge-tts（免费高质量中文）</option>
              <option value="openai-tts">OpenAI gpt-4o-mini-tts</option>
            </select>
          </label>
          <label>
            edge-tts 音色
            <select id="ai-voice">
              <option value="zh-CN-XiaoxiaoNeural">晓晓 (自然女声)</option>
              <option value="zh-CN-YunxiNeural">云希 (自然男声)</option>
              <option value="zh-CN-XiaoyiNeural">晓伊 (温和女声)</option>
              <option value="zh-CN-YunjianNeural">云健 (沉稳男声)</option>
            </select>
          </label>
          <label>
            OpenAI API Key <span id="ai-key-flag" className="muted"></span>
            <input id="ai-key" type="password" placeholder="sk-proj-...（留空保持已保存的 Key）" />
          </label>
          <label>
            OpenAI Base URL（官方或兼容代理）
            <input id="ai-base" placeholder="https://api.openai.com/v1" />
          </label>
          <label>
            DeepSeek API Key <span id="ai-ds-key-flag" className="muted"></span>
            <input id="ai-ds-key" type="password" placeholder="sk-...（留空保持已保存的 Key）" />
          </label>
          <label>
            DeepSeek Base URL
            <input id="ai-ds-base" placeholder="https://api.deepseek.com/v1" />
          </label>
          <label className="span-2">
            OpenAI Admin Key（选填，查全账号官方美元费用） <span id="ai-adm-flag" className="muted"></span>
            <input id="ai-admin-key" type="password" placeholder="sk-admin-..." />
          </label>
          <label className="span-2">
            System Prompt
            <textarea id="ai-prompt" rows="3"></textarea>
          </label>
          <div className="span-2 check-row">
            <label className="inline">
              <input type="checkbox" id="ai-tools" defaultChecked /> 启用 Tool
              Call（语音控白名单米家、查局域网主机、查温湿度、加生词本；DeepSeek-V3 与 GPT-4o 均支持）
            </label>
          </div>
          <div className="span-2 btn-group">
            <button type="submit" className="btn btn-primary">
              保存 AI 配置
            </button>
            <button
              type="button"
              className="btn"
              onClick={(event) => {
                previewTTS();
              }}
            >
              ▶ 试听当前 TTS 音色
            </button>
          </div>
        </form>
        <audio
          id="tts-audio"
          controls
          className="hidden"
          style={{ marginTop: "10px", width: "100%" }}
        ></audio>
      </div>

      <div className="card" style={{ marginTop: "16px" }}>
        <h3>网页端直接测试当前大模型 + 工具调用</h3>
        <div className="btn-group">
          <input
            id="ai-test-input"
            style={{ flex: "1" }}
            placeholder="试着输入：树莓派现在CPU和温度多少？ / 把 ephemeral 加入生词本"
          />
          <button
            className="btn btn-primary"
            onClick={(event) => {
              testAI();
            }}
          >
            发送测试
          </button>
        </div>
        <pre id="ai-test-out" className="code-out hidden"></pre>
        <div id="ai-usage-box" className="info-box" style={{ marginTop: "12px" }}></div>
      </div>
    </>
  );
});
