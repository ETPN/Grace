"""OpenAI Realtime WebSocket API provider adapter."""

from __future__ import annotations

import array
import base64
import json
import logging
import os
import sys
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from typing import Any

import websockets

from tools import get_openai_realtime_tools

from .base import (
    AIProvider,
    AudioChunkEvent,
    ProviderEvent,
    SYSTEM_INSTRUCTION,
    TextReplyEvent,
    ToolCallEvent,
    format_event_prompt,
)

DEFAULT_REALTIME_MODEL = "gpt-4o-realtime-preview"
logger = logging.getLogger("grace.openai_realtime")


def upsample_16k_to_24k(
    pcm_16k: bytes,
    prev_sample: int | None = None,
) -> tuple[bytes, int | None]:
    """Upsample 16 kHz mono s16le PCM to 24 kHz (2:3 linear interpolation)."""
    even_len = len(pcm_16k) & ~1
    if even_len == 0:
        return b"", prev_sample
    inp = array.array("h")
    inp.frombytes(pcm_16k[:even_len])
    if sys.byteorder != "little":
        inp.byteswap()

    out = array.array("h")
    prev = inp[0] if prev_sample is None else prev_sample
    for idx in range(0, len(inp), 2):
        s0 = inp[idx]
        if idx + 1 < len(inp):
            s1 = inp[idx + 1]
            # 2 input samples @ 16k -> 3 output samples @ 24k (phase 0, 2/3, 4/3)
            o0 = s0
            o1 = (s0 + 2 * s1) // 3
            # Midpoint between s1 and next sample (or s1 if at end)
            s2 = inp[idx + 2] if (idx + 2) < len(inp) else s1
            o2 = (2 * s1 + s2) // 3
            out.extend((o0, o1, o2))
            prev = s1
        else:
            out.append((prev + s0) // 2)
            out.append(s0)
            prev = s0

    if sys.byteorder != "little":
        out.byteswap()
    return out.tobytes(), prev


def parse_realtime_message(raw_msg: dict[str, Any]) -> ProviderEvent | None:
    """Parse a single OpenAI Realtime server JSON event into a ProviderEvent."""
    msg_type = raw_msg.get("type", "")
    if msg_type in ("response.audio.delta", "response.output_audio.delta"):
        delta = raw_msg.get("delta", "")
        if delta:
            try:
                return AudioChunkEvent(data=base64.b64decode(delta))
            except Exception:
                return None
        return None

    if msg_type == "response.output_item.done":
        item = raw_msg.get("item")
        if isinstance(item, dict) and item.get("type") == "function_call":
            name = str(item.get("name") or "").strip()
            if not name:
                return None
            raw_args = item.get("arguments", "{}")
            try:
                parsed_args = json.loads(raw_args) if isinstance(raw_args, str) else raw_args
                args = dict(parsed_args) if isinstance(parsed_args, dict) else {}
            except (json.JSONDecodeError, TypeError, ValueError):
                args = {}
            return ToolCallEvent(
                call_id=str(item.get("call_id") or ""),
                name=name,
                args=args,
            )
        return None

    if msg_type == "response.function_call_arguments.done":
        name = str(raw_msg.get("name") or "").strip()
        if not name:
            return None
        raw_args = raw_msg.get("arguments", "{}")
        try:
            parsed_args = json.loads(raw_args) if isinstance(raw_args, str) else raw_args
            args = dict(parsed_args) if isinstance(parsed_args, dict) else {}
        except (json.JSONDecodeError, TypeError, ValueError):
            args = {}
        return ToolCallEvent(
            call_id=str(raw_msg.get("call_id") or ""),
            name=name,
            args=args,
        )

    if msg_type in ("response.text.done", "response.output_text.done"):
        text = raw_msg.get("text", "")
        if text:
            return TextReplyEvent(text=str(text))
        return None

    if msg_type in ("response.audio_transcript.done", "response.output_audio_transcript.done"):
        transcript = raw_msg.get("transcript", "")
        if transcript:
            return TextReplyEvent(text=str(transcript))
        return None

    return None


class OpenAIRealtimeProvider:
    """WebSocket adapter for the OpenAI Realtime API."""

    def __init__(self, ws: Any) -> None:
        self._ws = ws
        self._seen_call_ids: set[str] = set()
        self._buffered_tools: list[ToolCallEvent] = []
        self._pending_tool_ids: set[str] = set()
        self._prev_pcm_sample: int | None = None

    async def initialize_session(self) -> None:
        await self._ws.send(
            json.dumps(
                {
                    "type": "session.update",
                    "session": {
                        "instructions": SYSTEM_INSTRUCTION,
                        "input_audio_format": "pcm16",
                        "output_audio_format": "pcm16",
                        "tools": get_openai_realtime_tools(),
                    },
                }
            )
        )

    async def send_audio(self, pcm_16k: bytes) -> None:
        pcm_24k, self._prev_pcm_sample = upsample_16k_to_24k(pcm_16k, self._prev_pcm_sample)
        if not pcm_24k:
            return
        await self._ws.send(
            json.dumps(
                {
                    "type": "input_audio_buffer.append",
                    "audio": base64.b64encode(pcm_24k).decode("ascii"),
                }
            )
        )

    async def send_jpeg(self, jpeg_bytes: bytes) -> None:
        # Realtime audio-first session ignores periodic raw JPEG frames unless requested
        _ = jpeg_bytes

    async def send_event_context(self, event: dict[str, Any]) -> None:
        prompt = format_event_prompt(event)
        await self._ws.send(
            json.dumps(
                {
                    "type": "conversation.item.create",
                    "item": {
                        "type": "message",
                        "role": "user",
                        "content": [{"type": "input_text", "text": prompt}],
                    },
                }
            )
        )
        await self._ws.send(json.dumps({"type": "response.create"}))

    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
        _ = name
        await self._ws.send(
            json.dumps(
                {
                    "type": "conversation.item.create",
                    "item": {
                        "type": "function_call_output",
                        "call_id": call_id,
                        "output": json.dumps(result),
                    },
                }
            )
        )
        self._pending_tool_ids.discard(call_id)
        if not self._pending_tool_ids:
            await self._ws.send(json.dumps({"type": "response.create"}))

    async def receive_events(self) -> AsyncIterator[ProviderEvent]:
        async for raw in self._ws:
            if not isinstance(raw, str):
                continue
            try:
                data = json.loads(raw)
            except json.JSONDecodeError:
                continue
            if not isinstance(data, dict):
                continue
            msg_type = data.get("type")
            if msg_type == "error":
                logger.warning("OpenAI Realtime error: %s", data.get("error", data))
                continue
            if msg_type == "response.done":
                self._seen_call_ids.clear()
                if self._buffered_tools:
                    pending = list(self._buffered_tools)
                    self._buffered_tools.clear()
                    self._pending_tool_ids.update(t.call_id for t in pending if t.call_id)
                    for tool_evt in pending:
                        yield tool_evt
                continue
            evt = parse_realtime_message(data)
            if evt is not None:
                if isinstance(evt, ToolCallEvent):
                    if evt.call_id:
                        if evt.call_id in self._seen_call_ids:
                            continue
                        self._seen_call_ids.add(evt.call_id)
                    self._buffered_tools.append(evt)
                    continue
                yield evt
        if self._buffered_tools:
            pending = list(self._buffered_tools)
            self._buffered_tools.clear()
            self._pending_tool_ids.update(t.call_id for t in pending if t.call_id)
            for tool_evt in pending:
                yield tool_evt


@asynccontextmanager
async def openai_realtime_factory() -> AsyncIterator[AIProvider]:
    api_key = (os.getenv("OPENAI_API_KEY") or os.getenv("AI_API_KEY") or "").strip()
    if not api_key:
        raise RuntimeError("OPENAI_API_KEY (or AI_API_KEY) is not configured")

    model = os.getenv("OPENAI_REALTIME_MODEL") or os.getenv("AI_MODEL") or DEFAULT_REALTIME_MODEL
    url = os.getenv("OPENAI_REALTIME_URL") or f"wss://api.openai.com/v1/realtime?model={model}"
    headers = {
        "Authorization": f"Bearer {api_key}",
        "OpenAI-Beta": "realtime=v1",
    }
    async with websockets.connect(url, additional_headers=headers) as ws:
        provider = OpenAIRealtimeProvider(ws)
        await provider.initialize_session()
        yield provider
