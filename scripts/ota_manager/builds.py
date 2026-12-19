"""Multi-preset firmware build discovery, ESP32 app_desc header parsing, and mtime watching."""

from __future__ import annotations

import hashlib
import json
import os
import struct
import threading
import time
from dataclasses import asdict, dataclass
from typing import Any, Callable

from .config import resolve_build_ota_version

# ESP-IDF esp_app_desc_t lives immediately after esp_image_header_t (24B) + esp_image_segment_header_t (8B) = 0x20.
ESP_APP_DESC_OFFSET = 0x20
ESP_APP_DESC_MAGIC = 0xABCD5432
ESP_APP_DESC_FMT = "<II8s32s32s16s16s32s"
ESP_APP_DESC_SIZE = struct.calcsize(ESP_APP_DESC_FMT)


@dataclass
class AppDesc:
    version: str = ""
    project_name: str = ""
    compile_time: str = ""
    compile_date: str = ""
    idf_ver: str = ""


@dataclass
class BuildArtifact:
    project: str
    bin_path: str
    bin_filename: str
    preset: str | None = None
    display_name: str = ""
    exists: bool = False
    size_bytes: int = 0
    mtime: float = 0.0
    sha256_short: str = ""
    ota_version: str = ""
    app_version: str = ""
    app_project_name: str = ""
    compile_date: str = ""
    compile_time: str = ""
    idf_ver: str = ""

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


def _cstr(raw: bytes) -> str:
    return raw.split(b"\x00", 1)[0].decode("utf-8", errors="replace").strip()


def parse_esp_app_desc(bin_path: str) -> AppDesc | None:
    """Parse esp_app_desc_t from an ESP-IDF firmware .bin image, if present."""
    try:
        with open(bin_path, "rb") as f:
            f.seek(ESP_APP_DESC_OFFSET)
            buf = f.read(ESP_APP_DESC_SIZE)
        if len(buf) < ESP_APP_DESC_SIZE:
            return None
        magic, _sec, _res, ver, proj, ctime, cdate, idf = struct.unpack(ESP_APP_DESC_FMT, buf)
        if magic != ESP_APP_DESC_MAGIC:
            return None
        return AppDesc(
            version=_cstr(ver),
            project_name=_cstr(proj),
            compile_time=_cstr(ctime),
            compile_date=_cstr(cdate),
            idf_ver=_cstr(idf),
        )
    except OSError:
        return None


def _sha256_short(path: str, length: int = 10) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()[:length]


def _resolve_binary_dir(repo_dir: str, binary_dir: str, preset_name: str) -> str:
    expanded = (
        binary_dir.replace("${sourceDir}", repo_dir)
        .replace("${presetName}", preset_name)
    )
    if os.path.isabs(expanded):
        return os.path.normpath(expanded)
    return os.path.normpath(os.path.join(repo_dir, expanded))


