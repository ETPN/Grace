"""Anthropic Claude Messages API provider adapter."""

from __future__ import annotations

import asyncio
import base64
import json
import os
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from typing import Any

from tools import get_anthropic_tools

from .base import (
    AIProvider,
    ProviderEvent,
    SYSTEM_INSTRUCTION,
    TextReplyEvent,
    ToolCallEvent,
    format_event_prompt,
)
from .openai_compat import HttpPostFn, default_http_post

DEFAULT_ANTHROPIC_MODEL = "claude-sonnet-4-20250514"


class AnthropicProvider:
    """Adapter for the Anthropic Messages API (/v1/messages)."""

    def __init__(
        self,
        api_key: str,
        model: str = DEFAULT_ANTHROPIC_MODEL,
        base_url: str = "https://api.anthropic.com",
        http_post: HttpPostFn | None = None,
    ) -> None:
        self._api_key = api_key
        self._model = model
        self._base_url = base_url.rstrip("/")
        self._http_post = http_post or default_http_post
        self._latest_jpeg: bytes | None = None
        self._history: list[dict[str, Any]] = []
        self._queue: asyncio.Queue[ProviderEvent | None] = asyncio.Queue()

    async def send_audio(self, pcm_16k: bytes) -> None:
        _ = pcm_16k

    async def send_jpeg(self, jpeg_bytes: bytes) -> None:
        self._latest_jpeg = jpeg_bytes

    async def send_event_context(self, event: dict[str, Any]) -> None:
        prompt = format_event_prompt(event)
        content_blocks: list[dict[str, Any]] = []
        if self._latest_jpeg:
            content_blocks.append(
                {
                    "type": "image",
                    "source": {
                        "type": "base64",
                        "media_type": "image/jpeg",
                        "data": base64.b64encode(self._latest_jpeg).decode("ascii"),
                    },
                }
            )
        content_blocks.append({"type": "text", "text": prompt})

        self._history.append({"role": "user", "content": content_blocks})
        if len(self._history) > 20:
            idx = len(self._history) - 20
            while idx < len(self._history):
                msg = self._history[idx]
                c = msg.get("content")
                is_tool_res = isinstance(c, list) and any(
                    isinstance(b, dict) and b.get("type") == "tool_result" for b in c
                )
                if msg.get("role") == "user" and not is_tool_res:
                    break
                idx += 1
            if idx < len(self._history):
                self._history = self._history[idx:]

        headers = {
            "Content-Type": "application/json",
            "x-api-key": self._api_key,
            "anthropic-version": "2023-06-01",
        }
        payload = {
            "model": self._model,
            "max_tokens": 512,
            "system": SYSTEM_INSTRUCTION,
            "tools": get_anthropic_tools(),
            "messages": self._history,
        }

        data = await self._http_post(f"{self._base_url}/v1/messages", headers, payload)
        blocks = data.get("content") or []
        self._history.append({"role": "assistant", "content": blocks})

        for block in blocks:
            if not isinstance(block, dict):
                continue
            btype = block.get("type")
            if btype == "tool_use":
                raw_in = block.get("input")
                args = dict(raw_in) if isinstance(raw_in, dict) else {}
                await self._queue.put(
                    ToolCallEvent(
                        call_id=str(block.get("id", "")),
                        name=str(block.get("name", "")),
                        args=args,
                    )
                )
            elif btype == "text" and block.get("text"):
                await self._queue.put(TextReplyEvent(text=str(block["text"])))

    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
        _ = name
        self._history.append(
            {
                "role": "user",
                "content": [
                    {
                        "type": "tool_result",
                        "tool_use_id": call_id,
                        "content": json.dumps(result),
                    }
                ],
            }
        )

    async def receive_events(self) -> AsyncIterator[ProviderEvent]:
        while True:
            item = await self._queue.get()
            if item is None:
                break
            yield item

    def close(self) -> None:
        self._queue.put_nowait(None)


@asynccontextmanager
async def anthropic_factory() -> AsyncIterator[AIProvider]:
    api_key = (os.getenv("ANTHROPIC_API_KEY") or os.getenv("AI_API_KEY") or "").strip()
    if not api_key:
        raise RuntimeError("ANTHROPIC_API_KEY (or AI_API_KEY) is not configured")

    model = (os.getenv("ANTHROPIC_MODEL") or os.getenv("AI_MODEL") or DEFAULT_ANTHROPIC_MODEL).strip()
    base_url = (os.getenv("ANTHROPIC_BASE_URL") or "https://api.anthropic.com").strip()
    provider = AnthropicProvider(api_key=api_key, model=model, base_url=base_url)
    try:
        yield provider
    finally:
        provider.close()
