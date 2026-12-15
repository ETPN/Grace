"""Universal OpenAI-compatible HTTP Chat Completions provider.

Works with OpenAI, OpenRouter, Groq, DeepSeek, Ollama, LM Studio, vLLM,
and any other endpoint implementing POST /v1/chat/completions.
"""

from __future__ import annotations

import asyncio
import base64
import json
import os
from collections.abc import AsyncIterator, Awaitable, Callable
from contextlib import asynccontextmanager
from typing import Any

import requests

from tools import get_openai_tools

from .base import (
    AIProvider,
    ProviderEvent,
    SYSTEM_INSTRUCTION,
    TextReplyEvent,
    ToolCallEvent,
    format_event_prompt,
)

HttpPostFn = Callable[[str, dict[str, str], dict[str, Any]], Awaitable[dict[str, Any]]]


async def default_http_post(url: str, headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
    def _post() -> dict[str, Any]:
        resp = requests.post(url, headers=headers, json=payload, timeout=30)
        resp.raise_for_status()
        return resp.json()

    return await asyncio.to_thread(_post)


class OpenAICompatProvider:
    """Adapter for any OpenAI-compatible Chat Completions endpoint."""

    def __init__(
        self,
        base_url: str = "https://api.openai.com/v1",
        api_key: str = "",
        model: str = "gpt-4o-mini",
        vision_enabled: bool = True,
        extra_headers: dict[str, str] | None = None,
        http_post: HttpPostFn | None = None,
    ) -> None:
        self._base_url = base_url.rstrip("/")
        self._api_key = api_key
        self._model = model
        self._vision_enabled = vision_enabled
        self._extra_headers = dict(extra_headers or {})
        self._http_post = http_post or default_http_post

        self._latest_jpeg: bytes | None = None
        self._history: list[dict[str, Any]] = []
        self._queue: asyncio.Queue[ProviderEvent | None] = asyncio.Queue()

    async def send_audio(self, pcm_16k: bytes) -> None:
        # Standard Chat Completions endpoints are turn-based text/vision + tools
        _ = pcm_16k

    async def send_jpeg(self, jpeg_bytes: bytes) -> None:
        self._latest_jpeg = jpeg_bytes

    async def send_event_context(self, event: dict[str, Any]) -> None:
        prompt = format_event_prompt(event)
        if self._vision_enabled and self._latest_jpeg:
            b64_img = base64.b64encode(self._latest_jpeg).decode("ascii")
            user_content: Any = [
                {"type": "text", "text": prompt},
                {"type": "image_url", "image_url": {"url": f"data:image/jpeg;base64,{b64_img}"}},
            ]
        else:
            user_content = prompt

        self._history.append({"role": "user", "content": user_content})
        while len(self._history) > 20 and self._history[0].get("role") != "user":
            self._history.pop(0)
        if len(self._history) > 20:
            idx = len(self._history) - 20
            while idx < len(self._history) and self._history[idx].get("role") != "user":
                idx += 1
            if idx < len(self._history):
                self._history = self._history[idx:]

        headers = {"Content-Type": "application/json", **self._extra_headers}
        if self._api_key:
            headers["Authorization"] = f"Bearer {self._api_key}"

        payload = {
            "model": self._model,
            "messages": [{"role": "system", "content": SYSTEM_INSTRUCTION}, *self._history],
            "tools": get_openai_tools(),
        }

        data = await self._http_post(f"{self._base_url}/chat/completions", headers, payload)
        choices = data.get("choices") or []
        if not choices:
            return
        message = choices[0].get("message") or {}
        self._history.append(message)

        for tc in message.get("tool_calls") or []:
            fn = tc.get("function") or {}
            raw_args = fn.get("arguments", "{}")
            try:
                parsed_args = json.loads(raw_args) if isinstance(raw_args, str) else raw_args
                args = dict(parsed_args) if isinstance(parsed_args, dict) else {}
            except (json.JSONDecodeError, TypeError, ValueError):
                args = {}
            await self._queue.put(
                ToolCallEvent(
                    call_id=str(tc.get("id", "")),
                    name=str(fn.get("name", "")),
                    args=args,
                )
            )

        text = message.get("content")
        if isinstance(text, str) and text.strip():
            await self._queue.put(TextReplyEvent(text=text))

    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
        _ = name
        self._history.append(
            {
                "role": "tool",
                "tool_call_id": call_id,
                "content": json.dumps(result),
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
async def openai_compat_factory() -> AsyncIterator[AIProvider]:
    base_url = (os.getenv("AI_BASE_URL") or "https://api.openai.com/v1").strip()
    api_key = (os.getenv("AI_API_KEY") or os.getenv("OPENAI_API_KEY") or "").strip()
    model = (os.getenv("AI_MODEL") or "gpt-4o-mini").strip()
    vision_enabled = os.getenv("AI_VISION_ENABLED", "true").strip().lower() not in ("0", "false", "no")

    extra_headers: dict[str, str] = {}
    raw_headers = os.getenv("AI_EXTRA_HEADERS", "").strip()
    if raw_headers:
        extra_headers = json.loads(raw_headers)

    provider = OpenAICompatProvider(
        base_url=base_url,
        api_key=api_key,
        model=model,
        vision_enabled=vision_enabled,
        extra_headers=extra_headers,
    )
    try:
        yield provider
    finally:
        provider.close()
