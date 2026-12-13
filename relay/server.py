"""WebSocket relay bridging Node B audio/JPEG/events to any pluggable AI provider."""

from __future__ import annotations

import asyncio
import json
import logging
import os
from collections.abc import Awaitable, Callable
from pathlib import Path
from typing import Any

from dotenv import load_dotenv
import websockets
from websockets.asyncio.server import ServerConnection, serve

from music import ALLOWED_COOKIE_BROWSERS, ALLOWED_MUSIC_SERVICES, MusicController
from music_auth import MusicAuthManager
from wake_word import WakeWordGate
from providers import (
    AIProvider,
    AudioChunkEvent,
    TextReplyEvent,
    ToolCallEvent,
    create_provider_session,
    resolve_provider_name,
)
from tools import (
    ALLOWED_MOODS,
    DRIVE_MS_MIN,
    DRIVE_MS_MAX,
    EMOTE_MS_MAX,
    EMOTE_MS_MIN,
    HEAD_MAX,
    HEAD_MIN,
    LIFT_MAX,
    LIFT_MIN,
    SPEED_MAX,
    SPEED_MIN,
    normalize_hex_color,
    translate_tool_call,
)
from web_ui import start_web_dashboard

load_dotenv()

logger = logging.getLogger("grace.relay")

FRAME_PCM = 0x01
FRAME_JPEG = 0x02

# Backwards-compatible aliases
LiveAudioChunk = AudioChunkEvent
LiveToolCall = ToolCallEvent
LiveSessionAdapter = AIProvider


def _is_key_set(env_name: str) -> bool:
    val = os.getenv(env_name, "").strip()
    return bool(val) and val != "your_api_key_here"


def _write_env_updates(env_path: Path, updates: dict[str, str]) -> None:
    existing_lines: list[str] = []
    if env_path.exists():
        existing_lines = env_path.read_text(encoding="utf-8").splitlines()

    remaining = dict(updates)
    new_lines: list[str] = []
    for line in existing_lines:
        stripped = line.strip()
        if stripped and not stripped.startswith("#") and "=" in stripped:
            k = stripped.split("=", 1)[0].strip()
            if k in remaining:
                new_lines.append(f"{k}={remaining.pop(k)}")
                continue
        new_lines.append(line)

    for k, v in remaining.items():
        new_lines.append(f"{k}={v}")

    env_path.parent.mkdir(parents=True, exist_ok=True)
    env_path.write_text("\n".join(new_lines) + "\n", encoding="utf-8")


async def fallback_local_llm(context: dict[str, Any]) -> list[dict[str, Any]]:
    """Stub hook invoked when the configured AI provider is offline or unreachable."""
    logger.warning(
        "AI provider unavailable; fallback_local_llm triggered for %s",
        context.get("ev", context.get("type")),
    )
    ev = context.get("ev")
    if ev == "PETTED":
        return [{"t": "cmd", "seq": context.get("seq", 0), "op": "emote", "val": "happy", "ms": 2000}]
    if ev in ("CLIFF", "PICKED_UP"):
        return [{"t": "cmd", "seq": context.get("seq", 0), "op": "emote", "val": "startled", "ms": 1500}]
    return []


