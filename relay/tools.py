"""Gemini Live tool declarations and Node A NDJSON command translator."""

from __future__ import annotations

from typing import Any, Callable

ALLOWED_MOODS = frozenset(
    {
        "neutral",
        "happy",
        "curious",
        "listening",
        "speaking",
        "sleepy",
        "startled",
        "angry",
    }
)

TOOL_MOODS = ["neutral", "happy", "curious", "sleepy", "startled", "angry"]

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

ROBOT_TOOLS: list[dict[str, Any]] = [
    {
        "function_declarations": [
            {
                "name": "set_expression",
                "description": "Change the robot's animated IPS eyes to match its mood.",
                "parameters": {
                    "type": "OBJECT",
                    "properties": {
                        "mood": {
                            "type": "STRING",
                            "enum": TOOL_MOODS,
                        },
                        "duration_ms": {
                            "type": "INTEGER",
                            "description": "Duration in ms (500-5000).",
                        },
                    },
                    "required": ["mood"],
                },
            },
            {
                "name": "move_treads",
                "description": "Drive or spin the robot using tank treads.",
                "parameters": {
                    "type": "OBJECT",
                    "properties": {
                        "left": {"type": "INTEGER", "description": "-255 to 255"},
                        "right": {"type": "INTEGER", "description": "-255 to 255"},
                        "duration_ms": {
                            "type": "INTEGER",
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
                    "type": "OBJECT",
                    "properties": {
                        "head_deg": {
                            "type": "INTEGER",
                            "description": "-20 (down) to 45 (up)",
                        },
                        "lift_deg": {
                            "type": "INTEGER",
                            "description": "0 (down) to 90 (up)",
                        },
                    },
                },
            },
        ]
    }
]


def _clamp(value: int, low: int, high: int) -> int:
    return max(low, min(high, int(value)))


def translate_tool_call(
    name: str,
    args: dict[str, Any],
    next_seq: Callable[[], int],
) -> list[dict[str, Any]]:
    """Translate a Gemini Live tool call into clamped Node A NDJSON command dicts."""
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
