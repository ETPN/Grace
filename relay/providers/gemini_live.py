"""Google Gemini Live API provider adapter."""

from __future__ import annotations

import os
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from typing import Any

from tools import get_gemini_tools

from .base import (
    AIProvider,
    AudioChunkEvent,
    ProviderEvent,
    SYSTEM_INSTRUCTION,
    ToolCallEvent,
    format_event_prompt,
)

DEFAULT_GEMINI_MODEL = "gemini-2.5-flash-native-audio-preview-12-2025"


class GeminiLiveProvider:
    """Thin wrapper around google-genai AsyncSession."""

    def __init__(self, session: Any) -> None:
        self._session = session

    async def send_audio(self, pcm_16k: bytes) -> None:
        from google.genai import types

        await self._session.send_realtime_input(
            audio=types.Blob(data=pcm_16k, mime_type="audio/pcm;rate=16000")
        )

    async def send_jpeg(self, jpeg_bytes: bytes) -> None:
        from google.genai import types

        await self._session.send_realtime_input(
            video=types.Blob(data=jpeg_bytes, mime_type="image/jpeg")
        )

    async def send_event_context(self, event: dict[str, Any]) -> None:
        from google.genai import types

        prompt = format_event_prompt(event)
        await self._session.send_client_content(
            turns=types.Content(role="user", parts=[types.Part.from_text(text=prompt)]),
            turn_complete=True,
        )

    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
        from google.genai import types

        await self._session.send_tool_response(
            function_responses=[
                types.FunctionResponse(id=call_id, name=name, response=result)
            ]
        )

    async def receive_events(self) -> AsyncIterator[ProviderEvent]:
        while True:
            had_turn_data = False
            async for response in self._session.receive():
                had_turn_data = True
                server_content = getattr(response, "server_content", None)
                if server_content is not None:
                    model_turn = getattr(server_content, "model_turn", None)
                    if model_turn is not None:
                        for part in getattr(model_turn, "parts", []) or []:
                            inline = getattr(part, "inline_data", None)
                            if inline is not None and getattr(inline, "data", None):
                                yield AudioChunkEvent(data=inline.data)

                tool_call = getattr(response, "tool_call", None)
                if tool_call is not None:
                    for fc in getattr(tool_call, "function_calls", []) or []:
                        yield ToolCallEvent(
                            call_id=getattr(fc, "id", "") or "",
                            name=getattr(fc, "name", ""),
                            args=dict(getattr(fc, "args", None) or {}),
                        )
            if not had_turn_data:
                break


@asynccontextmanager
async def gemini_live_factory() -> AsyncIterator[AIProvider]:
    api_key = (os.getenv("GEMINI_API_KEY") or os.getenv("AI_API_KEY") or "").strip()
    if not api_key or api_key == "your_api_key_here":
        raise RuntimeError("GEMINI_API_KEY (or AI_API_KEY) is not configured")

    from google import genai
    from google.genai import types

    model = os.getenv("GEMINI_LIVE_MODEL") or os.getenv("AI_MODEL") or DEFAULT_GEMINI_MODEL
    client = genai.Client(api_key=api_key)
    config = types.LiveConnectConfig(
        response_modalities=[types.Modality.AUDIO],
        tools=get_gemini_tools(),
        system_instruction=types.Content(
            parts=[types.Part.from_text(text=SYSTEM_INSTRUCTION)]
        ),
    )
    async with client.aio.live.connect(model=model, config=config) as session:
        yield GeminiLiveProvider(session)
