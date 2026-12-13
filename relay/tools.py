"""Multi-provider tool declarations and Node A NDJSON command translator."""

from __future__ import annotations

import copy
import re
from typing import Any, Callable

ALLOWED_MOODS = frozenset(
    {
        "neutral",
        "happy",
        "excited",
        "love",
        "curious",
        "confused",
        "listening",
        "speaking",
        "sleepy",
        "sad",
        "frustrated",
        "hungry",
        "startled",
        "angry",
    }
)

TOOL_MOODS = [
    "neutral",
    "happy",
    "excited",
    "love",
    "curious",
    "confused",
    "sleepy",
    "sad",
    "frustrated",
    "hungry",
    "startled",
    "angry",
]

SPEED_MIN = -255
SPEED_MAX = 255
DRIVE_MS_MIN = 100
DRIVE_MS_MAX = 2000
HEAD_MIN = -20
HEAD_MAX = 45
LIFT_MIN = 0
LIFT_MAX = 90
EMOTE_MS_MIN = 500
EMOTE_MS_MAX = 5000

CANONICAL_TOOLS: list[dict[str, Any]] = [
    {
        "name": "set_expression",
        "description": "Change the robot's animated IPS eyes to match its mood.",
        "parameters": {
            "type": "object",
            "properties": {
                "mood": {
                    "type": "string",
                    "enum": list(TOOL_MOODS),
                },
                "duration_ms": {
                    "type": "integer",
                    "description": "Duration in ms (500-5000).",
                },
                "color": {
                    "type": "string",
                    "description": "Optional hex eye color like #00E5FF, #00FF66, #FFB300, or #C060FF.",
                },
            },
            "required": ["mood"],
        },
    },
    {
        "name": "move_treads",
        "description": "Drive or spin the robot using tank treads.",
        "parameters": {
            "type": "object",
            "properties": {
                "left": {"type": "integer", "description": "-255 to 255"},
                "right": {"type": "integer", "description": "-255 to 255"},
                "duration_ms": {
                    "type": "integer",
                    "description": "100 to 2000 ms",
                },
            },
            "required": ["left", "right", "duration_ms"],
        },
    },
    {
        "name": "move_head_and_lift",
        "description": "Tilt the robot's head or raise/lower its forklift arm.",
        "parameters": {
            "type": "object",
            "properties": {
                "head_deg": {
                    "type": "integer",
                    "description": "-20 (down) to 45 (up)",
                },
                "lift_deg": {
                    "type": "integer",
                    "description": "0 (down) to 90 (up)",
                },
            },
        },
    },
    {
        "name": "control_music",
        "description": (
            "Play, pause, skip, or adjust volume/output for music across Spotify, "
            "Pandora, YouTube, YouTube Music, or internet radio, switchable between "
            "the robot's built-in speaker and PC/room speakers."
        ),
        "parameters": {
            "type": "object",
            "properties": {
                "action": {
                    "type": "string",
                    "enum": [
                        "play",
                        "pause",
                        "resume",
                        "stop",
                        "next",
                        "previous",
                        "set_output",
                        "set_volume",
                    ],
                },
                "query": {
                    "type": "string",
                    "description": "Song, artist, station, or direct stream URL.",
                },
                "source": {
                    "type": "string",
                    "enum": [
                        "auto",
                        "youtube",
                        "ytmusic",
                        "spotify",
                        "pandora",
                        "radio",
                        "pc",
                    ],
                },
                "output": {
                    "type": "string",
                    "enum": ["robot", "pc"],
                },
                "volume": {
                    "type": "integer",
                    "description": "Volume 0 to 100.",
                },
            },
            "required": ["action"],
        },
    },
]


def _uppercase_schema_types(node: Any) -> Any:
    if isinstance(node, dict):
        out = {}
        for k, v in node.items():
            if k == "type" and isinstance(v, str):
                out[k] = v.upper()
            else:
                out[k] = _uppercase_schema_types(v)
        return out
    if isinstance(node, list):
        return [_uppercase_schema_types(item) for item in node]
    return node


