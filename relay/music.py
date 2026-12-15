"""Switchable music controller for robot speaker (24 kHz PCM) and PC speakers."""

from __future__ import annotations

import array
import asyncio
import contextlib
import ctypes
import ipaddress
import logging
import os
import shutil
import socket
import sys
import time
import urllib.parse
import webbrowser
from collections.abc import AsyncIterator, Awaitable, Callable
from typing import Any

logger = logging.getLogger("grace.music")

PCM_CHUNK_BYTES = 960  # 20 ms @ 24 kHz, 16-bit mono (480 samples * 2 bytes)
ROBOT_STREAM_SOURCES = frozenset({"auto", "youtube", "ytmusic", "radio"})
ALLOWED_COOKIE_BROWSERS = frozenset({"", "chrome", "edge", "firefox", "brave", "opera", "safari"})
ALLOWED_MUSIC_SERVICES = frozenset({"auto", "ytmusic", "youtube", "spotify", "pandora", "radio", "bluetooth"})

VK_MEDIA_NEXT_TRACK = 0xB0
VK_MEDIA_PREV_TRACK = 0xB1
VK_MEDIA_STOP = 0xB2
VK_MEDIA_PLAY_PAUSE = 0xB3


def scale_pcm16_le(pcm: bytes, gain: float) -> bytes:
    """Scale 16-bit signed little-endian PCM samples by gain with saturation."""
    if not pcm:
        return b""
    if gain <= 0.0:
        return b"\x00" * len(pcm)
    if abs(gain - 1.0) < 1e-6:
        return pcm

    usable = len(pcm) - (len(pcm) % 2)
    samples = array.array("h")
    samples.frombytes(pcm[:usable])
    if sys.byteorder != "little":
        samples.byteswap()
    for i, s in enumerate(samples):
        val = int(s * gain)
        if val > 32767:
            val = 32767
        elif val < -32768:
            val = -32768
        samples[i] = val
    if sys.byteorder != "little":
        samples.byteswap()
    return samples.tobytes()


def _is_blocked_ip(ip: ipaddress.IPv4Address | ipaddress.IPv6Address) -> bool:
    mapped = getattr(ip, "ipv4_mapped", None)
    if mapped is not None:
        ip = mapped
    return (
        ip.is_loopback
        or ip.is_unspecified
        or ip.is_link_local
        or ip.is_private
        or ip.is_reserved
        or ip.is_multicast
        or not ip.is_global
    )


def _validate_http_url(url: str, *, allow_loopback: bool = False) -> str:
    u = url.strip()
    if any(ch.isspace() or ord(ch) < 0x20 for ch in u):
        raise ValueError("URL contains whitespace or control characters")
    parsed = urllib.parse.urlparse(u)
    if parsed.scheme.lower() not in ("http", "https") or not parsed.netloc or not parsed.hostname:
        raise ValueError(f"Invalid HTTP(S) URL: {url!r}")
    host = parsed.hostname.rstrip(".").lower()
    if not allow_loopback:
        if host == "localhost" or host.endswith(".localhost"):
            raise ValueError("Loopback URLs are not allowed")
        bare = host.split("%", 1)[0]
        try:
            ip = ipaddress.ip_address(bare)
        except ValueError:
            ip = None
        if ip is not None and _is_blocked_ip(ip):
            raise ValueError("Loopback, private, or link-local URLs are not allowed")
        if ip is None:
            # Also catch decimal, octal, or shorthand IPv4 literals like 2130706433 or 127.1
            try:
                packed = socket.inet_aton(bare)
                v4 = ipaddress.IPv4Address(packed)
                if _is_blocked_ip(v4):
                    raise ValueError("Loopback, private, or link-local URLs are not allowed")
            except OSError:
                pass
    return u


