"""OAuth sign-in flows for YouTube Music (TV device flow) and Spotify."""

from __future__ import annotations

import asyncio
import json
import os
import secrets
import time
import urllib.error
import urllib.parse
import urllib.request
from collections.abc import Awaitable, Callable
from pathlib import Path
from typing import Any

YTMUSIC_DEVICE_URL = "https://oauth2.googleapis.com/device/code"
YTMUSIC_TOKEN_URL = "https://oauth2.googleapis.com/token"
YTMUSIC_SCOPE = "https://www.googleapis.com/auth/youtube.readonly"

SPOTIFY_AUTH_URL = "https://accounts.spotify.com/authorize"
SPOTIFY_TOKEN_URL = "https://accounts.spotify.com/api/token"
SPOTIFY_SCOPES = (
    "user-read-playback-state user-modify-playback-state "
    "user-read-currently-playing playlist-read-private"
)

HttpPostFn = Callable[[str, dict[str, str], dict[str, str] | None], Awaitable[tuple[int, dict[str, Any]]]]


async def default_http_post_form(
    url: str,
    form_data: dict[str, str],
    headers: dict[str, str] | None = None,
) -> tuple[int, dict[str, Any]]:
    """POST application/x-www-form-urlencoded via stdlib urllib in a worker thread."""
    encoded = urllib.parse.urlencode(form_data).encode("utf-8")
    req_headers = {"Content-Type": "application/x-www-form-urlencoded", **(headers or {})}

    def _do_post() -> tuple[int, dict[str, Any]]:
        req = urllib.request.Request(url, data=encoded, headers=req_headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=15) as resp:
                raw = resp.read().decode("utf-8", errors="replace")
                try:
                    return int(resp.status), json.loads(raw) if raw else {}
                except json.JSONDecodeError as exc:
                    raise OSError(f"Invalid JSON response from {url}") from exc
        except urllib.error.HTTPError as err:
            raw = err.read().decode("utf-8", errors="replace")
            try:
                body = json.loads(raw) if raw else {}
            except json.JSONDecodeError:
                body = {"error": raw or str(err)}
            return int(err.code), body

    return await asyncio.to_thread(_do_post)


