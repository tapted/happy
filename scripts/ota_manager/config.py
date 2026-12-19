"""Configuration loading, URL normalization, and local OTA revision state."""

from __future__ import annotations

import json
import os
import socket
import subprocess
import threading
from dataclasses import dataclass
from typing import Any

DEFAULT_HTTP_PORT = 8032
DEFAULT_MQTT_PORT = 1883

_state_lock = threading.Lock()


@dataclass
class OtaConfig:
    broker: str
    broker_port: int = DEFAULT_MQTT_PORT
    user: str | None = None
    password: str | None = None
    http_port: int = DEFAULT_HTTP_PORT
    repo_dir: str = "."
    project_base_name: str = ""
    base_version: str = "1.0.0"
    explicit_bin: str | None = None
    explicit_project: str | None = None
    open_browser: bool = True

    @property
    def local_ip(self) -> str:
        return get_local_ip()

    @property
    def server_url(self) -> str:
        return f"http://{self.local_ip}:{self.http_port}"


def get_local_ip() -> str:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("10.255.255.255", 1))
            return s.getsockname()[0]
        except Exception:
            return "127.0.0.1"


def normalize_url(url: str | None) -> str:
    if not url:
        return ""
    u = url.strip().rstrip("/")
    if u and "://" not in u:
        u = f"http://{u}"
    return u


def get_git_hash(repo_dir: str) -> str:
    try:
        return (
            subprocess.check_output(
                ["git", "rev-parse", "--short", "HEAD"],
                cwd=repo_dir,
                stderr=subprocess.DEVNULL,
            )
            .decode("utf-8")
            .strip()
        )
    except Exception:
        return "nogit"


def load_ota_config_file(repo_dir: str, config_path: str | None = None) -> dict[str, Any]:
    path = config_path or os.path.join(repo_dir, ".ota_config.json")
    if not os.path.exists(path):
        return {}
    try:
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
            return data if isinstance(data, dict) else {}
    except Exception as exc:
        print(f"[OTA] Warning: failed to parse {path}: {exc}", flush=True)
        return {}


def load_ota_state(repo_dir: str) -> dict[str, Any]:
    state_file = os.path.join(repo_dir, ".ota_revision.json")
    if os.path.exists(state_file):
        try:
            with open(state_file, "r", encoding="utf-8") as f:
                data = json.load(f)
                if isinstance(data, dict):
                    return data
        except Exception:
            pass
    return {}


def save_ota_state(repo_dir: str, state: dict[str, Any]) -> None:
    state_file = os.path.join(repo_dir, ".ota_revision.json")
    tmp_file = f"{state_file}.tmp"
    with open(tmp_file, "w", encoding="utf-8") as f:
        json.dump(state, f, indent=2)
    os.replace(tmp_file, state_file)


def format_ota_version(base_version: str, git_hash: str, rev: int) -> str:
    base = (base_version or "1.0.0").strip()
    if git_hash and git_hash != "nogit" and git_hash not in base:
        return f"{base}-{git_hash}-r{rev}"
    return f"{base}-r{rev}"


def next_dynamic_version(repo_dir: str, base_version: str) -> str:
    """Atomically bump the local revision counter in .ota_revision.json while preserving other keys."""
    with _state_lock:
        state = load_ota_state(repo_dir)
        current_hash = get_git_hash(repo_dir)
        rev = 1
        if state.get("hash") == current_hash:
            rev = int(state.get("rev", 0)) + 1
        state["hash"] = current_hash
        state["rev"] = rev
        save_ota_state(repo_dir, state)
        return format_ota_version(base_version, current_hash, rev)


def resolve_build_ota_version(
    repo_dir: str,
    project: str,
    sha256: str,
    base_version: str,
    *,
    force_bump: bool = False,
) -> str:
    """Return the stable OTA version for a (project, sha256) build, bumping .ota_revision.json on new builds."""
    with _state_lock:
        state = load_ota_state(repo_dir)
        builds_map = state.get("builds")
        if not isinstance(builds_map, dict):
            builds_map = {}

        prev = builds_map.get(project)
        if (
            not force_bump
            and isinstance(prev, dict)
            and prev.get("sha256") == sha256
            and prev.get("version")
        ):
            return str(prev["version"])

        current_hash = get_git_hash(repo_dir)
        rev = 1
        if state.get("hash") == current_hash:
            rev = int(state.get("rev", 0)) + 1

        version = format_ota_version(base_version, current_hash, rev)
        state["hash"] = current_hash
        state["rev"] = rev
        builds_map[project] = {"sha256": sha256, "version": version}
        state["builds"] = builds_map
        save_ota_state(repo_dir, state)
        return version


def resolve_config(
    repo_dir: str,
    *,
    config_path: str | None = None,
    broker: str | None = None,
    broker_port: int | None = None,
    user: str | None = None,
    password: str | None = None,
    http_port: int | None = None,
    project_base_name: str = "",
    base_version: str = "1.0.0",
    explicit_bin: str | None = None,
    explicit_project: str | None = None,
    open_browser: bool = True,
) -> OtaConfig:
    cfg = load_ota_config_file(repo_dir, config_path)
    resolved_broker = broker or os.environ.get("OTA_BROKER") or cfg.get("broker") or ""
    resolved_port = int(
        broker_port or os.environ.get("OTA_MQTT_PORT") or cfg.get("port") or DEFAULT_MQTT_PORT
    )
    resolved_user = user or os.environ.get("OTA_USER") or cfg.get("user")
    resolved_password = password or os.environ.get("OTA_PASSWORD") or cfg.get("password")
    resolved_http_port = int(
        http_port or os.environ.get("OTA_HTTP_PORT") or cfg.get("http_port") or DEFAULT_HTTP_PORT
    )

    if not project_base_name and explicit_bin:
        project_base_name = os.path.splitext(os.path.basename(explicit_bin))[0]

    return OtaConfig(
        broker=resolved_broker,
        broker_port=resolved_port,
        user=resolved_user,
        password=resolved_password,
        http_port=resolved_http_port,
        repo_dir=os.path.abspath(repo_dir),
        project_base_name=project_base_name,
        base_version=base_version,
        explicit_bin=os.path.abspath(explicit_bin) if explicit_bin else None,
        explicit_project=explicit_project,
        open_browser=open_browser,
    )