ROBOT_TOOLS: list[dict[str, Any]] = [
    {"function_declarations": _uppercase_schema_types(CANONICAL_TOOLS)}
]


def get_gemini_tools() -> list[dict[str, Any]]:
    """Return tool declarations formatted for Google Gemini Live API."""
    return copy.deepcopy(ROBOT_TOOLS)


def get_openai_tools() -> list[dict[str, Any]]:
    """Return tool declarations formatted for OpenAI-compatible Chat Completions."""
    return [
        {
            "type": "function",
            "function": {
                "name": tool["name"],
                "description": tool["description"],
                "parameters": copy.deepcopy(tool["parameters"]),
            },
        }
        for tool in CANONICAL_TOOLS
    ]


def get_openai_realtime_tools() -> list[dict[str, Any]]:
    """Return tool declarations formatted for the OpenAI Realtime API."""
    return [
        {
            "type": "function",
            "name": tool["name"],
            "description": tool["description"],
            "parameters": copy.deepcopy(tool["parameters"]),
        }
        for tool in CANONICAL_TOOLS
    ]


def get_anthropic_tools() -> list[dict[str, Any]]:
    """Return tool declarations formatted for the Anthropic Messages API."""
    return [
        {
            "name": tool["name"],
            "description": tool["description"],
            "input_schema": copy.deepcopy(tool["parameters"]),
        }
        for tool in CANONICAL_TOOLS
    ]


_HEX_RE = re.compile(r"^#?[0-9A-Fa-f]{6}$")


def normalize_hex_color(color: str) -> str:
    """Validate and normalize a 24-bit RGB hex color to #RRGGBB."""
    raw = str(color).strip()
    if not _HEX_RE.match(raw):
        raise ValueError(f"Invalid hex color: {color}")
    if not raw.startswith("#"):
        raw = f"#{raw}"
    return raw.upper()


def _clamp(value: int, low: int, high: int) -> int:
    return max(low, min(high, int(value)))


def translate_tool_call(
    name: str,
    args: dict[str, Any],
    next_seq: Callable[[], int],
) -> list[dict[str, Any]]:
    """Translate any AI tool call into clamped Node A NDJSON command dicts."""
    if name == "set_expression":
        mood = str(args.get("mood", "neutral")).lower()
        if mood not in ALLOWED_MOODS:
            raise ValueError(f"Unsupported mood: {mood}")
        cmd: dict[str, Any] = {
            "t": "cmd",
            "seq": next_seq(),
            "op": "emote",
            "val": mood,
        }
        if "duration_ms" in args and args["duration_ms"] is not None:
            cmd["ms"] = _clamp(args["duration_ms"], EMOTE_MS_MIN, EMOTE_MS_MAX)
        if "color" in args and args["color"] is not None and str(args["color"]).strip():
            cmd["color"] = normalize_hex_color(str(args["color"]))
        return [cmd]

    if name == "move_treads":
        left = _clamp(args.get("left", 0), SPEED_MIN, SPEED_MAX)
        right = _clamp(args.get("right", 0), SPEED_MIN, SPEED_MAX)
        ms = _clamp(args.get("duration_ms", 200), DRIVE_MS_MIN, DRIVE_MS_MAX)
        return [
            {
                "t": "cmd",
                "seq": next_seq(),
                "op": "drive",
                "l": left,
                "r": right,
                "ms": ms,
            }
        ]

    if name == "move_head_and_lift":
        commands: list[dict[str, Any]] = []
        if "head_deg" in args and args["head_deg"] is not None:
            commands.append(
                {
                    "t": "cmd",
                    "seq": next_seq(),
                    "op": "head",
                    "deg": _clamp(args["head_deg"], HEAD_MIN, HEAD_MAX),
                }
            )
        if "lift_deg" in args and args["lift_deg"] is not None:
            commands.append(
                {
                    "t": "cmd",
                    "seq": next_seq(),
                    "op": "lift",
                    "deg": _clamp(args["lift_deg"], LIFT_MIN, LIFT_MAX),
                }
            )
        return commands

    raise ValueError(f"Unknown tool: {name}")