class RelayServer:
    """Async WebSocket server bridging Node B to any AIProvider + Web Dashboard."""

    def __init__(
        self,
        session_factory: Callable[[], Any] | None = None,
        fallback_handler: Callable[[dict[str, Any]], Awaitable[list[dict[str, Any]]]] | None = None,
        provider_name: str | None = None,
        music_factory: Callable[[Callable[[bytes], Awaitable[None]]], MusicController] | None = None,
        env_path: Path | None = None,
        music_auth: MusicAuthManager | None = None,
        wake_word: WakeWordGate | None = None,
    ) -> None:
        self._provider_name = provider_name
        self._session_factory = session_factory or (lambda: create_provider_session(self._provider_name))
        self._fallback_handler = fallback_handler or fallback_local_llm
        self._music_factory = music_factory or (lambda send_pcm: MusicController(on_pcm_chunk=send_pcm))
        self._env_path = env_path or (Path(__file__).resolve().parent / ".env")
        self.music_auth = music_auth or MusicAuthManager(data_dir=self._env_path.parent)
        self.wake_word = wake_word or WakeWordGate.from_env()
        self._seq = 0

        self.active_websocket: ServerConnection | None = None
        self.active_music: MusicController | None = None
        self.last_stat: dict[str, Any] | None = None
        self.last_perf: dict[str, Any] = {}
        self.perf_history: list[dict[str, Any]] = []
        self.recent_events: list[dict[str, Any]] = []
        self.current_mood: str = "neutral"
        self.current_eye_color: str = "#00E5FF"

    def next_seq(self) -> int:
        self._seq += 1
        return self._seq

    def get_status(self) -> dict[str, Any]:
        music_out = self.active_music.output_mode if self.active_music else os.getenv("MUSIC_DEFAULT_OUTPUT", "robot")
        music_vol = self.active_music.volume if self.active_music else 70
        music_svc = self.active_music.preferred_service if self.active_music else os.getenv("MUSIC_PREFERRED_SERVICE", "auto").strip().lower()
        music_browser = self.active_music.cookies_browser if self.active_music else os.getenv("YTDLP_COOKIES_BROWSER", "").strip().lower()
        return {
            "connected": self.active_websocket is not None,
            "provider": resolve_provider_name(self._provider_name),
            "last_stat": self.last_stat,
            "perf": self.last_perf,
            "perf_history": list(self.perf_history),
            "recent_events": list(self.recent_events),
            "current_mood": self.current_mood,
            "current_eye_color": self.current_eye_color,
            "music_output": music_out,
            "music_volume": music_vol,
            "music_service": music_svc,
            "music_cookies_browser": music_browser,
            "music_auth": self.music_auth.get_status(),
            "wake_word": self.wake_word.get_status(),
        }

    def get_masked_config(self) -> dict[str, Any]:
        any_key = any(_is_key_set(k) for k in ("GEMINI_API_KEY", "OPENAI_API_KEY", "ANTHROPIC_API_KEY", "AI_API_KEY"))
        setup_flag = os.getenv("SETUP_COMPLETE", "").strip().lower() == "true"
        setup_complete = setup_flag or any_key or resolve_provider_name(self._provider_name) == "offline"
        return {
            "setup_complete": setup_complete,
            "ai_provider": resolve_provider_name(self._provider_name),
            "ai_base_url": os.getenv("AI_BASE_URL", ""),
            "ai_model": os.getenv("AI_MODEL") or os.getenv("GEMINI_LIVE_MODEL") or os.getenv("OPENAI_REALTIME_MODEL") or os.getenv("ANTHROPIC_MODEL") or "",
            "music_default_output": os.getenv("MUSIC_DEFAULT_OUTPUT", "robot"),
            "music_service": os.getenv("MUSIC_PREFERRED_SERVICE", "auto").strip().lower(),
            "music_cookies_browser": os.getenv("YTDLP_COOKIES_BROWSER", "").strip().lower(),
            "music_cookies_file_set": bool(os.getenv("YTDLP_COOKIES_FILE", "").strip()),
            "gemini_key_set": _is_key_set("GEMINI_API_KEY"),
            "openai_key_set": _is_key_set("OPENAI_API_KEY"),
            "anthropic_key_set": _is_key_set("ANTHROPIC_API_KEY"),
            "ai_key_set": _is_key_set("AI_API_KEY"),
            "music_auth": self.music_auth.get_status(),
            "wake_word_enabled": self.wake_word.enabled,
            "wake_word_phrase": self.wake_word.phrase,
            "wake_word": self.wake_word.get_status(),
        }

    def persist_music_oauth_client(self, service: str, client_id: str, client_secret: str) -> None:
        updates: dict[str, str] = {}
        cid = client_id.strip()
        csec = client_secret.strip()
        if service == "ytmusic":
            if cid:
                updates["YTMUSIC_CLIENT_ID"] = cid
            if csec:
                updates["YTMUSIC_CLIENT_SECRET"] = csec
        elif service == "spotify":
            if cid:
                updates["SPOTIFY_CLIENT_ID"] = cid
            if csec:
                updates["SPOTIFY_CLIENT_SECRET"] = csec
        for k, v in updates.items():
            os.environ[k] = v
        if updates:
            _write_env_updates(self._env_path, updates)

    def update_config(self, updates: dict[str, Any]) -> dict[str, Any]:
        env_updates: dict[str, str] = {}
        provider = str(updates.get("ai_provider", "")).strip().lower()
        if provider:
            env_updates["AI_PROVIDER"] = provider

        if "ai_base_url" in updates:
            env_updates["AI_BASE_URL"] = str(updates["ai_base_url"]).strip()

        if "ai_model" in updates and str(updates["ai_model"]).strip():
            model = str(updates["ai_model"]).strip()
            env_updates["AI_MODEL"] = model
            active_prov = provider or resolve_provider_name(self._provider_name)
            if active_prov == "gemini_live":
                env_updates["GEMINI_LIVE_MODEL"] = model
            elif active_prov == "openai_realtime":
                env_updates["OPENAI_REALTIME_MODEL"] = model
            elif active_prov == "anthropic":
                env_updates["ANTHROPIC_MODEL"] = model

        if "music_default_output" in updates and updates["music_default_output"] in ("robot", "pc"):
            out_mode = str(updates["music_default_output"])
            env_updates["MUSIC_DEFAULT_OUTPUT"] = out_mode
            if self.active_music is not None:
                self.active_music.output_mode = out_mode

        if "music_service" in updates:
            svc = str(updates["music_service"]).strip().lower()
            if svc in ALLOWED_MUSIC_SERVICES:
                env_updates["MUSIC_PREFERRED_SERVICE"] = svc
                if self.active_music is not None:
                    self.active_music.preferred_service = svc

        if "music_cookies_browser" in updates:
            browser = str(updates["music_cookies_browser"]).strip().lower()
            if browser in ALLOWED_COOKIE_BROWSERS:
                env_updates["YTDLP_COOKIES_BROWSER"] = browser
                if self.active_music is not None:
                    self.active_music.cookies_browser = browser

        if "music_cookies_file" in updates:
            cfile = str(updates["music_cookies_file"]).strip()
            env_updates["YTDLP_COOKIES_FILE"] = cfile
            if self.active_music is not None:
                self.active_music.cookies_file = cfile

        if "setup_complete" in updates:
            if updates["setup_complete"] is True or str(updates["setup_complete"]).strip().lower() == "true":
                env_updates["SETUP_COMPLETE"] = "true"
            elif updates["setup_complete"] is False or str(updates["setup_complete"]).strip().lower() == "false":
                env_updates["SETUP_COMPLETE"] = "false"

        if "wake_word_enabled" in updates:
            ww_on = updates["wake_word_enabled"] is True or str(updates["wake_word_enabled"]).strip().lower() in ("1", "true", "yes", "on")
            self.wake_word.enabled = ww_on
            env_updates["WAKE_WORD_ENABLED"] = "true" if ww_on else "false"

        if "wake_word_phrase" in updates and str(updates["wake_word_phrase"]).strip():
            phrase = str(updates["wake_word_phrase"]).strip()[:48]
            self.wake_word.phrase = phrase
            env_updates["WAKE_WORD_PHRASE"] = phrase

        api_key = str(updates.get("api_key", "")).strip()
        if api_key:
            active_prov = provider or resolve_provider_name(self._provider_name)
            env_updates["AI_API_KEY"] = api_key
            if active_prov == "gemini_live":
                env_updates["GEMINI_API_KEY"] = api_key
            elif active_prov in ("openai_realtime", "openai_compat"):
                env_updates["OPENAI_API_KEY"] = api_key
            elif active_prov == "anthropic":
                env_updates["ANTHROPIC_API_KEY"] = api_key

        for k, v in env_updates.items():
            os.environ[k] = v

        if env_updates:
            _write_env_updates(self._env_path, env_updates)

        return self.get_masked_config()

    async def dispatch_command(self, body: dict[str, Any]) -> dict[str, Any]:
        op = str(body.get("op", "")).strip().lower()
        cmd: dict[str, Any]

        if op == "emote":
            val = str(body.get("val", "neutral")).lower()
            if val not in ALLOWED_MOODS:
                raise ValueError(f"Unsupported mood: {val}")
            cmd = {"t": "cmd", "seq": self.next_seq(), "op": "emote", "val": val}
            if body.get("ms") is not None:
                cmd["ms"] = max(EMOTE_MS_MIN, min(EMOTE_MS_MAX, int(body["ms"])))
            if body.get("color"):
                hex_c = normalize_hex_color(str(body["color"]))
                cmd["color"] = hex_c
                self.current_eye_color = hex_c
            self.current_mood = val
        elif op == "color":
            hex_c = normalize_hex_color(str(body.get("hex", "")))
            cmd = {"t": "cmd", "seq": self.next_seq(), "op": "color", "hex": hex_c}
            self.current_eye_color = hex_c
        elif op == "drive":
            cmd = {
                "t": "cmd",
                "seq": self.next_seq(),
                "op": "drive",
                "l": max(SPEED_MIN, min(SPEED_MAX, int(body.get("l", 0)))),
                "r": max(SPEED_MIN, min(SPEED_MAX, int(body.get("r", 0)))),
                "ms": max(DRIVE_MS_MIN, min(DRIVE_MS_MAX, int(body.get("ms", 200)))),
            }
        elif op == "head":
            cmd = {
                "t": "cmd",
                "seq": self.next_seq(),
                "op": "head",
                "deg": max(HEAD_MIN, min(HEAD_MAX, int(body.get("deg", 0)))),
            }
        elif op == "lift":
            cmd = {
                "t": "cmd",
                "seq": self.next_seq(),
                "op": "lift",
                "deg": max(LIFT_MIN, min(LIFT_MAX, int(body.get("deg", 0)))),
            }
        elif op == "stop":
            cmd = {"t": "cmd", "seq": self.next_seq(), "op": "stop"}
        elif op == "say":
            text = " ".join(str(body.get("text", "")).splitlines()).strip()[:220]
            if not text:
                raise ValueError("Text cannot be empty")
            cmd = {"t": "cmd", "seq": self.next_seq(), "op": "say", "text": text}
            if body.get("ms") is not None:
                cmd["ms"] = max(1000, min(30000, int(body["ms"])))
        else:
            raise ValueError(f"Unsupported command op: {op}")

        delivered = False
        if self.active_websocket is not None:
            try:
                await self.active_websocket.send(json.dumps(cmd))
                delivered = True
            except websockets.ConnectionClosed:
                self.active_websocket = None

        return {"status": "ok", "delivered": delivered, "cmd": cmd}

    async def trigger_wake(self) -> dict[str, Any]:
        self.wake_word.wake_now()
        self._record_incoming_json({"t": "evt", "ev": "WAKE_WORD", "phrase": self.wake_word.phrase})
        self.current_mood = "listening"
        delivered = False
        if self.active_websocket is not None:
            try:
                await self.active_websocket.send(
                    json.dumps({"t": "cmd", "seq": self.next_seq(), "op": "emote", "val": "listening", "ms": 3000})
                )
                await self.active_websocket.send(
                    json.dumps({"t": "cmd", "seq": self.next_seq(), "op": "say", "text": "Listening...", "ms": 2500})
                )
                delivered = True
            except websockets.ConnectionClosed:
                self.active_websocket = None
        return {"ok": True, "delivered": delivered, "wake_word": self.wake_word.get_status()}

    async def dispatch_music(self, args: dict[str, Any]) -> dict[str, Any]:
        music = self.active_music
        temp_music = False
        if music is None:
            async def _noop(_pcm: bytes) -> None:
                return
            music = self._music_factory(_noop)
            self.active_music = music
            temp_music = True

        result, cmds = await music.handle_tool_call(args, self.next_seq)
        if self.active_websocket is not None:
            for cmd in cmds:
                try:
                    await self.active_websocket.send(json.dumps(cmd))
                except websockets.ConnectionClosed:
                    self.active_websocket = None
                    break
        if temp_music and self.active_websocket is None:
            await music.stop_robot_stream()
        return result

    def _record_incoming_json(self, data: dict[str, Any]) -> None:
        t = data.get("t")
        if t == "stat":
            self.last_stat = data
        elif t == "perf":
            self.last_perf = data
            htot = max(1, int(data.get("heap_total", 1) or 1))
            hused = int(data.get("heap_used", 0) or 0)
            self.perf_history.append({
                "cpu": int(data.get("cpu_pct", 0) or 0),
                "ram": round((hused / htot) * 100),
                "temp": float(data.get("temp_c", 0) or 0),
            })
            if len(self.perf_history) > 30:
                self.perf_history = self.perf_history[-30:]
        elif t == "evt":
            self.recent_events.append(data)
            if len(self.recent_events) > 20:
                self.recent_events = self.recent_events[-20:]

    async def handle_client(self, websocket: ServerConnection) -> None:
        logger.info(
            "Node B connected from %s (provider=%s)",
            websocket.remote_address,
            resolve_provider_name(self._provider_name),
        )
        self.active_websocket = websocket
        try:
            async with self._session_factory() as ai_session:
                await self._bridge_session(websocket, ai_session)
        except Exception as exc:
            logger.warning("AI provider unavailable (%s); entering fallback mode", exc)
            await self._fallback_loop(websocket)
        finally:
            if self.active_websocket is websocket:
                self.active_websocket = None
            self.active_music = None

    async def _bridge_session(
        self,
        websocket: ServerConnection,
        ai_session: AIProvider,
    ) -> None:
        async def send_pcm_frame(pcm_24k: bytes) -> None:
            await websocket.send(bytes([FRAME_PCM]) + pcm_24k)

        music = self._music_factory(send_pcm_frame)
        self.active_music = music

        async def uplink_loop() -> None:
            async for message in websocket:
                if isinstance(message, bytes):
                    if len(message) < 2:
                        continue
                    frame_type = message[0]
                    payload = message[1:]
                    if frame_type == FRAME_PCM:
                        should_forward, just_woke = self.wake_word.process_pcm(payload)
                        if just_woke:
                            self._record_incoming_json({"t": "evt", "ev": "WAKE_WORD", "phrase": self.wake_word.phrase})
                            self.current_mood = "listening"
                            await websocket.send(
                                json.dumps({"t": "cmd", "seq": self.next_seq(), "op": "emote", "val": "listening", "ms": 3000})
                            )
                            await websocket.send(
                                json.dumps({"t": "cmd", "seq": self.next_seq(), "op": "say", "text": "Listening...", "ms": 2500})
                            )
                        if should_forward:
                            await ai_session.send_audio(payload)
                    elif frame_type == FRAME_JPEG:
                        await ai_session.send_jpeg(payload)
                elif isinstance(message, str):
                    try:
                        data = json.loads(message)
                    except json.JSONDecodeError:
                        continue
                    self._record_incoming_json(data)
                    if data.get("t") == "evt":
                        await ai_session.send_event_context(data)

        async def downlink_loop() -> None:
            async for event in ai_session.receive_events():
                if isinstance(event, AudioChunkEvent):
                    music.notify_ai_speaking()
                    await send_pcm_frame(event.data)
                elif isinstance(event, ToolCallEvent):
                    if event.name == "control_music":
                        result, cmds = await music.handle_tool_call(event.args, self.next_seq)
                        for cmd in cmds:
                            await websocket.send(json.dumps(cmd))
                        await ai_session.send_tool_response(event.call_id, event.name, result)
                        continue
                    try:
                        cmds = translate_tool_call(event.name, event.args, self.next_seq)
                        for cmd in cmds:
                            if cmd.get("op") == "emote":
                                self.current_mood = cmd["val"]
                                if "color" in cmd:
                                    self.current_eye_color = cmd["color"]
                            elif cmd.get("op") == "color":
                                self.current_eye_color = cmd["hex"]
                            await websocket.send(json.dumps(cmd))
                        await ai_session.send_tool_response(
                            event.call_id, event.name, {"status": "ok", "dispatched": len(cmds)}
                        )
                    except ValueError as err:
                        await ai_session.send_tool_response(
                            event.call_id, event.name, {"status": "error", "error": str(err)}
                        )
                elif isinstance(event, TextReplyEvent):
                    logger.info("AI text reply: %s", event.text)
                    caption = " ".join(event.text.splitlines()).strip()[:220]
                    if caption:
                        await websocket.send(
                            json.dumps({"t": "cmd", "seq": self.next_seq(), "op": "say", "text": caption})
                        )

        up_task = asyncio.create_task(uplink_loop())
        down_task = asyncio.create_task(downlink_loop())
        try:
            done, pending = await asyncio.wait(
                {up_task, down_task},
                return_when=asyncio.FIRST_COMPLETED,
            )
            for task in pending:
                task.cancel()
                try:
                    await task
                except asyncio.CancelledError:
                    pass
            for task in done:
                exc = task.exception()
                if exc is not None and not isinstance(exc, websockets.ConnectionClosed):
                    raise exc
        finally:
            await music.stop()

    async def _fallback_loop(self, websocket: ServerConnection) -> None:
        await self._fallback_handler({"type": "session_unavailable", "seq": self.next_seq()})
        try:
            async for message in websocket:
                if isinstance(message, str):
                    try:
                        data = json.loads(message)
                    except json.JSONDecodeError:
                        continue
                    self._record_incoming_json(data)
                    if data.get("t") == "evt":
                        data["seq"] = self.next_seq()
                        cmds = await self._fallback_handler(data)
                        for cmd in cmds:
                            await websocket.send(json.dumps(cmd))
        except websockets.ConnectionClosed:
            pass


async def run_server(host: str = "0.0.0.0", port: int = 8765, web_port: int = 8080) -> None:
    relay = RelayServer()
    web_srv = await start_web_dashboard(relay, host, web_port)
    async with web_srv, serve(relay.handle_client, host, port):
        logger.info("Grace WebSocket relay on ws://%s:%d", host, port)
        logger.info("Grace Companion Dashboard on http://%s:%d", host, web_port)
        await asyncio.Future()


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    host = os.getenv("RELAY_HOST", "0.0.0.0")
    port = int(os.getenv("RELAY_PORT", "8765"))
    web_port = int(os.getenv("RELAY_WEB_PORT", "8080"))
    asyncio.run(run_server(host, port, web_port))