def build_service_url(query: str, source: str = "auto") -> str:
    """Build a direct playback or search URL for popular music services."""
    q = query.strip()
    if q.lower().startswith("http://") or q.lower().startswith("https://"):
        return _validate_http_url(q, allow_loopback=False)

    encoded = urllib.parse.quote_plus(q)
    src = source.lower()
    if src == "spotify":
        return f"https://open.spotify.com/search/{encoded}"
    if src == "pandora":
        return f"https://www.pandora.com/search/{encoded}/all"
    if src == "ytmusic":
        return f"https://music.youtube.com/search?q={encoded}"
    return f"https://www.youtube.com/results?search_query={encoded}"


def send_windows_media_key(action: str) -> bool:
    """Send a Windows global media key event (no-op on non-Windows)."""
    if sys.platform != "win32":
        return False
    vk_map = {
        "pause": VK_MEDIA_PLAY_PAUSE,
        "resume": VK_MEDIA_PLAY_PAUSE,
        "play": VK_MEDIA_PLAY_PAUSE,
        "next": VK_MEDIA_NEXT_TRACK,
        "previous": VK_MEDIA_PREV_TRACK,
        "stop": VK_MEDIA_STOP,
    }
    vk = vk_map.get(action)
    if vk is None:
        return False
    user32 = ctypes.windll.user32
    user32.keybd_event(vk, 0, 0, 0)
    user32.keybd_event(vk, 0, 2, 0)
    return True


def _is_youtube_url(url: str) -> bool:
    try:
        host = (urllib.parse.urlparse(url).hostname or "").rstrip(".").lower()
    except ValueError:
        return False
    return host in ("youtu.be", "youtube.com") or host.endswith(".youtube.com")


def build_ytdlp_command(
    ytdlp_bin: str,
    query: str,
    source: str,
    cookies_browser: str = "",
    cookies_file: str = "",
) -> list[str]:
    """Build yt-dlp arguments, attaching browser/file cookies when configured."""
    cmd = [ytdlp_bin, "-f", "bestaudio", "-g"]
    browser = cookies_browser.strip().lower()
    cfile = cookies_file.strip()
    if browser and browser in ALLOWED_COOKIE_BROWSERS:
        cmd.extend(["--cookies-from-browser", browser])
    elif cfile:
        cmd.extend(["--cookies", cfile])

    q = query.strip()
    if q.lower().startswith("http://") or q.lower().startswith("https://"):
        target = _validate_http_url(q, allow_loopback=False)
    elif source == "radio":
        raise ValueError("Radio source requires a valid http:// or https:// stream URL")
    else:
        if q.startswith("-"):
            raise ValueError("Music query cannot start with '-'")
        prefix = "ytsearch1:" if source in ("auto", "youtube", "ytmusic") else ""
        if not prefix:
            raise ValueError(f"Unsupported yt-dlp source: {source!r}")
        target = f"{prefix}{q}"
    cmd.extend(["--", target])
    return cmd


