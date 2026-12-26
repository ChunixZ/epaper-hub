"""Voice AI Pipeline: WAV -> OpenAI STT -> ChatGPT (with Tools) -> edge-tts/OpenAI TTS -> 16kHz PCM."""

import asyncio
import io
import json
import secrets
import tempfile
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import edge_tts
from openai import AsyncOpenAI

from backend.media.converters import add_vocab_word, lookup_dictionary


class VoicePipelineService:
    def __init__(self, store, host_monitor, mijia_service):
        self.store = store
        self.host_monitor = host_monitor
        self.mijia = mijia_service
        self._audio_cache: Dict[str, Tuple[float, bytes]] = {}
        self._conv_history: List[Tuple[float, str, str]] = []  # (ts, user, assistant) multi-turn memory

    def _cleanup_cache(self) -> None:
        now = time.time()
        expired = [k for k, (ts, _) in self._audio_cache.items() if now - ts > 180]
        for k in expired:
            self._audio_cache.pop(k, None)
        if len(self._audio_cache) > 16:
            oldest = sorted(self._audio_cache.items(), key=lambda kv: kv[1][0])[: len(self._audio_cache) - 16]
            for k, _ in oldest:
                self._audio_cache.pop(k, None)

    def get_audio_pcm(self, audio_id: str) -> Optional[bytes]:
        self._cleanup_cache()
        item = self._audio_cache.get(audio_id)
        return item[1] if item else None

    @staticmethod
    def _norm_url(url: str) -> str:
        return (url or "").strip().rstrip("/")

    def _get_openai_client(self, api_key: Optional[str] = None, base_url: Optional[str] = None) -> AsyncOpenAI:
        supplied_key = (api_key or "").strip()
        supplied_url = self._norm_url(base_url or "")
        stored_url = self._norm_url(self.store.get_secret("openai_base_url") or "https://api.openai.com/v1")
        if supplied_url and not supplied_key and supplied_url != stored_url:
            raise ValueError("更换接口地址时请同时提供 API Key")
        key = supplied_key or self.store.get_secret("openai_api_key")
        if not key:
            raise RuntimeError("请先在树莓派管理后台「AI 语音」页面配置 OpenAI API Key")
        url = supplied_url or stored_url
        return AsyncOpenAI(api_key=key, base_url=url, timeout=30.0)

    def _get_chat_client(self, provider: Optional[str] = None, api_key: Optional[str] = None, base_url: Optional[str] = None) -> Tuple[str, AsyncOpenAI]:
        ai_cfg = self.store.get_setting("ai") or {}
        prov = (provider or ai_cfg.get("provider") or "openai").strip().lower()
        if prov == "deepseek":
            supplied_key = (api_key or "").strip()
            supplied_url = self._norm_url(base_url or "")
            stored_url = self._norm_url(self.store.get_secret("deepseek_base_url") or "https://api.deepseek.com/v1")
            if supplied_url and not supplied_key and supplied_url != stored_url:
                raise ValueError("更换接口地址时请同时提供 API Key")
            key = supplied_key or self.store.get_secret("deepseek_api_key")
            if not key:
                raise RuntimeError("请先在树莓派管理后台「AI 语音」页面配置 DeepSeek API Key")
            url = supplied_url or stored_url
            return "deepseek", AsyncOpenAI(api_key=key, base_url=url, timeout=30.0)
        return "openai", self._get_openai_client(api_key=api_key, base_url=base_url)

    async def list_available_models(
        self,
        provider: Optional[str] = None,
        api_key: Optional[str] = None,
        base_url: Optional[str] = None,
    ) -> Dict[str, Any]:
        prov, client = self._get_chat_client(provider=provider, api_key=api_key, base_url=base_url)
        try:
            res = await client.models.list()
        finally:
            await client.close()
        raw_ids = sorted({m.id for m in (res.data or []) if getattr(m, "id", "")})
        skip_prefixes = ("text-embedding", "whisper", "tts-", "dall-e", "omni-moderation", "text-moderation", "babbage", "davinci", "gpt-image", "sora", "gpt-4o-transcribe", "gpt-4o-mini-transcribe", "gpt-4o-mini-tts", "gpt-audio", "gpt-realtime")
        chat_ids = [mid for mid in raw_ids if not mid.lower().startswith(skip_prefixes)] or raw_ids
        def _rank(mid: str) -> Tuple[int, str]:
            ml = mid.lower()
            if ml in ("deepseek-chat", "deepseek-reasoner"):
                return (0, mid)
            if ml.startswith("chatgpt-"):
                return (1, mid)
            if ml.startswith("gpt-5"):
                return (2, mid)
            if ml.startswith("gpt-4o"):
                return (3, mid)
            if ml.startswith("gpt-4.1"):
                return (4, mid)
            return (9, mid)
        chat_ids.sort(key=_rank)
        return {"ok": True, "provider": prov, "models": chat_ids, "total": len(chat_ids)}

    def _tool_definitions(self) -> List[Dict[str, Any]]:
        return [
            {
                "type": "function",
                "function": {
                    "name": "list_mijia_devices",
                    "description": "查询家里已接入的小米米家设备（灯泡、插排、插座）的当前开关状态、亮度和实时功率",
                    "parameters": {"type": "object", "properties": {}},
                },
            },
            {
                "type": "function",
                "function": {
                    "name": "control_mijia_device",
                    "description": "控制白名单内的小米米家灯泡或智能插排的开关、亮度与色温",
                    "parameters": {
                        "type": "object",
                        "properties": {
                            "device_name": {"type": "string", "description": "设备名称，如 台灯、彩光灯泡、米家智能插座3"},
                            "power": {"type": "boolean", "description": "true 为打开，false 为关闭"},
                            "brightness": {"type": "integer", "description": "可选，灯泡亮度 1-100"},
                            "color_temp": {"type": "integer", "description": "可选，灯泡色温开尔文，如 2700(暖黄) 到 6500(冷白)"},
                        },
                        "required": ["device_name"],
                    },
                },
            },
            {
                "type": "function",
                "function": {
                    "name": "get_lan_status",
                    "description": "读取网关最近一次主机采样，包括主机 CPU、内存、磁盘使用率、温度和 Docker 运行容器数及容器总数。",
                    "parameters": {"type": "object", "properties": {}},
                },
            },
            {
                "type": "function",
                "function": {
                    "name": "get_indoor_climate",
                    "description": "查询墨水屏设备上报的室内实时温度、湿度和电池电量",
                    "parameters": {"type": "object", "properties": {}},
                },
            },
            {
                "type": "function",
                "function": {
                    "name": "add_vocab_word",
                    "description": "将英文单词加入用户的墨水屏背单词生词本",
                    "parameters": {
                        "type": "object",
                        "properties": {
                            "word": {"type": "string"},
                            "phonetic": {"type": "string"},
                            "meaning": {"type": "string"},
                            "example": {"type": "string"},
                            "translation": {"type": "string"},
                        },
                        "required": ["word", "meaning"],
                    },
                },
            },
            {
                "type": "function",
                "function": {
                    "name": "lookup_oxford_dict",
                    "description": "在本地内置牛津中英双解词典中查询英文单词或中文词汇的音标、英英释义与中文翻译",
                    "parameters": {
                        "type": "object",
                        "properties": {"query": {"type": "string", "description": "要查的英文单词或中文词"}},
                        "required": ["query"],
                    },
                },
            },
        ]

    async def _run_tool(self, name: str, args: Dict[str, Any]) -> Tuple[str, str]:
        if name == "list_mijia_devices":
            devs = self.mijia.get_epd_devices() or self.mijia.cache
            summary = [{"name": d["name"], "summary": d["summary"], "allow_voice": d.get("allow_voice_control")} for d in devs[:10]]
            return json.dumps(summary, ensure_ascii=False), "查询米家设备"
        if name == "control_mijia_device":
            res = await self.mijia.control_device(
                args.get("device_name", ""),
                power=args.get("power"),
                brightness=args.get("brightness"),
                color_temp=args.get("color_temp"),
                enforce_whitelist=True,
            )
            receipt = (
                f"{res.get('device', args.get('device_name'))} -> {'开' if args.get('power') else ('关' if args.get('power') is False else '已调')}"
                if res.get("ok")
                else f"拒绝: {res.get('error')}"
            )
            return json.dumps(res, ensure_ascii=False), receipt
        if name == "get_lan_status":
            hosts = self.host_monitor.get_cached()
            slim = [
                {
                    "name": h["name"], "ip": h["ip"], "online": h["online"],
                    "sampled_at_unix": h.get("ts"),
                    "cpu_pct": h.get("cpu_pct"), "temp_c": h.get("temp_c"), "mem_pct": h.get("mem_pct"),
                    "disk_pct": h.get("disk_pct"), "docker_running": h.get("docker_ok"),
                    "docker_total": h.get("docker_total"),
                    "alerts": h.get("alerts"),
                }
                for h in hosts
            ]
            return json.dumps(slim, ensure_ascii=False), "查询局域网主机"
        if name == "get_indoor_climate":
            t = self.store.get_latest_telemetry() or {}
            return json.dumps(t, ensure_ascii=False), "查询室内温湿度"
        if name == "add_vocab_word":
            res = add_vocab_word(
                self.store,
                args.get("word", ""),
                args.get("meaning", ""),
                args.get("phonetic", ""),
                args.get("example", ""),
                args.get("translation", ""),
                source="voice",
            )
            return json.dumps(res, ensure_ascii=False), f"生词本 +1: {res['word']}"
        if name == "lookup_oxford_dict":
            q = str(args.get("query") or "").strip()
            hits = lookup_dictionary(self.store, q, limit=5)
            return json.dumps(hits, ensure_ascii=False), f"牛津查词: {q}"
        return json.dumps({"error": "unknown tool"}), name

    async def tts_to_pcm_and_mp3(self, text: str) -> Tuple[bytes, bytes]:
        ai_cfg = self.store.get_setting("ai") or {}
        engine = ai_cfg.get("tts_engine", "edge-tts")
        spoken = (text or "").strip()[:160]  # Keep spoken reply crisp & fast
        with tempfile.TemporaryDirectory() as td:
            mp3_path = Path(td) / "out.mp3"
            pcm_path = Path(td) / "out.pcm"
            if engine == "openai-tts":
                client = self._get_openai_client()
                try:
                    voice = ai_cfg.get("openai_tts_voice", "alloy")
                    resp = await client.audio.speech.create(model="gpt-4o-mini-tts", voice=voice, input=spoken, response_format="mp3")
                    mp3_path.write_bytes(resp.content)
                finally:
                    await client.close()
            else:
                voice = ai_cfg.get("tts_voice", "zh-CN-XiaoxiaoNeural")
                comm = edge_tts.Communicate(spoken, voice)
                await comm.save(str(mp3_path))
            proc = await asyncio.create_subprocess_exec(
                "ffmpeg", "-y", "-i", str(mp3_path), "-ar", "16000", "-ac", "1", "-f", "s16le", str(pcm_path),
                stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.DEVNULL,
            )
            try:
                await asyncio.wait_for(proc.communicate(), timeout=20.0)
            except asyncio.TimeoutError:
                proc.kill()
                await proc.wait()
                raise RuntimeError("TTS 音频转码超时")
            return pcm_path.read_bytes(), mp3_path.read_bytes()

    async def ask_text(self, user_text: str, need_audio: bool = True, model_override: Optional[str] = None) -> Dict[str, Any]:
        ai_cfg = self.store.get_setting("ai") or {}
        prov, client = self._get_chat_client()
        model = model_override or ai_cfg.get("model", "gpt-4o-mini")
        if prov == "deepseek" and not model_override and model.startswith(("gpt-", "chatgpt-")):
            model = ai_cfg.get("deepseek_model", "deepseek-chat")
        sys_prompt = ai_cfg.get("system_prompt") or "简洁回答，适合墨水屏显示与语音播报。"
        sys_prompt += (
            "\n回答当前主机状态时，以本轮 get_lan_status 的采样为准。"
            "Docker 用运行容器数/容器总数表示，禁止换算成占用率。"
            "主机的 CPU、内存和磁盘百分比需各自标明。没有采样的数据请说明未采集。"
        )
        enable_tools = bool(ai_cfg.get("enable_tools", True))

        # Inject recent multi-turn conversation memory (last 4 turns within 10 minutes)
        now_ts = time.time()
        self._conv_history = [h for h in self._conv_history if now_ts - h[0] <= 600][-4:]
        messages: List[Dict[str, Any]] = [{"role": "system", "content": sys_prompt}]
        for _, prev_u, prev_a in self._conv_history:
            messages.append({"role": "user", "content": prev_u})
            messages.append({"role": "assistant", "content": prev_a})
        messages.append({"role": "user", "content": user_text})
        tool_receipts: List[str] = []
        prompt_tokens, completion_tokens = 0, 0

        try:
            for _ in range(3):
                is_reasoning = model.startswith(("gpt-5", "o1", "o3", "o4"))
                use_tools = enable_tools and not model.startswith("chatgpt-") and model != "deepseek-reasoner"
                kwargs: Dict[str, Any] = {"model": model, "messages": messages}
                if is_reasoning:
                    kwargs["max_completion_tokens"] = 260
                else:
                    kwargs["max_tokens"] = 260
                if use_tools:
                    kwargs["tools"] = self._tool_definitions()
                    kwargs["tool_choice"] = "auto"
                try:
                    resp = await client.chat.completions.create(**kwargs)
                except Exception as exc:
                    err_s = str(exc).lower()
                    if use_tools and ("tool" in err_s or "function" in err_s or "unsupported" in err_s):
                        kwargs.pop("tools", None)
                        kwargs.pop("tool_choice", None)
                        resp = await client.chat.completions.create(**kwargs)
                    elif "max_tokens" in err_s and "max_tokens" in kwargs:
                        kwargs.pop("max_tokens", None)
                        kwargs["max_completion_tokens"] = 260
                        resp = await client.chat.completions.create(**kwargs)
                    else:
                        raise
                if resp.usage:
                    prompt_tokens += int(resp.usage.prompt_tokens or 0)
                    completion_tokens += int(resp.usage.completion_tokens or 0)
                msg = resp.choices[0].message
                if msg.tool_calls:
                    messages.append(msg.model_dump())
                    for tc in msg.tool_calls:
                        try:
                            args = json.loads(tc.function.arguments or "{}")
                        except Exception:
                            args = {}
                        out_json, receipt = await self._run_tool(tc.function.name, args)
                        tool_receipts.append(receipt)
                        messages.append({"role": "tool", "tool_call_id": tc.id, "content": out_json})
                    continue
                reply = (msg.content or "").strip()
                break
            else:
                reply = "已完成操作。"
        finally:
            await client.close()

        # Dynamic rough cost estimate by provider & model tier
        if prov == "deepseek":
            est_cost = (prompt_tokens * 0.27 + completion_tokens * 1.10) / 1_000_000.0
        elif "mini" in model or "nano" in model:
            est_cost = (prompt_tokens * 0.15 + completion_tokens * 0.60) / 1_000_000.0
        else:
            est_cost = (prompt_tokens * 2.50 + completion_tokens * 10.00) / 1_000_000.0
        self.store.log_ai_usage(
            prov, model, prompt_tokens, completion_tokens, est_cost,
            user_text=user_text, assistant_text=reply, tool_actions=tool_receipts,
        )
        if user_text and reply:
            self._conv_history.append((time.time(), user_text, reply))
            self._conv_history = self._conv_history[-4:]

        audio_id = ""
        audio_bytes = 0
        if need_audio and reply:
            pcm, _ = await self.tts_to_pcm_and_mp3(reply)
            audio_id = secrets.token_hex(8)
            self._audio_cache[audio_id] = (time.time(), pcm)
            self._cleanup_cache()
            audio_bytes = len(pcm)

        return {
            "provider": prov,
            "user_text": user_text,
            "reply_text": reply,
            "tool_actions": tool_receipts,
            "audio_id": audio_id,
            "audio_bytes": audio_bytes,
            "sample_rate": 16000,
            "model": model,
        }

    async def _normalize_wav(self, wav_bytes: bytes) -> bytes:
        """Apply gentle highpass + volume normalization so quiet desk mic recordings transcribe cleanly."""
        try:
            with tempfile.TemporaryDirectory() as td:
                src = Path(td) / "in.wav"
                dst = Path(td) / "out.wav"
                src.write_bytes(wav_bytes)
                proc = await asyncio.create_subprocess_exec(
                    "ffmpeg", "-y", "-i", str(src),
                    "-af", "highpass=f=80,dynaudnorm=f=150:g=15",
                    "-ar", "16000", "-ac", "1", "-c:a", "pcm_s16le", str(dst),
                    stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.DEVNULL,
                )
                try:
                    await asyncio.wait_for(proc.communicate(), timeout=15.0)
                except asyncio.TimeoutError:
                    proc.kill()
                    await proc.wait()
                    return wav_bytes
                if dst.exists() and dst.stat().st_size > 100:
                    return dst.read_bytes()
        except Exception:
            pass
        return wav_bytes

    def _stt_free_google_sync(self, wav_bytes: bytes) -> str:
        import speech_recognition as sr
        rec = sr.Recognizer()
        with sr.AudioFile(io.BytesIO(wav_bytes)) as src:
            audio = rec.record(src)
        try:
            return (rec.recognize_google(audio, language="zh-CN") or "").strip()
        except sr.UnknownValueError:
            return ""

    async def ask_wav(self, wav_bytes: bytes, model_override: Optional[str] = None) -> Dict[str, Any]:
        ai_cfg = self.store.get_setting("ai") or {}
        stt_model = (ai_cfg.get("stt_model") or "free-google").strip()
        clean_wav = await self._normalize_wav(wav_bytes)
        user_text = ""

        if stt_model == "free-google":
            user_text = await asyncio.to_thread(self._stt_free_google_sync, clean_wav)
        else:
            try:
                client = self._get_openai_client()
                try:
                    bio = io.BytesIO(clean_wav)
                    bio.name = "audio.wav"
                    tr = await client.audio.transcriptions.create(model=stt_model, file=bio, language="zh")
                    user_text = (getattr(tr, "text", "") or "").strip()
                finally:
                    await client.close()
            except Exception:
                # Auto-fallback to free keyless Google STT if proxy (e.g. 8317) doesn't support /audio/transcriptions
                user_text = await asyncio.to_thread(self._stt_free_google_sync, clean_wav)

        if not user_text:
            return {"user_text": "", "reply_text": "没有听清，请靠近麦克风重试。", "tool_actions": [], "audio_id": "", "audio_bytes": 0}
        return await self.ask_text(user_text, need_audio=True, model_override=model_override)
