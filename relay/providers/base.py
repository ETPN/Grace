"""Base protocol and shared helpers for pluggable AI providers."""

from __future__ import annotations

import json
from collections.abc import AsyncIterator
from dataclasses import dataclass
from typing import Any, Protocol

SYSTEM_INSTRUCTION = (
    "You are Grace, a tiny, clever desktop robot named in honor of U.S. Navy Rear Admiral Grace Hopper, "
    "with animated eyes, a mood LED bar, and expressive reactions. Respond concisely, warmly, and playfully. "
    "Use set_expression, move_treads, move_head_and_lift, and control_music to react. "
    "Never drive if a CLIFF or PICKED_UP safety event just occurred."
)


@dataclass
class AudioChunkEvent:
    data: bytes


@dataclass
class ToolCallEvent:
    call_id: str
    name: str
    args: dict[str, Any]


@dataclass
class TextReplyEvent:
    text: str


ProviderEvent = AudioChunkEvent | ToolCallEvent | TextReplyEvent


def format_event_prompt(event: dict[str, Any]) -> str:
    """Convert a Node A JSON event into a concise natural-language turn."""
    ev = event.get("ev", "UNKNOWN")
    if ev == "CLIFF":
        return f"[ROBOT EVENT] Cliff sensor triggered (mask={event.get('mask', 0)}). Safety stopped treads."
    if ev == "PICKED_UP":
        state = "picked up off the desk" if event.get("val") else "placed back down on the desk"
        return f"[ROBOT EVENT] You were just {state}."
    if ev == "PETTED":
        return f"[ROBOT EVENT] Your head was just petted for {event.get('ms', 0)} ms."
    if ev == "OBSTACLE":
        return f"[ROBOT EVENT] Obstacle detected {event.get('mm', 0)} mm ahead."
    return f"[ROBOT EVENT] {json.dumps(event)}"


class AIProvider(Protocol):
    """Protocol implemented by every AI backend adapter."""

    async def send_audio(self, pcm_16k: bytes) -> None: ...
    async def send_jpeg(self, jpeg_bytes: bytes) -> None: ...
    async def send_event_context(self, event: dict[str, Any]) -> None: ...
    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None: ...
    def receive_events(self) -> AsyncIterator[ProviderEvent]: ...