class MusicAuthManager:
    """Manages OAuth login tokens for YouTube Music and Spotify on the Relay PC."""

    def __init__(
        self,
        data_dir: Path,
        http_post: HttpPostFn | None = None,
    ) -> None:
        self._data_dir = Path(data_dir)
        self._http_post = http_post or default_http_post_form
        self._yt_token_path = self._data_dir / ".ytmusic_oauth.json"
        self._sp_token_path = self._data_dir / ".spotify_oauth.json"
        self._pending_yt: dict[str, Any] | None = None
        self._pending_sp_state: str | None = None
        self._pending_sp_state_expires: float = 0.0

    def _write_json(self, path: Path, data: dict[str, Any]) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(data, indent=2), encoding="utf-8")
        if os.name != "nt":
            try:
                os.chmod(path, 0o600)
            except OSError:
                pass

    def get_status(self) -> dict[str, Any]:
        """Return masked connection & configuration state without ever exposing tokens/secrets."""
        return {
            "ytmusic_connected": self._yt_token_path.exists(),
            "ytmusic_client_configured": bool(os.getenv("YTMUSIC_CLIENT_ID", "").strip()),
            "ytmusic_pending_code": (self._pending_yt or {}).get("user_code", ""),
            "ytmusic_verification_url": (self._pending_yt or {}).get("verification_url", ""),
            "spotify_connected": self._sp_token_path.exists(),
            "spotify_client_configured": bool(os.getenv("SPOTIFY_CLIENT_ID", "").strip()),
        }

    async def start_ytmusic_device_login(
        self,
        client_id: str = "",
        client_secret: str = "",
    ) -> dict[str, Any]:
        """Start Google TV-style OAuth device flow for YouTube Music / YouTube Premium."""
        cid = client_id.strip() or os.getenv("YTMUSIC_CLIENT_ID", "").strip()
        csec = client_secret.strip() or os.getenv("YTMUSIC_CLIENT_SECRET", "").strip()
        if not cid or not csec:
            raise ValueError(
                "Set YTMUSIC_CLIENT_ID and YTMUSIC_CLIENT_SECRET (Google Cloud OAuth 'TVs and Limited Input devices' client) first."
            )

        status, body = await self._http_post(
            YTMUSIC_DEVICE_URL,
            {"client_id": cid, "scope": YTMUSIC_SCOPE},
            None,
        )
        if status >= 400 or "device_code" not in body or "user_code" not in body:
            err = body.get("error_description") or body.get("error") or "Failed to start YouTube Music sign-in"
            raise ValueError(str(err))

        verification_url = str(body.get("verification_url") or "https://www.google.com/device")
        self._pending_yt = {
            "device_code": str(body["device_code"]),
            "user_code": str(body["user_code"]),
            "verification_url": verification_url,
            "interval": int(body.get("interval", 5)),
            "client_id": cid,
            "client_secret": csec,
        }
        return {
            "status": "pending",
            "user_code": self._pending_yt["user_code"],
            "verification_url": verification_url,
            "expires_in": int(body.get("expires_in", 1800)),
            "interval": self._pending_yt["interval"],
        }

    async def poll_ytmusic_device_login(self) -> dict[str, Any]:
        """Poll Google token endpoint once for device-code authorization completion."""
        if self._yt_token_path.exists():
            return {"status": "connected"}
        if not self._pending_yt:
            return {"status": "idle"}

        pending = self._pending_yt
        status, body = await self._http_post(
            YTMUSIC_TOKEN_URL,
            {
                "client_id": pending["client_id"],
                "client_secret": pending["client_secret"],
                "device_code": pending["device_code"],
                "grant_type": "urn:ietf:params:oauth:grant-type:device_code",
            },
            None,
        )
        if status == 200 and body.get("access_token"):
            self._write_json(self._yt_token_path, body)
            self._pending_yt = None
            return {"status": "connected"}

        err = str(body.get("error", ""))
        if err in ("authorization_pending", "slow_down"):
            return {"status": "pending"}

        self._pending_yt = None
        return {
            "status": "error",
            "error": str(body.get("error_description") or err or "Authorization failed"),
        }

    def disconnect_ytmusic(self) -> dict[str, Any]:
        self._pending_yt = None
        if self._yt_token_path.exists():
            self._yt_token_path.unlink()
        return {"status": "disconnected"}

    def start_spotify_login(
        self,
        client_id: str = "",
        client_secret: str = "",
        redirect_uri: str = "",
    ) -> dict[str, Any]:
        """Create a Spotify OAuth authorization URL with CSRF state."""
        cid = client_id.strip() or os.getenv("SPOTIFY_CLIENT_ID", "").strip()
        csec = client_secret.strip() or os.getenv("SPOTIFY_CLIENT_SECRET", "").strip()
        if not cid or not csec:
            raise ValueError(
                "Set SPOTIFY_CLIENT_ID and SPOTIFY_CLIENT_SECRET (from developer.spotify.com/dashboard) first."
            )

        redir = (
            redirect_uri.strip()
            or os.getenv("SPOTIFY_REDIRECT_URI", "").strip()
            or "http://localhost:8080/api/music/auth/spotify/callback"
        )
        state = secrets.token_urlsafe(16)
        self._pending_sp_state = state
        self._pending_sp_state_expires = time.monotonic() + 600.0
        params = urllib.parse.urlencode(
            {
                "client_id": cid,
                "response_type": "code",
                "redirect_uri": redir,
                "scope": SPOTIFY_SCOPES,
                "state": state,
                "show_dialog": "true",
            }
        )
        return {"status": "redirect", "auth_url": f"{SPOTIFY_AUTH_URL}?{params}"}

    async def exchange_spotify_code(
        self,
        code: str,
        state: str,
        redirect_uri: str = "",
    ) -> dict[str, Any]:
        """Exchange Spotify OAuth authorization code for access/refresh tokens."""
        if not code.strip():
            raise ValueError("Missing Spotify authorization code")
        if (
            not self._pending_sp_state
            or time.monotonic() > self._pending_sp_state_expires
            or not secrets.compare_digest(state, self._pending_sp_state)
        ):
            if self._pending_sp_state and time.monotonic() > self._pending_sp_state_expires:
                self._pending_sp_state = None
                self._pending_sp_state_expires = 0.0
            raise ValueError("Invalid Spotify OAuth state")
        self._pending_sp_state = None
        self._pending_sp_state_expires = 0.0

        cid = os.getenv("SPOTIFY_CLIENT_ID", "").strip()
        csec = os.getenv("SPOTIFY_CLIENT_SECRET", "").strip()
        if not cid or not csec:
            raise ValueError("SPOTIFY_CLIENT_ID / SPOTIFY_CLIENT_SECRET not configured")

        redir = (
            redirect_uri.strip()
            or os.getenv("SPOTIFY_REDIRECT_URI", "").strip()
            or "http://localhost:8080/api/music/auth/spotify/callback"
        )
        status, body = await self._http_post(
            SPOTIFY_TOKEN_URL,
            {
                "grant_type": "authorization_code",
                "code": code.strip(),
                "redirect_uri": redir,
                "client_id": cid,
                "client_secret": csec,
            },
            None,
        )
        if status >= 400 or not body.get("access_token"):
            err = body.get("error_description") or body.get("error") or "Spotify token exchange failed"
            raise ValueError(str(err))

        self._write_json(self._sp_token_path, body)
        return {"status": "connected"}

    def disconnect_spotify(self) -> dict[str, Any]:
        self._pending_sp_state = None
        self._pending_sp_state_expires = 0.0
        if self._sp_token_path.exists():
            self._sp_token_path.unlink()
        return {"status": "disconnected"}