class BuildRegistry:
    """Tracks firmware builds across CMakePresets.json and/or an explicit --bin path."""

    def __init__(
        self,
        repo_dir: str,
        project_base_name: str = "",
        base_version: str = "1.0.0",
        explicit_bin: str | None = None,
        explicit_project: str | None = None,
        on_change: Callable[[list[dict[str, Any]]], None] | None = None,
        poll_interval: float = 2.0,
    ) -> None:
        self._repo_dir = os.path.abspath(repo_dir)
        self._project_base_name = project_base_name
        self._base_version = base_version
        self._explicit_bin = os.path.abspath(explicit_bin) if explicit_bin else None
        self._explicit_project = explicit_project
        self._on_change = on_change
        self._poll_interval = poll_interval

        self._lock = threading.RLock()
        self._artifacts: dict[str, BuildArtifact] = {}
        self._stop_event = threading.Event()
        self._thread: threading.Thread | None = None

        self.refresh(notify=False)

    def _discover_entries(self) -> list[tuple[str, str, str | None, str]]:
        """Return list of (project, bin_path, preset_name, display_name)."""
        entries: dict[str, tuple[str, str, str | None, str]] = {}

        base_name = self._project_base_name
        if not base_name and self._explicit_bin:
            base_name = os.path.splitext(os.path.basename(self._explicit_bin))[0]

        presets_path = os.path.join(self._repo_dir, "CMakePresets.json")
        if os.path.exists(presets_path) and base_name:
            try:
                with open(presets_path, "r", encoding="utf-8") as f:
                    data = json.load(f)
                for preset in data.get("configurePresets", []):
                    if preset.get("hidden"):
                        continue
                    name = preset.get("name")
                    binary_dir = preset.get("binaryDir")
                    if not name or not binary_dir:
                        continue
                    resolved_dir = _resolve_binary_dir(self._repo_dir, binary_dir, name)
                    bin_path = os.path.join(resolved_dir, f"{base_name}.bin")
                    project_name = f"{base_name}_{name}"
                    display = preset.get("displayName") or name
                    entries[project_name] = (project_name, bin_path, name, display)
            except Exception as exc:
                print(f"[OTA] Warning: failed to parse CMakePresets.json: {exc}", flush=True)

        if self._explicit_bin and self._explicit_project:
            if self._explicit_project not in entries:
                entries[self._explicit_project] = (
                    self._explicit_project,
                    self._explicit_bin,
                    None,
                    self._explicit_project,
                )

        return list(entries.values())

    def refresh(self, notify: bool = True) -> bool:
        """Scan configured build paths for mtime/size changes. Returns True if anything changed."""
        discovered = self._discover_entries()
        changed = False

        with self._lock:
            new_map: dict[str, BuildArtifact] = {}
            for project, bin_path, preset, display in discovered:
                prev = self._artifacts.get(project)
                exists = os.path.isfile(bin_path)
                size_bytes = 0
                mtime = 0.0
                if exists:
                    try:
                        st = os.stat(bin_path)
                        size_bytes = st.st_size
                        mtime = st.st_mtime
                    except OSError:
                        exists = False

                if (
                    prev is not None
                    and prev.exists == exists
                    and prev.size_bytes == size_bytes
                    and prev.mtime == mtime
                    and prev.bin_path == bin_path
                ):
                    new_map[project] = prev
                    continue

                changed = True
                artifact = BuildArtifact(
                    project=project,
                    bin_path=bin_path,
                    bin_filename=os.path.basename(bin_path),
                    preset=preset,
                    display_name=display,
                    exists=exists,
                    size_bytes=size_bytes,
                    mtime=mtime,
                )
                if exists:
                    try:
                        artifact.sha256_short = _sha256_short(bin_path)
                    except OSError:
                        pass
                    desc = parse_esp_app_desc(bin_path)
                    if desc:
                        artifact.app_version = desc.version
                        artifact.app_project_name = desc.project_name
                        artifact.compile_date = desc.compile_date
                        artifact.compile_time = desc.compile_time
                        artifact.idf_ver = desc.idf_ver
                    ver_base = artifact.app_version or self._base_version
                    artifact.ota_version = resolve_build_ota_version(
                        self._repo_dir, project, artifact.sha256_short, ver_base
                    )
                new_map[project] = artifact

            if set(new_map.keys()) != set(self._artifacts.keys()):
                changed = True
            self._artifacts = new_map
            snapshot = [a.to_dict() for a in sorted(self._artifacts.values(), key=lambda x: x.project)]

        if changed and notify and self._on_change:
            self._on_change(snapshot)
        return changed

    def list_builds(self) -> list[dict[str, Any]]:
        with self._lock:
            return [a.to_dict() for a in sorted(self._artifacts.values(), key=lambda x: x.project)]

    def get_build(self, project: str) -> BuildArtifact | None:
        with self._lock:
            return self._artifacts.get(project)

    def bump_build_version(self, project: str) -> str:
        """Force-bump the OTA revision for a build (e.g. re-flashing an up-to-date device)."""
        with self._lock:
            artifact = self._artifacts.get(project)
            if artifact is None:
                return ""
            ver_base = artifact.app_version or self._base_version
            artifact.ota_version = resolve_build_ota_version(
                self._repo_dir, project, artifact.sha256_short, ver_base, force_bump=True
            )
            snapshot = [a.to_dict() for a in sorted(self._artifacts.values(), key=lambda x: x.project)]
        if self._on_change:
            self._on_change(snapshot)
        return artifact.ota_version

    def start(self) -> None:
        if self._thread and self._thread.is_alive():
            return
        self._stop_event.clear()
        self._thread = threading.Thread(target=self._watch_loop, name="build-watcher", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop_event.set()
        if self._thread:
            self._thread.join(timeout=2.0)

    def _watch_loop(self) -> None:
        while not self._stop_event.wait(self._poll_interval):
            try:
                self.refresh(notify=True)
            except Exception as exc:
                print(f"[OTA] Build watcher error: {exc}", flush=True)
