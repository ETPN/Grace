"""WebSocket relay bridging Node B audio/JPEG/events to any pluggable AI provider."""

from __future__ import annotations

import asyncio
import json
import logging
import os
from collections.abc import Awaitable, Callable
from typing import Any

from dotenv import load_dotenv
import websockets
from websockets.asyncio.server import ServerConnection, serve

from music import MusicController
from providers import (
    AIProvider,
    AudioChunkEvent,
    TextReplyEvent,
    ToolCallEvent,
    create_provider_session,
    resolve_provider_name,
)
from tools import translate_tool_call

load_dotenv()

logger = logging.getLogger("wannabevector.relay")

FRAME_PCM = 0x01
FRAME_JPEG = 0x02

# Backwards-compatible aliases
LiveAudioChunk = AudioChunkEvent
LiveToolCall = ToolCallEvent
LiveSessionAdapter = AIProvider


async def fallback_local_llm(context: dict[str, Any]) -> list[dict[str, Any]]:
    """Stub hook invoked when the configured AI provider is offline or unreachable.

    Replace this body with a local Ollama / llama.cpp call or set
    AI_PROVIDER=openai_compat with AI_BASE_URL=http://localhost:11434/v1.
    """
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
    """Async WebSocket server bridging Node B to any AIProvider."""

    def __init__(
        self,
        session_factory: Callable[[], Any] | None = None,
        fallback_handler: Callable[[dict[str, Any]], Awaitable[list[dict[str, Any]]]] | None = None,
        provider_name: str | None = None,
        music_factory: Callable[[Callable[[bytes], Awaitable[None]]], MusicController] | None = None,
    ) -> None:
        self._provider_name = provider_name
        self._session_factory = session_factory or (lambda: create_provider_session(self._provider_name))
        self._fallback_handler = fallback_handler or fallback_local_llm
        self._music_factory = music_factory or (lambda send_pcm: MusicController(on_pcm_chunk=send_pcm))
        self._seq = 0

    def next_seq(self) -> int:
        self._seq += 1
        return self._seq

    async def handle_client(self, websocket: ServerConnection) -> None:
        logger.info(
            "Node B connected from %s (provider=%s)",
            websocket.remote_address,
            resolve_provider_name(self._provider_name),
        )
        try:
            async with self._session_factory() as ai_session:
                await self._bridge_session(websocket, ai_session)
        except Exception as exc:
            logger.warning("AI provider unavailable (%s); entering fallback mode", exc)
            await self._fallback_loop(websocket)

    async def _bridge_session(
        self,
        websocket: ServerConnection,
        ai_session: AIProvider,
    ) -> None:
        async def send_pcm_frame(pcm_24k: bytes) -> None:
            await websocket.send(bytes([FRAME_PCM]) + pcm_24k)

        music = self._music_factory(send_pcm_frame)

        async def uplink_loop() -> None:
            async for message in websocket:
                if isinstance(message, bytes):
                    if len(message) < 2:
                        continue
                    frame_type = message[0]
                    payload = message[1:]
                    if frame_type == FRAME_PCM:
                        await ai_session.send_audio(payload)
                    elif frame_type == FRAME_JPEG:
                        await ai_session.send_jpeg(payload)
                elif isinstance(message, str):
                    try:
                        data = json.loads(message)
                    except json.JSONDecodeError:
                        continue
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
                    if data.get("t") == "evt":
                        data["seq"] = self.next_seq()
                        cmds = await self._fallback_handler(data)
                        for cmd in cmds:
                            await websocket.send(json.dumps(cmd))
        except websockets.ConnectionClosed:
            pass


async def run_server(host: str = "0.0.0.0", port: int = 8765) -> None:
    relay = RelayServer()
    async with serve(relay.handle_client, host, port):
        logger.info("WannaBeVector relay listening on ws://%s:%d", host, port)
        await asyncio.Future()


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    host = os.getenv("RELAY_HOST", "0.0.0.0")
    port = int(os.getenv("RELAY_PORT", "8765"))
    asyncio.run(run_server(host, port))
