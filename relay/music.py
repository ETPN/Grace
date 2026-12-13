"""Switchable music controller for robot speaker (24 kHz PCM) and PC speakers."""

from __future__ import annotations

import array
import asyncio
import ctypes
import logging
import os
import shutil
import sys
import time
import urllib.parse
import webbrowser
from collections.abc import AsyncIterator, Awaitable, Callable
from typing import Any

logger = logging.getLogger("wannabevector.music")

PCM_CHUNK_BYTES = 960  # 20 ms @ 24 kHz, 16-bit mono (480 samples * 2 bytes)
ROBOT_STREAM_SOURCES = frozenset({"auto", "youtube", "ytmusic", "radio"})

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


def build_service_url(query: str, source: str = "auto") -> str:
    """Build a direct playback or search URL for popular music services."""
    q = query.strip()
    if q.startswith("http://") or q.startswith("https://"):
        return q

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


async def default_stream_factory(query: str, source: str) -> AsyncIterator[bytes]:
    """Stream 24 kHz 16-bit mono PCM chunks via yt-dlp + ffmpeg."""
    ffmpeg_bin = shutil.which("ffmpeg")
    if not ffmpeg_bin:
        raise RuntimeError("ffmpeg not found on PATH for robot speaker streaming")

    target_url = query.strip()
    if not (target_url.startswith("http://") or target_url.startswith("https://")):
        ytdlp_bin = shutil.which("yt-dlp")
        if not ytdlp_bin:
            raise RuntimeError("yt-dlp not found on PATH for search streaming")
        prefix = "ytsearch1:" if source in ("auto", "youtube", "ytmusic") else ""
        proc = await asyncio.create_subprocess_exec(
            ytdlp_bin,
            "-f",
            "bestaudio",
            "-g",
            f"{prefix}{target_url}",
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
        stdout, stderr = await proc.communicate()
        if proc.returncode != 0 or not stdout.strip():
            raise RuntimeError(f"yt-dlp failed: {stderr.decode(errors='ignore').strip()}")
        target_url = stdout.decode().splitlines()[0].strip()

    ff = await asyncio.create_subprocess_exec(
        ffmpeg_bin,
        "-loglevel",
        "error",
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
        stderr=asyncio.subprocess.PIPE,
    )
    try:
        assert ff.stdout is not None
        while True:
            chunk = await ff.stdout.read(PCM_CHUNK_BYTES)
            if not chunk:
                break
            yield chunk
            await asyncio.sleep(0.02)
    finally:
        if ff.returncode is None:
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
        media_key_fn: Callable[[str], bool] | None = None,
        open_url_fn: Callable[[str], bool] | None = None,
        stream_factory: Callable[[str, str], AsyncIterator[bytes]] | None = None,
    ) -> None:
        default_out = os.getenv("MUSIC_DEFAULT_OUTPUT", "robot").strip().lower()
        self.output_mode = (output_mode or default_out) if (output_mode or default_out) in ("robot", "pc") else "robot"
        self.volume = max(0, min(100, int(volume)))
        self.duck_gain = duck_gain
        self._duck_until = 0.0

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
            async for chunk in self._stream_factory(query, source):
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
        action = str(args.get("action", "")).lower()
        query = str(args.get("query", "")).strip()
        source = str(args.get("source", "auto")).lower()
        cmds: list[dict[str, Any]] = []

        if action == "set_output":
            target = str(args.get("output", "robot")).lower()
            if target not in ("robot", "pc"):
                return {"status": "error", "error": f"Invalid output: {target}"}, cmds
            self.output_mode = target
            if target == "pc":
                await self.stop_robot_stream()
            return {"status": "ok", "output": self.output_mode}, cmds

        if action == "set_volume":
            vol = int(args.get("volume", self.volume))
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
