"""Pluggable AI provider registry for WannaBeVector relay."""

from __future__ import annotations

import os
from collections.abc import AsyncIterator, Callable
from contextlib import AbstractAsyncContextManager
from typing import Any

from .anthropic_api import anthropic_factory
from .base import AIProvider, AudioChunkEvent, ProviderEvent, TextReplyEvent, ToolCallEvent
from .gemini_live import gemini_live_factory
from .openai_compat import openai_compat_factory
from .openai_realtime import openai_realtime_factory

ProviderFactory = Callable[[], AbstractAsyncContextManager[AIProvider]]

PROVIDER_REGISTRY: dict[str, ProviderFactory] = {
    "gemini_live": gemini_live_factory,
    "openai_realtime": openai_realtime_factory,
    "openai_compat": openai_compat_factory,
    "anthropic": anthropic_factory,
}


def register_provider(name: str, factory: ProviderFactory) -> None:
    """Register a custom AI provider factory by name."""
    key = name.strip().lower()
    if not key:
        raise ValueError("Provider name cannot be empty")
    PROVIDER_REGISTRY[key] = factory


def list_providers() -> list[str]:
    """Return sorted names of all registered AI providers."""
    return sorted(PROVIDER_REGISTRY.keys())


def resolve_provider_name(explicit: str | None = None) -> str:
    """Determine which AI provider to use from explicit arg or environment."""
    if explicit:
        return explicit.strip().lower()
    env_provider = os.getenv("AI_PROVIDER", "").strip().lower()
    if env_provider:
        return env_provider
    if os.getenv("AI_BASE_URL", "").strip() and not os.getenv("GEMINI_API_KEY", "").strip():
        return "openai_compat"
    return "gemini_live"


def create_provider_session(provider_name: str | None = None) -> AbstractAsyncContextManager[AIProvider]:
    """Create an async context manager yielding an initialized AIProvider."""
    name = resolve_provider_name(provider_name)
    if name == "offline":
        raise RuntimeError("Offline mode selected via AI_PROVIDER=offline")
    if name not in PROVIDER_REGISTRY:
        available = ", ".join(list_providers())
        raise ValueError(f"Unknown AI_PROVIDER '{name}'. Available: {available}")
    return PROVIDER_REGISTRY[name]()


__all__ = [
    "AIProvider",
    "AudioChunkEvent",
    "PROVIDER_REGISTRY",
    "ProviderEvent",
    "ProviderFactory",
    "TextReplyEvent",
    "ToolCallEvent",
    "create_provider_session",
    "list_providers",
    "register_provider",
    "resolve_provider_name",
]
