"""WebSocket relay bridging Node B audio/JPEG/events to any pluggable AI provider."""

from __future__ import annotations

import asyncio
import json
import logging
import os
import socket
import urllib.parse
from collections.abc import Awaitable, Callable
from pathlib import Path
from typing import Any

from dotenv import load_dotenv
import websockets
from websockets.asyncio.server import ServerConnection, serve

from music import ALLOWED_COOKIE_BROWSERS, ALLOWED_MUSIC_SERVICES, ROBOT_STREAM_SOURCES, MusicController
from music_auth import MusicAuthManager
from wake_word import WakeWordGate
from providers import (
    AIProvider,
    AudioChunkEvent,
    PROVIDER_REGISTRY,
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
    GRACE_DEVICE_TOOLS,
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


def _sanitize_env_value(val: str) -> str:
    return val.replace("\r", "").replace("\n", "").replace("\0", "").strip()


def _opt_str(d: dict[str, Any], key: str, default: str = "") -> str:
    val = d.get(key)
    return default if val is None else str(val)


def _write_env_updates(env_path: Path, updates: dict[str, str]) -> None:
    existing_lines: list[str] = []
    if env_path.exists():
        existing_lines = env_path.read_text(encoding="utf-8").splitlines()

    remaining = {
        _sanitize_env_value(str(k)): _sanitize_env_value(str(v))
        for k, v in updates.items()
        if _sanitize_env_value(str(k))
    }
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


def detect_lan_ip() -> str:
    """Return this PC's primary LAN IPv4 address, falling back to 127.0.0.1."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.connect(("8.8.8.8", 80))
        ip = sock.getsockname()[0]
        return ip or "127.0.0.1"
    except OSError:
        return "127.0.0.1"
    finally:
        sock.close()


def _normalize_grace_host(raw: str) -> str:
    h = raw.strip()
    if any(ch.isspace() or ord(ch) < 0x20 for ch in h):
        return ""
    if "://" in h:
        parsed = urllib.parse.urlparse(h)
        h = (parsed.hostname or "").strip()
    else:
        h = h.split("/", 1)[0].strip()
        if h.startswith("["):
            end = h.find("]")
            h = h[1:end] if end > 1 else ""
        elif h.count(":") == 1:
            h = h.split(":", 1)[0].strip()
    if not h or len(h) > 253 or any(ch.isspace() or ord(ch) < 0x20 for ch in h):
        return ""
    return h


async def _default_grace_http(
    host: str,
    method: str,
    path: str,
    payload: dict[str, Any] | None = None,
    timeout: float = 1.5,
    port: int = 80,
) -> dict[str, Any] | None:
    """Send a direct HTTP/1.1 JSON request to Grace without proxy interference."""
    host = _normalize_grace_host(host)
    if not host:
        return None
    body_bytes = json.dumps(payload).encode("utf-8") if payload is not None else b""
    headers = [
        f"{method} {path} HTTP/1.0",
        f"Host: {host}",
        "Connection: close",
    ]
    if payload is not None:
        headers.append("Content-Type: application/json")
        headers.append(f"Content-Length: {len(body_bytes)}")
    raw_req = ("\r\n".join(headers) + "\r\n\r\n").encode("ascii") + body_bytes

    writer: asyncio.StreamWriter | None = None

    async def _exchange() -> bytes:
        nonlocal reader, writer
        reader, writer = await asyncio.open_connection(host, port)
        writer.write(raw_req)
        await writer.drain()
        raw_head = await reader.readuntil(b"\r\n\r\n")
        head_lines = raw_head.decode("ascii", errors="replace").split("\r\n")
        if not head_lines or not head_lines[0]:
            return b""
        status_code = int(head_lines[0].split(" ")[1])
        if status_code >= 400:
            return b""
        content_length: int | None = None
        for line in head_lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                if k.strip().lower() == "content-length":
                    content_length = max(0, min(65536, int(v.strip())))
        if content_length is not None:
            return await reader.readexactly(content_length)
        chunks: list[bytes] = []
        total = 0
        while total <= 65536:
            chunk = await reader.read(4096)
            if not chunk:
                break
            total += len(chunk)
            if total > 65536:
                return b""
            chunks.append(chunk)
        return b"".join(chunks)

    reader: asyncio.StreamReader | None = None
    try:
        resp_body = await asyncio.wait_for(_exchange(), timeout=timeout)
        if not resp_body:
            return None
    except Exception:
        return None
    finally:
        if writer is not None:
            writer.close()
            try:
                await writer.wait_closed()
            except Exception:
                pass

    try:
        data = json.loads(resp_body.decode("utf-8", errors="replace"))
        return data if isinstance(data, dict) else None
    except json.JSONDecodeError:
        return None


GraceHttpFn = Callable[[str, str, str, dict[str, Any] | None, float], Awaitable[dict[str, Any] | None]]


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
        grace_http_fn: GraceHttpFn | None = None,
        ws_port: int = 8765,
    ) -> None:
        self._provider_name = provider_name
        self._session_factory = session_factory or (lambda: create_provider_session(self._provider_name))
        self._fallback_handler = fallback_handler or fallback_local_llm
        self._music_factory = music_factory or (lambda send_pcm: MusicController(on_pcm_chunk=send_pcm))
        self._env_path = env_path or (Path(__file__).resolve().parent / ".env")
        self.music_auth = music_auth or MusicAuthManager(data_dir=self._env_path.parent)
        self.wake_word = wake_word or WakeWordGate.from_env()
        self._grace_http = grace_http_fn or _default_grace_http
        self._ws_port = int(ws_port)
        self._seq = 0

        self.active_websocket: ServerConnection | None = None
        self.active_music: MusicController | None = None
        self._discover_lock = asyncio.Lock()
        self.grace_ip: str = _normalize_grace_host(os.getenv("GRACE_IP", ""))
        self.grace_http_online: bool = False
        self.last_stat: dict[str, Any] | None = None
        self.last_ota: dict[str, Any] | None = None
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
        ws_ok = self.active_websocket is not None
        conn_mode = "websocket" if ws_ok else ("http" if self.grace_http_online else "offline")
        return {
            "connected": ws_ok or self.grace_http_online,
            "connection_mode": conn_mode,
            "pc_ip": detect_lan_ip(),
            "grace_ip": self.grace_ip,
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
        active_prov = resolve_provider_name(self._provider_name)
        setup_complete = setup_flag or any_key or active_prov == "offline"
        prov_model = ""
        if active_prov == "gemini_live":
            prov_model = os.getenv("GEMINI_LIVE_MODEL", "")
        elif active_prov == "openai_realtime":
            prov_model = os.getenv("OPENAI_REALTIME_MODEL", "")
        elif active_prov == "anthropic":
            prov_model = os.getenv("ANTHROPIC_MODEL", "")
        return {
            "setup_complete": setup_complete,
            "ai_provider": active_prov,
            "ai_base_url": os.getenv("AI_BASE_URL", ""),
            "ai_model": (os.getenv("AI_MODEL") or prov_model or "").strip(),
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
        cid = _sanitize_env_value(client_id)
        csec = _sanitize_env_value(client_secret)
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
        provider = _sanitize_env_value(_opt_str(updates, "ai_provider")).lower()
        prev_provider = resolve_provider_name(self._provider_name)
        if provider:
            allowed_providers = set(PROVIDER_REGISTRY) | {"offline"}
            if provider not in allowed_providers:
                raise ValueError(f"Unsupported ai_provider: {provider!r}")
            env_updates["AI_PROVIDER"] = provider

        base_url_changed = False
        if "ai_base_url" in updates:
            burl = _sanitize_env_value(_opt_str(updates, "ai_base_url"))
            if burl:
                parsed_burl = urllib.parse.urlparse(burl)
                if parsed_burl.scheme.lower() not in ("http", "https") or not parsed_burl.netloc:
                    raise ValueError(f"Invalid ai_base_url: {burl!r}")
            prev_burl = os.getenv("AI_BASE_URL", "").strip()
            if burl != prev_burl:
                base_url_changed = True
            env_updates["AI_BASE_URL"] = burl

        model_val = _sanitize_env_value(_opt_str(updates, "ai_model")) if "ai_model" in updates else ""
        if model_val:
            model = model_val
            env_updates["AI_MODEL"] = model
            active_prov = provider or prev_provider
            if active_prov == "gemini_live":
                env_updates["GEMINI_LIVE_MODEL"] = model
            elif active_prov == "openai_realtime":
                env_updates["OPENAI_REALTIME_MODEL"] = model
            elif active_prov == "anthropic":
                env_updates["ANTHROPIC_MODEL"] = model
        elif provider and provider != prev_provider and "ai_model" in updates:
            env_updates["AI_MODEL"] = ""

        if "music_default_output" in updates and updates["music_default_output"] in ("robot", "pc"):
            out_mode = str(updates["music_default_output"])
            env_updates["MUSIC_DEFAULT_OUTPUT"] = out_mode
            if self.active_music is not None:
                self.active_music.output_mode = out_mode

        if "music_service" in updates:
            svc = _opt_str(updates, "music_service").strip().lower()
            if svc in ALLOWED_MUSIC_SERVICES:
                env_updates["MUSIC_PREFERRED_SERVICE"] = svc
                if self.active_music is not None:
                    self.active_music.preferred_service = svc

        if "music_cookies_browser" in updates:
            browser = _opt_str(updates, "music_cookies_browser").strip().lower()
            if browser in ALLOWED_COOKIE_BROWSERS:
                env_updates["YTDLP_COOKIES_BROWSER"] = browser
                if self.active_music is not None:
                    self.active_music.cookies_browser = browser

        if "music_cookies_file" in updates:
            cfile = _sanitize_env_value(_opt_str(updates, "music_cookies_file"))
            if cfile.startswith("\\\\") or cfile.startswith("//"):
                raise ValueError("UNC network paths are not allowed for music_cookies_file")
            env_updates["YTDLP_COOKIES_FILE"] = cfile
            if self.active_music is not None:
                self.active_music.cookies_file = cfile

        if "setup_complete" in updates:
            if updates["setup_complete"] is True or _opt_str(updates, "setup_complete").strip().lower() == "true":
                env_updates["SETUP_COMPLETE"] = "true"
            elif updates["setup_complete"] is False or _opt_str(updates, "setup_complete").strip().lower() == "false":
                env_updates["SETUP_COMPLETE"] = "false"

        if "wake_word_enabled" in updates:
            ww_on = updates["wake_word_enabled"] is True or _opt_str(updates, "wake_word_enabled").strip().lower() in ("1", "true", "yes", "on")
            self.wake_word.enabled = ww_on
            env_updates["WAKE_WORD_ENABLED"] = "true" if ww_on else "false"

        if "wake_word_phrase" in updates and _sanitize_env_value(_opt_str(updates, "wake_word_phrase")):
            phrase = _sanitize_env_value(_opt_str(updates, "wake_word_phrase"))[:48]
            self.wake_word.phrase = phrase
            env_updates["WAKE_WORD_PHRASE"] = phrase

        api_key = _sanitize_env_value(_opt_str(updates, "api_key"))
        if api_key:
            active_prov = provider or prev_provider
            env_updates["AI_API_KEY"] = api_key
            if active_prov == "gemini_live":
                env_updates["GEMINI_API_KEY"] = api_key
            elif active_prov in ("openai_realtime", "openai_compat"):
                env_updates["OPENAI_API_KEY"] = api_key
            elif active_prov == "anthropic":
                env_updates["ANTHROPIC_API_KEY"] = api_key
        elif base_url_changed:
            # Clear stored API keys if base URL changed without supplying a new key
            env_updates["AI_API_KEY"] = ""
            env_updates["OPENAI_API_KEY"] = ""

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
            text = " ".join(str(body.get("text", "")).splitlines()).strip()[:480]
            if not text:
                raise ValueError("Text cannot be empty")
            cmd = {"t": "cmd", "seq": self.next_seq(), "op": "say", "text": text}
            if body.get("ms") is not None:
                ms_val = int(body["ms"])
                cmd["ms"] = 0 if ms_val <= 0 else max(1000, min(30000, ms_val))
        else:
            raise ValueError(f"Unsupported command op: {op}")

        delivered = False
        if self.active_websocket is not None:
            try:
                await self.active_websocket.send(json.dumps(cmd))
                delivered = True
            except websockets.ConnectionClosed:
                self.active_websocket = None

        if not delivered and self.grace_ip:
            delivered = await self._send_http_command(cmd)

        return {"status": "ok", "delivered": delivered, "cmd": cmd}

    async def _send_http_command(self, cmd: dict[str, Any]) -> bool:
        if not self.grace_ip:
            return False
        op = cmd.get("op")
        res: dict[str, Any] | None = None
        if op == "emote":
            body: dict[str, Any] = {"mood": cmd["val"]}
            if "color" in cmd:
                body["color"] = cmd["color"]
            res = await self._grace_http(self.grace_ip, "POST", "/api/face", body, 3.0)
        elif op == "color":
            res = await self._grace_http(self.grace_ip, "POST", "/api/face", {"color": cmd["hex"]}, 3.0)
        elif op == "say":
            res = await self._grace_http(self.grace_ip, "POST", "/api/say", {"text": cmd["text"]}, 3.0)
        ok = bool(res and res.get("ok"))
        if ok:
            self.grace_http_online = True
        return ok

    async def connect_grace(self, raw_host: str) -> dict[str, Any]:
        host = _normalize_grace_host(raw_host)
        if not host:
            return {"ok": False, "error": "Enter Grace's IP address (e.g. 192.168.10.18)."}
        st = await self._grace_http(host, "GET", "/api/status", None, 3.5)
        if not st or "node_a_mode" not in st:
            return {"ok": False, "error": f"Could not reach Grace at {host}. Make sure Grace is on the same Wi-Fi."}

        self.grace_ip = host
        os.environ["GRACE_IP"] = host
        _write_env_updates(self._env_path, {"GRACE_IP": host})
        self.grace_http_online = True

        pc_ip = detect_lan_ip()
        pair_res = await self._grace_http(
            host,
            "POST",
            "/api/pair",
            {"relay_host": pc_ip, "relay_port": self._ws_port},
            3.5,
        )
        perf = await self._grace_http(host, "GET", "/api/perf", None, 3.0)
        if perf and perf.get("t") == "perf":
            self._record_incoming_json(perf)

        return {
            "ok": True,
            "grace_ip": host,
            "pc_ip": pc_ip,
            "paired": bool(pair_res and pair_res.get("ok")),
            "status": st,
        }

    async def discover_grace(self) -> dict[str, Any]:
        async with self._discover_lock:
            return await self._discover_grace_locked()

    async def _discover_grace_locked(self) -> dict[str, Any]:
        candidates: list[str] = []
        if self.grace_ip:
            candidates.append(self.grace_ip)
        candidates.append("grace.local")
        pc_ip = detect_lan_ip()
        parts = pc_ip.split(".")
        if len(parts) == 4 and pc_ip != "127.0.0.1":
            prefix = ".".join(parts[:3])
            for i in range(1, 255):
                ip = f"{prefix}.{i}"
                if ip != pc_ip and ip not in candidates:
                    candidates.append(ip)

        sem = asyncio.Semaphore(48)

        async def _probe(host: str) -> str | None:
            async with sem:
                st = await self._grace_http(host, "GET", "/api/status", None, 1.2)
                if st and "ap_mode" in st and "node_a_mode" in st:
                    return str(st.get("ip") or host)
                return None

        results = await asyncio.gather(*(_probe(h) for h in candidates))
        found = next((r for r in results if r), None)
        if not found:
            return {"ok": False, "error": "Could not find Grace on this Wi-Fi. Enter Grace's IP manually."}
        return await self.connect_grace(found)

    async def poll_grace_http_once(self) -> None:
        if self.active_websocket is not None or not self.grace_ip:
            return
        perf = await self._grace_http(self.grace_ip, "GET", "/api/perf", None, 3.0)
        if perf and perf.get("t") == "perf":
            self._record_incoming_json(perf)
            self.grace_http_online = True
        else:
            self.grace_http_online = False

    async def trigger_wake(self) -> dict[str, Any]:
        self.wake_word.wake_now()
        self._record_incoming_json({"t": "evt", "ev": "WAKE_WORD", "phrase": self.wake_word.phrase})
        self.current_mood = "listening"
        delivered = False
        emote_cmd = {"t": "cmd", "seq": self.next_seq(), "op": "emote", "val": "listening", "ms": 3000}
        say_cmd = {"t": "cmd", "seq": self.next_seq(), "op": "say", "text": "Listening...", "ms": 2500}
        if self.active_websocket is not None:
            try:
                await self.active_websocket.send(json.dumps(emote_cmd))
                await self.active_websocket.send(json.dumps(say_cmd))
                delivered = True
            except websockets.ConnectionClosed:
                self.active_websocket = None
        if not delivered and self.grace_ip:
            delivered = await self._send_http_command(emote_cmd)
            await self._send_http_command(say_cmd)
        return {"ok": True, "delivered": delivered, "wake_word": self.wake_word.get_status()}

    def _ensure_music(self) -> MusicController:
        if self.active_music is None:
            async def _send_pcm(pcm_24k: bytes) -> None:
                ws = self.active_websocket
                if ws is not None:
                    await ws.send(bytes([FRAME_PCM]) + pcm_24k)

            self.active_music = self._music_factory(_send_pcm)
        return self.active_music

    async def dispatch_music(self, args: dict[str, Any]) -> dict[str, Any]:
        music = self._ensure_music()
        action = ("" if args.get("action") is None else str(args.get("action"))).strip().lower()
        query = ("" if args.get("query") is None else str(args.get("query"))).strip()
        source = ("" if args.get("source") is None else str(args.get("source", "auto"))).strip().lower() or "auto"
        if source == "auto" and music.preferred_service != "auto":
            source = music.preferred_service
        if (
            action == "play"
            and query
            and music.output_mode == "robot"
            and source in ROBOT_STREAM_SOURCES
            and self.active_websocket is None
        ):
            return {"status": "error", "error": "Grace is not connected over WebSocket for robot speaker playback"}

        result, cmds = await music.handle_tool_call(args, self.next_seq)
        if self.active_websocket is not None:
            for cmd in cmds:
                try:
                    await self.active_websocket.send(json.dumps(cmd))
                except websockets.ConnectionClosed:
                    self.active_websocket = None
                    break
        return result

    async def proxy_grace_api(
        self,
        method: str,
        path: str,
        payload: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        if not self.grace_ip:
            return {"ok": False, "error": "Grace is not connected yet. Use Auto-Find Grace first."}
        res = await self._grace_http(self.grace_ip, method, path, payload, 5.0)
        if res is None:
            return {"ok": False, "error": f"Could not reach Grace at {self.grace_ip}"}
        return res

    async def handle_grace_device_tool(self, name: str, args: dict[str, Any]) -> dict[str, Any]:
        if not self.grace_ip:
            return {"ok": False, "error": "Grace IP is not paired yet."}
        if name == "save_memory":
            return await self.proxy_grace_api(
                "POST",
                "/api/memory",
                {"action": "set", "key": str(args.get("key", "")), "value": str(args.get("value", ""))},
            )
        if name == "forget_memory":
            return await self.proxy_grace_api(
                "POST",
                "/api/memory",
                {"action": "delete", "key": str(args.get("key", ""))},
            )
        if name == "set_timer":
            return await self.proxy_grace_api(
                "POST",
                "/api/cron",
                {
                    "action": "timer",
                    "delay_seconds": int(args.get("delay_seconds", 0) or 0),
                    "message": str(args.get("message", "")),
                    "mood": str(args.get("mood", "happy") or "happy"),
                },
            )
        if name == "schedule_daily":
            return await self.proxy_grace_api(
                "POST",
                "/api/cron",
                {
                    "action": "daily",
                    "hour": int(args.get("hour", -1)),
                    "minute": int(args.get("minute", -1)),
                    "message": str(args.get("message", "")),
                    "mood": str(args.get("mood", "happy") or "happy"),
                },
            )
        if name == "delete_schedule":
            return await self.proxy_grace_api(
                "POST",
                "/api/cron",
                {"action": "delete", "id": int(args.get("id", 0) or 0)},
            )
        if name == "get_device_status":
            perf, cron, mem = await asyncio.gather(
                self.proxy_grace_api("GET", "/api/perf"),
                self.proxy_grace_api("GET", "/api/cron"),
                self.proxy_grace_api("GET", "/api/memory"),
            )
            any_ok = any(r.get("ok") is not False for r in (perf, cron, mem))
            return {"ok": any_ok, "perf": perf, "cron": cron, "memories": mem.get("memories", [])}
        return {"ok": False, "error": f"Unknown device tool: {name}"}

    def _record_incoming_json(self, data: dict[str, Any]) -> None:
        def _safe_float(val: Any, default: float = 0.0) -> float:
            try:
                return float(val or default)
            except (TypeError, ValueError):
                return default

        def _safe_int(val: Any, default: int = 0) -> int:
            try:
                return int(val or default)
            except (TypeError, ValueError):
                return default

        t = data.get("t")
        if t == "stat":
            self.last_stat = data
        elif t == "perf":
            self.last_perf = data
            perf_vbat = _safe_float(data.get("vbat"), 0.0)
            stat_vbat = _safe_float((self.last_stat or {}).get("vbat"), 0.0)
            if perf_vbat > 0.5 and (not self.last_stat or stat_vbat <= 0.5):
                self.last_stat = {**(self.last_stat or {}), "t": "stat", "vbat": perf_vbat}
            htot = max(1, _safe_int(data.get("heap_total"), 1))
            hused = _safe_int(data.get("heap_used"), 0)
            self.perf_history.append({
                "cpu": _safe_int(data.get("cpu_pct"), 0),
                "ram": round((hused / htot) * 100),
                "temp": _safe_float(data.get("temp_c"), 0.0),
            })
            if len(self.perf_history) > 30:
                self.perf_history = self.perf_history[-30:]
        elif t == "evt":
            self.recent_events.append(data)
            if len(self.recent_events) > 20:
                self.recent_events = self.recent_events[-20:]
        elif t == "ota":
            self.last_ota = data

    async def handle_client(self, websocket: ServerConnection) -> None:
        logger.info(
            "Node B connected from %s (provider=%s)",
            websocket.remote_address,
            resolve_provider_name(self._provider_name),
        )
        prev_ws, self.active_websocket = self.active_websocket, websocket
        if prev_ws is not None and prev_ws is not websocket:
            try:
                await prev_ws.close(1000, "Superseded by new connection")
            except Exception:
                pass
        try:
            async with self._session_factory() as ai_session:
                await self._bridge_session(websocket, ai_session)
        except Exception as exc:
            logger.warning("AI provider unavailable (%s); entering fallback mode", exc)
            await self._fallback_loop(websocket)
        finally:
            if self.active_websocket is websocket:
                self.active_websocket = None
                if self.active_music is not None:
                    await self.active_music.stop_robot_stream()

    async def _bridge_session(
        self,
        websocket: ServerConnection,
        ai_session: AIProvider,
    ) -> None:
        async def send_pcm_frame(pcm_24k: bytes) -> None:
            await websocket.send(bytes([FRAME_PCM]) + pcm_24k)

        music = self._ensure_music()

        async def uplink_loop() -> None:
            async for message in websocket:
                if isinstance(message, bytes):
                    if len(message) < 2:
                        continue
                    frame_type = message[0]
                    payload = message[1:]
                    if frame_type == FRAME_PCM:
                        if self.wake_word.enabled and self.wake_word._oww_model is not None:
                            should_forward, just_woke = await asyncio.to_thread(self.wake_word.process_pcm, payload)
                        else:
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
                    if not isinstance(data, dict):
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
                    tool_args = event.args if isinstance(event.args, dict) else {}
                    if event.name == "control_music":
                        try:
                            result, cmds = await music.handle_tool_call(tool_args, self.next_seq)
                        except (ValueError, TypeError) as err:
                            await ai_session.send_tool_response(event.call_id, event.name, {"status": "error", "error": str(err)})
                            continue
                        for cmd in cmds:
                            if cmd.get("op") == "emote" and cmd.get("val"):
                                self.current_mood = str(cmd["val"])
                            await websocket.send(json.dumps(cmd))
                        await ai_session.send_tool_response(event.call_id, event.name, result)
                        continue
                    if event.name in GRACE_DEVICE_TOOLS:
                        try:
                            result = await self.handle_grace_device_tool(event.name, tool_args)
                        except (ValueError, TypeError) as err:
                            result = {"ok": False, "error": str(err)}
                        await ai_session.send_tool_response(event.call_id, event.name, result)
                        continue
                    try:
                        cmds = translate_tool_call(event.name, tool_args, self.next_seq)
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
                    except (ValueError, TypeError) as err:
                        await ai_session.send_tool_response(
                            event.call_id, event.name, {"status": "error", "error": str(err)}
                        )
                elif isinstance(event, TextReplyEvent):
                    logger.info("AI text reply: %s", event.text)
                    caption = " ".join(event.text.splitlines()).strip()[:480]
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
                except (asyncio.CancelledError, websockets.ConnectionClosed):
                    pass
            for task in done:
                exc = task.exception()
                if exc is not None and not isinstance(exc, websockets.ConnectionClosed):
                    raise exc
        finally:
            for task in (up_task, down_task):
                if not task.done():
                    task.cancel()
                    try:
                        await task
                    except (asyncio.CancelledError, websockets.ConnectionClosed):
                        pass

    async def _fallback_loop(self, websocket: ServerConnection) -> None:
        await self._fallback_handler({"type": "session_unavailable", "seq": self.next_seq()})
        try:
            async for message in websocket:
                if isinstance(message, str):
                    try:
                        data = json.loads(message)
                    except json.JSONDecodeError:
                        continue
                    if not isinstance(data, dict):
                        continue
                    self._record_incoming_json(data)
                    if data.get("t") == "evt":
                        data["seq"] = self.next_seq()
                        cmds = await self._fallback_handler(data)
                        for cmd in cmds:
                            await websocket.send(json.dumps(cmd))
        except websockets.ConnectionClosed:
            pass


async def run_server(host: str = "0.0.0.0", port: int = 8765, web_port: int = 8080, web_host: str = "127.0.0.1") -> None:
    relay = RelayServer(ws_port=port)
    web_srv = await start_web_dashboard(relay, web_host, web_port)

    async def _http_poll_loop() -> None:
        if relay.grace_ip:
            try:
                await relay.connect_grace(relay.grace_ip)
            except Exception as exc:
                logger.warning("Startup Grace connect error: %s", exc)
        while True:
            await asyncio.sleep(2.5)
            try:
                await relay.poll_grace_http_once()
            except Exception as exc:
                logger.warning("Grace HTTP poll error: %s", exc)

    poll_task = asyncio.create_task(_http_poll_loop())
    try:
        async with web_srv, serve(relay.handle_client, host, port):
            logger.info("Grace WebSocket relay on ws://%s:%d", host, port)
            logger.info("Grace Companion Dashboard on http://%s:%d", web_host, web_port)
            await asyncio.Future()
    finally:
        poll_task.cancel()
        try:
            await poll_task
        except asyncio.CancelledError:
            pass


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    host = os.getenv("RELAY_HOST", "0.0.0.0")
    web_host = os.getenv("RELAY_WEB_HOST", "127.0.0.1")
    port = int(os.getenv("RELAY_PORT", "8765"))
    web_port = int(os.getenv("RELAY_WEB_PORT", "8080"))
    asyncio.run(run_server(host, port, web_port, web_host))
