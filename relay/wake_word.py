"""Pluggable wake-word gate ('Hey Grace') for Node B 16 kHz PCM audio."""

from __future__ import annotations

import os
import struct
import time
from collections.abc import Callable
from typing import Any


def _pcm_rms(pcm_16k: bytes) -> float:
    n = len(pcm_16k) // 2
    if n == 0:
        return 0.0
    samples = struct.unpack(f"<{n}h", pcm_16k[: n * 2])
    return (sum(s * s for s in samples) / n) ** 0.5


class WakeWordGate:
    """Gates uplink PCM frames until 'Hey Grace' (or manual/clap wake) opens a window."""

    def __init__(
        self,
        *,
        enabled: bool = False,
        phrase: str = "hey grace",
        window_s: float = 10.0,
        model_path: str = "",
        threshold: float = 0.5,
        detector: Callable[[bytes], bool] | None = None,
        clock: Callable[[], float] = time.monotonic,
    ) -> None:
        self.enabled = enabled
        self.phrase = (phrase or "hey grace").strip()
        self.window_s = max(2.0, float(window_s))
        self.model_path = (model_path or "").strip()
        self.threshold = float(threshold)
        self._custom_detector = detector
        self._clock = clock
        self._awake_until = 0.0
        self._oww_model: Any = None
        self._backend = "custom" if detector is not None else "manual_or_clap"
        if detector is None and self.model_path:
            self._init_openwakeword()

    @classmethod
    def from_env(cls) -> WakeWordGate:
        enabled = os.getenv("WAKE_WORD_ENABLED", "false").strip().lower() in ("1", "true", "yes", "on")
        phrase = os.getenv("WAKE_WORD_PHRASE", "hey grace").strip() or "hey grace"
        try:
            window_s = float(os.getenv("WAKE_WORD_WINDOW_S", "10.0"))
        except ValueError:
            window_s = 10.0
        model_path = os.getenv("WAKE_WORD_MODEL_PATH", "").strip()
        try:
            threshold = float(os.getenv("WAKE_WORD_THRESHOLD", "0.5"))
        except ValueError:
            threshold = 0.5
        return cls(
            enabled=enabled,
            phrase=phrase,
            window_s=window_s,
            model_path=model_path,
            threshold=threshold,
        )

    def _init_openwakeword(self) -> None:
        try:
            from openwakeword.model import Model  # type: ignore[import-not-found]

            self._oww_model = Model(wakeword_models=[self.model_path])
            self._backend = "openwakeword"
        except Exception:
            self._oww_model = None
            self._backend = "manual_or_clap"

    @property
    def is_awake(self) -> bool:
        return self._clock() < self._awake_until

    def wake_now(self) -> None:
        self._awake_until = self._clock() + self.window_s

    def reset(self) -> None:
        self._awake_until = 0.0

    def _detect(self, pcm_16k: bytes) -> bool:
        if self._custom_detector is not None:
            return bool(self._custom_detector(pcm_16k))
        if self._oww_model is not None:
            try:
                import numpy as np  # type: ignore[import-not-found]

                even_len = len(pcm_16k) & ~1
                if even_len == 0:
                    return False
                arr = np.frombuffer(pcm_16k[:even_len], dtype=np.int16)
                scores = self._oww_model.predict(arr)
                return any(float(v) >= self.threshold for v in scores.values())
            except Exception:
                return False
        return False

    def process_pcm(self, pcm_16k: bytes) -> tuple[bool, bool]:
        """Return (should_forward, just_woke) for an incoming 16 kHz PCM chunk."""
        if not self.enabled:
            return True, False
        now = self._clock()
        if now < self._awake_until:
            if _pcm_rms(pcm_16k) > 500.0:
                self._awake_until = max(self._awake_until, now + min(self.window_s, 4.0))
            return True, False
        if self._detect(pcm_16k):
            self.wake_now()
            return True, True
        return False, False

    def get_status(self) -> dict[str, Any]:
        return {
            "enabled": self.enabled,
            "phrase": self.phrase,
            "awake": self.is_awake,
            "backend": self._backend,
            "window_s": self.window_s,
        }