async def default_stream_factory(
    query: str,
    source: str,
    cookies_browser: str | None = None,
    cookies_file: str | None = None,
) -> AsyncIterator[bytes]:
    """Stream 24 kHz 16-bit mono PCM chunks via yt-dlp + ffmpeg."""
    ffmpeg_bin = shutil.which("ffmpeg")
    if not ffmpeg_bin:
        raise RuntimeError("ffmpeg not found on PATH for robot speaker streaming")

    browser = (cookies_browser if cookies_browser is not None else os.getenv("YTDLP_COOKIES_BROWSER", "")).strip().lower()
    cfile = (cookies_file if cookies_file is not None else os.getenv("YTDLP_COOKIES_FILE", "")).strip()

    target_url = query.strip()
    is_http = target_url.lower().startswith("http://") or target_url.lower().startswith("https://")
    if is_http:
        target_url = _validate_http_url(target_url, allow_loopback=False)
    if (not is_http) or _is_youtube_url(target_url):
        ytdlp_bin = shutil.which("yt-dlp")
        if not ytdlp_bin:
            raise RuntimeError("yt-dlp not found on PATH for search streaming")
        cmd = build_ytdlp_command(ytdlp_bin, target_url, source, browser, cfile)
        proc = await asyncio.create_subprocess_exec(
            *cmd,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
        try:
            stdout, stderr = await asyncio.wait_for(proc.communicate(), timeout=15.0)
        except BaseException:
            if proc.returncode is None:
                with contextlib.suppress(ProcessLookupError, PermissionError):
                    proc.kill()
                await proc.wait()
            raise
        if proc.returncode != 0 or not stdout.strip():
            raise RuntimeError(f"yt-dlp failed: {stderr.decode(errors='ignore').strip()}")
        target_url = _validate_http_url(stdout.decode().splitlines()[0].strip(), allow_loopback=False)

    ff = await asyncio.create_subprocess_exec(
        ffmpeg_bin,
        "-loglevel",
        "error",
        "-protocol_whitelist",
        "http,https,tcp,tls,crypto",
        "-i",
        target_url,
        "-f",
        "s16le",
        "-acodec",
        "pcm_s16le",
        "-ac",
        "1",
        "-ar",
        "24000",
        "pipe:1",
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.DEVNULL,
    )
    try:
        assert ff.stdout is not None
        carry = b""
        next_tick: float | None = None
        while True:
            raw = await ff.stdout.read(PCM_CHUNK_BYTES)
            if not raw:
                break
            carry += raw
            while len(carry) >= PCM_CHUNK_BYTES:
                frame = carry[:PCM_CHUNK_BYTES]
                carry = carry[PCM_CHUNK_BYTES:]
                yield frame
                now = time.monotonic()
                if next_tick is None or (now - next_tick) > 0.2:
                    next_tick = now
                next_tick += PCM_CHUNK_BYTES / 48000.0
                delay = next_tick - time.monotonic()
                if delay > 0:
                    await asyncio.sleep(delay)
        tail = len(carry) & ~1
        if tail > 0:
            yield carry[:tail]
    finally:
        if ff.returncode is None:
            with contextlib.suppress(ProcessLookupError, PermissionError):
                ff.kill()
            await ff.wait()


class MusicController:
    """Coordinates music playback across robot speaker (PCM) and PC speakers."""

    def __init__(
        self,
        on_pcm_chunk: Callable[[bytes], Awaitable[None]],
        output_mode: str | None = None,
        volume: int = 70,
        duck_gain: float = 0.15,
        preferred_service: str | None = None,
        cookies_browser: str | None = None,
        cookies_file: str | None = None,
        media_key_fn: Callable[[str], bool] | None = None,
        open_url_fn: Callable[[str], bool] | None = None,
        stream_factory: Callable[..., AsyncIterator[bytes]] | None = None,
    ) -> None:
        default_out = os.getenv("MUSIC_DEFAULT_OUTPUT", "robot").strip().lower()
        self.output_mode = (output_mode or default_out) if (output_mode or default_out) in ("robot", "pc") else "robot"
        self.volume = max(0, min(100, int(volume)))
        self.duck_gain = duck_gain
        self._duck_until = 0.0

        pref = (preferred_service if preferred_service is not None else os.getenv("MUSIC_PREFERRED_SERVICE", "auto")).strip().lower()
        self.preferred_service = pref if pref in ALLOWED_MUSIC_SERVICES else "auto"
        browser = (cookies_browser if cookies_browser is not None else os.getenv("YTDLP_COOKIES_BROWSER", "")).strip().lower()
        self.cookies_browser = browser if browser in ALLOWED_COOKIE_BROWSERS else ""
        self.cookies_file = (cookies_file if cookies_file is not None else os.getenv("YTDLP_COOKIES_FILE", "")).strip()

        self._on_pcm_chunk = on_pcm_chunk
        self._media_key_fn = media_key_fn or send_windows_media_key
        self._open_url_fn = open_url_fn or webbrowser.open
        self._stream_factory = stream_factory or default_stream_factory
        self._stream_task: asyncio.Task[None] | None = None
        self.now_playing: str | None = None

    def notify_ai_speaking(self, duration_s: float = 1.5) -> None:
        """Duck background robot music while the AI voice is speaking."""
        self._duck_until = max(self._duck_until, time.monotonic() + duration_s)

    def current_gain(self) -> float:
        base = self.volume / 100.0
        if time.monotonic() < self._duck_until:
            return base * self.duck_gain
        return base

    async def stop_robot_stream(self) -> None:
        if self._stream_task is not None and not self._stream_task.done():
            self._stream_task.cancel()
            try:
                await self._stream_task
            except asyncio.CancelledError:
                pass
        self._stream_task = None

    async def _run_robot_stream(self, query: str, source: str) -> None:
        try:
            stream = (
                self._stream_factory(query, source, cookies_browser=self.cookies_browser, cookies_file=self.cookies_file)
                if self._stream_factory is default_stream_factory
                else self._stream_factory(query, source)
            )
            async with contextlib.aclosing(stream):
                async for chunk in stream:
                    scaled = scale_pcm16_le(chunk, self.current_gain())
                    await self._on_pcm_chunk(scaled)
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            logger.warning("Robot music stream ended (%s)", exc)

    async def handle_tool_call(
        self,
        args: dict[str, Any],
        next_seq: Callable[[], int],
    ) -> tuple[dict[str, Any], list[dict[str, Any]]]:
        action = ("" if args.get("action") is None else str(args.get("action"))).lower()
        query = ("" if args.get("query") is None else str(args.get("query"))).strip()
        source = ("" if args.get("source") is None else str(args.get("source", "auto"))).lower() or "auto"
        if source == "auto" and self.preferred_service != "auto":
            source = self.preferred_service
        cmds: list[dict[str, Any]] = []

        if action == "set_output":
            target = ("" if args.get("output") is None else str(args.get("output"))).lower() or "robot"
            if target not in ("robot", "pc"):
                return {"status": "error", "error": f"Invalid output: {target}"}, cmds
            self.output_mode = target
            if target == "pc":
                await self.stop_robot_stream()
            return {"status": "ok", "output": self.output_mode}, cmds

        if action == "set_volume":
            vol_raw = args.get("volume")
            vol = self.volume if vol_raw is None else int(vol_raw)
            self.volume = max(0, min(100, vol))
            return {"status": "ok", "volume": self.volume}, cmds

        if action == "play":
            if not query:
                if self.output_mode == "pc":
                    self._media_key_fn("play")
                return {"status": "ok", "output": self.output_mode, "action": "resume"}, cmds

            self.now_playing = query
            can_stream_robot = (
                self.output_mode == "robot"
                and source in ROBOT_STREAM_SOURCES
            )
            if can_stream_robot:
                await self.stop_robot_stream()
                self._stream_task = asyncio.create_task(self._run_robot_stream(query, source))
                cmds.append({"t": "cmd", "seq": next_seq(), "op": "emote", "val": "happy", "ms": 2500})
                return {
                    "status": "ok",
                    "output": "robot",
                    "source": source,
                    "playing": query,
                }, cmds

            # PC speakers or DRM services (Spotify / Pandora) -> open on PC & react physically
            url = build_service_url(query, source)
            self._open_url_fn(url)
            cmds.append({"t": "cmd", "seq": next_seq(), "op": "emote", "val": "happy", "ms": 2500})
            return {
                "status": "ok",
                "output": "pc",
                "source": source,
                "url": url,
            }, cmds

        if action in ("pause", "stop"):
            await self.stop_robot_stream()
            if self.output_mode == "pc":
                self._media_key_fn(action)
            return {"status": "ok", "action": action, "output": self.output_mode}, cmds

        if action in ("resume", "next", "previous"):
            if self.output_mode == "pc":
                self._media_key_fn(action)
            return {"status": "ok", "action": action, "output": self.output_mode}, cmds

        return {"status": "error", "error": f"Unknown music action: {action}"}, cmds

    async def stop(self) -> None:
        await self.stop_robot_stream()
