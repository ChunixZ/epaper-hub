import logging
from typing import Any, Dict, Optional

from fastapi import APIRouter, Depends, HTTPException, Request
from fastapi.responses import Response

from backend.runtime import store, verify_admin, verify_device, voice_svc

router = APIRouter()
logger = logging.getLogger(__name__)
MAX_WAV_BYTES = 8 * 1024 * 1024


@router.post("/api/v1/voice/ask", dependencies=[Depends(verify_device)])
async def device_voice_ask(request: Request, model: Optional[str] = None):
    cl = request.headers.get("content-length")
    if cl and cl.isdigit() and int(cl) > MAX_WAV_BYTES:
        raise HTTPException(status_code=413, detail="Audio payload too large")
    chunks = bytearray()
    async for chunk in request.stream():
        chunks.extend(chunk)
        if len(chunks) > MAX_WAV_BYTES:
            raise HTTPException(status_code=413, detail="Audio payload too large")
    wav_bytes = bytes(chunks)
    if len(wav_bytes) < 64:
        raise HTTPException(status_code=400, detail="Audio payload too small")
    try:
        return await voice_svc.ask_wav(wav_bytes, model_override=model)
    except Exception:
        logger.exception("voice/ask failed")
        raise HTTPException(status_code=500, detail="Voice request failed")


@router.get("/api/v1/voice/audio/{audio_id}", dependencies=[Depends(verify_device)])
async def device_voice_audio(audio_id: str):
    pcm = voice_svc.get_audio_pcm(audio_id)
    if not pcm:
        raise HTTPException(status_code=404, detail="Audio expired or not found")
    return Response(content=pcm, media_type="application/octet-stream")


@router.post("/api/admin/ai/models", dependencies=[Depends(verify_admin)])
async def admin_list_ai_models(body: Dict[str, Any]):
    try:
        return await voice_svc.list_available_models(
            provider=body.get("provider"),
            api_key=body.get("api_key"),
            base_url=body.get("base_url"),
        )
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc))
    except Exception:
        logger.exception("admin/ai/models failed")
        raise HTTPException(status_code=400, detail="Failed to fetch models")


@router.post("/api/admin/ai/test", dependencies=[Depends(verify_admin)])
async def admin_ai_test(body: Dict[str, Any]):
    text = (body.get("text") or "你好，介绍一下你自己").strip()
    try:
        return await voice_svc.ask_text(text, need_audio=bool(body.get("need_audio", False)))
    except Exception:
        logger.exception("admin/ai/test failed")
        raise HTTPException(status_code=500, detail="AI request failed")


@router.post("/api/admin/tts/preview", dependencies=[Depends(verify_admin)])
async def admin_tts_preview(body: Dict[str, Any]):
    text = (body.get("text") or "你好，我是桌面墨水屏语音助手。").strip()
    _, mp3 = await voice_svc.tts_to_pcm_and_mp3(text)
    return Response(content=mp3, media_type="audio/mpeg")


# --- Weather City Search ---


@router.get("/api/admin/voice/history", dependencies=[Depends(verify_admin)])
async def admin_voice_history(limit: int = 20):
    return {"items": store.get_voice_history(limit=limit)}


@router.post("/api/admin/voice/ask_text", dependencies=[Depends(verify_admin)])
async def admin_voice_ask_text(body: Dict[str, Any]):
    text = str(body.get("text") or "").strip()
    if not text:
        raise HTTPException(status_code=400, detail="Empty prompt")
    model_ov = str(body.get("model") or "").strip() or None
    try:
        res = await voice_svc.ask_text(text, need_audio=False, model_override=model_ov)
        res["assistant_text"] = res.get("reply_text", "")
        return res
    except Exception:
        logger.exception("admin/voice/ask_text failed")
        raise HTTPException(status_code=500, detail="AI request failed")


@router.post("/api/admin/voice/reset", dependencies=[Depends(verify_admin)])
async def admin_voice_reset():
    voice_svc._conv_history.clear()
    return {"ok": True}


@router.get("/api/admin/ai/overview", dependencies=[Depends(verify_admin)])
async def admin_ai_overview(days: int = 7):
    ai_cfg = store.get_setting("ai") or {}
    prov = str(ai_cfg.get("provider") or "openai")
    mdl = str(ai_cfg.get("deepseek_model") if prov == "deepseek" else ai_cfg.get("model") or "gpt-4o-mini")
    summary = store.get_ai_usage_summary()
    analytics = store.get_ai_usage_analytics(days=days)
    return {
        "provider": prov,
        "model": mdl,
        "today_calls": summary.get("today_calls", 0),
        "today_tokens": summary.get("today_tokens", 0),
        "today_usd": summary.get("today_usd", 0.0),
        "month_calls": summary.get("month_calls", 0),
        "month_tokens": summary.get("month_tokens", 0),
        "month_usd": summary.get("month_usd", 0.0),
        "daily": analytics.get("daily", []),
        "models": analytics.get("models", []),
    }


@router.put("/api/admin/ai/model", dependencies=[Depends(verify_admin)])
async def admin_ai_set_model(body: Dict[str, Any]):
    mdl = str(body.get("model") or "").strip()
    if not mdl:
        raise HTTPException(status_code=400, detail="Model name required")
    ai_cfg = store.get_setting("ai") or {}
    prov = str(ai_cfg.get("provider") or "openai")
    if prov == "deepseek":
        ai_cfg["deepseek_model"] = mdl
    else:
        ai_cfg["model"] = mdl
    store.set_setting("ai", ai_cfg)
    return {"ok": True, "provider": prov, "model": mdl}
