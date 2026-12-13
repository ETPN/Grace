"""WebSocket relay bridging Node B audio/JPEG/events to Gemini Live API."""

from __future__ import annotations

import asyncio
import json
import logging
import os
from collections.abc import AsyncIterator, Awaitable, Callable
from contextlib import asynccontextmanager
from dataclasses import dataclass
from typing import Any, Protocol

from dotenv import load_dotenv
from google import genai
from google.genai import types
import websockets
from websockets.asyncio.server import ServerConnection, serve

from tools import ROBOT_TOOLS, translate_tool_call

load_dotenv()

logger = logging.getLogger("wannabevector.relay")

FRAME_PCM = 0x01
FRAME_JPEG = 0x02

DEFAULT_MODEL = "gemini-2.5-flash-native-audio-preview-12-2025"

SYSTEM_INSTRUCTION = (
    "You are Vector, a tiny desktop robot with animated cyan eyes, tank treads, "
    "a tilting head, and a forklift arm. Respond concisely, warmly, and playfully. "
    "Use set_expression, move_treads, and move_head_and_lift to react physically. "
    "Never drive if a CLIFF or PICKED_UP safety event just occurred."
)


@dataclass
class LiveToolCall:
    call_id: str
    name: str
    args: dict[str, Any]


@dataclass
class LiveAudioChunk:
    data: bytes


LiveEvent = LiveAudioChunk | LiveToolCall


class LiveSessionAdapter(Protocol):
    async def send_audio(self, pcm_16k: bytes) -> None: ...
    async def send_jpeg(self, jpeg_bytes: bytes) -> None: ...
    async def send_event_context(self, event: dict[str, Any]) -> None: ...
    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None: ...
    def receive_events(self) -> AsyncIterator[LiveEvent]: ...


async def fallback_local_llm(context: dict[str, Any]) -> list[dict[str, Any]]:
    """Stub hook invoked when Gemini Live API is missing or unreachable.

    Replace this body with a local Ollama / llama.cpp call when offline.
    """
    logger.warning("Gemini Live unavailable; fallback_local_llm triggered for %s", context.get("ev", context.get("type")))
    ev = context.get("ev")
    if ev == "PETTED":
        return [{"t": "cmd", "seq": context.get("seq", 0), "op": "emote", "val": "happy", "ms": 2000}]
    if ev in ("CLIFF", "PICKED_UP"):
        return [{"t": "cmd", "seq": context.get("seq", 0), "op": "emote", "val": "startled", "ms": 1500}]
    return []


def format_event_prompt(event: dict[str, Any]) -> str:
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


class GeminiLiveSession:
    """Thin wrapper around google-genai AsyncSession for Live API."""

    def __init__(self, session: Any) -> None:
        self._session = session

    async def send_audio(self, pcm_16k: bytes) -> None:
        await self._session.send_realtime_input(
            audio=types.Blob(data=pcm_16k, mime_type="audio/pcm;rate=16000")
        )

    async def send_jpeg(self, jpeg_bytes: bytes) -> None:
        await self._session.send_realtime_input(
            video=types.Blob(data=jpeg_bytes, mime_type="image/jpeg")
        )

    async def send_event_context(self, event: dict[str, Any]) -> None:
        prompt = format_event_prompt(event)
        await self._session.send_client_content(
            turns=types.Content(role="user", parts=[types.Part.from_text(text=prompt)]),
            turn_complete=True,
        )

    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
        await self._session.send_tool_response(
            function_responses=[
                types.FunctionResponse(id=call_id, name=name, response=result)
            ]
        )

    async def receive_events(self) -> AsyncIterator[LiveEvent]:
        async for response in self._session.receive():
            server_content = getattr(response, "server_content", None)
            if server_content is not None:
                model_turn = getattr(server_content, "model_turn", None)
                if model_turn is not None:
                    for part in getattr(model_turn, "parts", []) or []:
                        inline = getattr(part, "inline_data", None)
                        if inline is not None and getattr(inline, "data", None):
                            yield LiveAudioChunk(data=inline.data)

            tool_call = getattr(response, "tool_call", None)
            if tool_call is not None:
                for fc in getattr(tool_call, "function_calls", []) or []:
                    yield LiveToolCall(
                        call_id=getattr(fc, "id", "") or "",
                        name=getattr(fc, "name", ""),
                        args=dict(getattr(fc, "args", None) or {}),
                    )


@asynccontextmanager
async def default_gemini_session_factory() -> AsyncIterator[LiveSessionAdapter]:
    api_key = os.getenv("GEMINI_API_KEY", "").strip()
    if not api_key or api_key == "your_api_key_here":
        raise RuntimeError("GEMINI_API_KEY is not configured")

    model = os.getenv("GEMINI_LIVE_MODEL", DEFAULT_MODEL)
    client = genai.Client(api_key=api_key)
    config = types.LiveConnectConfig(
        response_modalities=[types.Modality.AUDIO],
        tools=ROBOT_TOOLS,
        system_instruction=types.Content(
            parts=[types.Part.from_text(text=SYSTEM_INSTRUCTION)]
        ),
    )
    async with client.aio.live.connect(model=model, config=config) as session:
        yield GeminiLiveSession(session)


class RelayServer:
    """Async WebSocket server bridging Node B to a LiveSessionAdapter."""

    def __init__(
        self,
        session_factory: Callable[[], Any] | None = None,
        fallback_handler: Callable[[dict[str, Any]], Awaitable[list[dict[str, Any]]]] | None = None,
    ) -> None:
        self._session_factory = session_factory or default_gemini_session_factory
        self._fallback_handler = fallback_handler or fallback_local_llm
        self._seq = 0

    def next_seq(self) -> int:
        self._seq += 1
        return self._seq

    async def handle_client(self, websocket: ServerConnection) -> None:
        logger.info("Node B connected from %s", websocket.remote_address)
        try:
            async with self._session_factory() as live_session:
                await self._bridge_session(websocket, live_session)
        except Exception as exc:
            logger.warning("Live session unavailable (%s); entering fallback mode", exc)
            await self._fallback_loop(websocket)

    async def _bridge_session(
        self,
        websocket: ServerConnection,
        live_session: LiveSessionAdapter,
    ) -> None:
        async def uplink_loop() -> None:
            async for message in websocket:
                if isinstance(message, bytes):
                    if len(message) < 2:
                        continue
                    frame_type = message[0]
                    payload = message[1:]
                    if frame_type == FRAME_PCM:
                        await live_session.send_audio(payload)
                    elif frame_type == FRAME_JPEG:
                        await live_session.send_jpeg(payload)
                elif isinstance(message, str):
                    try:
                        data = json.loads(message)
                    except json.JSONDecodeError:
                        continue
                    if data.get("t") == "evt":
                        await live_session.send_event_context(data)

        async def downlink_loop() -> None:
            async for event in live_session.receive_events():
                if isinstance(event, LiveAudioChunk):
                    await websocket.send(bytes([FRAME_PCM]) + event.data)
                elif isinstance(event, LiveToolCall):
                    try:
                        cmds = translate_tool_call(event.name, event.args, self.next_seq)
                        for cmd in cmds:
                            await websocket.send(json.dumps(cmd))
                        await live_session.send_tool_response(
                            event.call_id, event.name, {"status": "ok", "dispatched": len(cmds)}
                        )
                    except ValueError as err:
                        await live_session.send_tool_response(
                            event.call_id, event.name, {"status": "error", "error": str(err)}
                        )

        up_task = asyncio.create_task(uplink_loop())
        down_task = asyncio.create_task(downlink_loop())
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
