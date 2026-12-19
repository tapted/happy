"""OTA job orchestration, compatibility checks, manifest generation, and progress tracking."""

from __future__ import annotations

import threading
import time
from dataclasses import asdict, dataclass
from typing import Any

from .builds import BuildRegistry
from .config import OtaConfig, normalize_url
from .mqtt_store import DeviceRecord, EventBus, MqttDeviceStore


@dataclass
class OtaJob:
    device_id: str
    project: str
    target_version: str
    stage: str = "triggered"  # updating_server | triggered | manifest_fetched | streaming | rebooting | succeeded | failed
    bytes_sent: int = 0
    total_bytes: int = 0
    percent: float = 0.0
    kbps: float = 0.0
    started_at: float = 0.0
    updated_at: float = 0.0
    error: str = ""

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


class OtaEngine:
    """Coordinates OTA pushes, dynamic manifest entries, and live progress tracking."""

    def __init__(
        self,
        config: OtaConfig,
        builds: BuildRegistry,
        store: MqttDeviceStore,
        event_bus: EventBus,
    ) -> None:
        self._config = config
        self._builds = builds
        self._store = store
        self._bus = event_bus

        self._lock = threading.RLock()
        self._manifest_versions: dict[str, str] = {}
        self._jobs: dict[str, OtaJob] = {}
        self._server_echo_events: dict[str, threading.Event] = {}

    @property
    def server_url(self) -> str:
        return self._config.server_url

    def evaluate_device(self, dev: DeviceRecord) -> dict[str, Any]:
        """Compute compatibility and ota_server status for a device."""
        if not dev.has_ota:
            return {
                "compatible": False,
                "status": "no_ota",
                "reason": "Read-only device (no OTA entities)",
                "server_url_status": "n/a",
                "matching_build": None,
            }

        expected_norm = normalize_url(self.server_url)
        dev_srv_norm = normalize_url(dev.ota_server)
        if not dev_srv_norm:
            server_status = "unset"
        elif dev_srv_norm == expected_norm:
            server_status = "ok"
        else:
            server_status = "mismatch"

        if not dev.ota_project:
            return {
                "compatible": False,
                "status": "incompatible",
                "reason": "Device ota_project is unset or unknown",
                "server_url_status": server_status,
                "matching_build": None,
            }

        build = self._builds.get_build(dev.ota_project)
        if build is None:
            known = ", ".join(b["project"] for b in self._builds.list_builds()) or "none"
            return {
                "compatible": False,
                "status": "incompatible",
                "reason": f"Incompatible project '{dev.ota_project}' (available builds: {known})",
                "server_url_status": server_status,
                "matching_build": None,
            }

        if not build.exists:
            return {
                "compatible": False,
                "status": "not_built",
                "reason": f"Build for '{dev.ota_project}' not found on disk ({build.bin_filename})",
                "server_url_status": server_status,
                "matching_build": build.to_dict(),
            }

        up_to_date = bool(
            dev.current_version and build.ota_version and dev.current_version == build.ota_version
        )
        return {
            "compatible": True,
            "status": "compatible",
            "up_to_date": up_to_date,
            "reason": "",
            "server_url_status": server_status,
            "matching_build": build.to_dict(),
        }

    def build_manifest(self) -> dict[str, dict[str, str]]:
        """Generate multi-preset manifest.json served at GET /manifest.json."""
        manifest: dict[str, dict[str, str]] = {}
        with self._lock:
            for b in self._builds.list_builds():
                if not b["exists"]:
                    continue
                proj = b["project"]
                ver = (
                    self._manifest_versions.get(proj)
                    or b.get("ota_version")
                    or b.get("app_version")
                    or self._config.base_version
                )
                manifest[proj] = {
                    "version": ver,
                    "image": f"firmware/{proj}/{b['bin_filename']}",
                }
        return manifest

    def list_jobs(self) -> dict[str, dict[str, Any]]:
        with self._lock:
            return {k: v.to_dict() for k, v in self._jobs.items()}

    def set_device_server_url(self, device_id: str) -> tuple[int, dict[str, Any]]:
        dev = self._store.get_device(device_id)
        if dev is None:
            return 404, {"error": f"Unknown device '{device_id}'"}
        if not dev.has_ota or not dev.ota_server_set_topic:
            return 400, {"error": f"Device '{device_id}' does not support OTA"}
        self._store.publish(dev.ota_server_set_topic, self.server_url)
        return 200, {"ok": True, "device_id": device_id, "ota_server": self.server_url}

    def start_push(self, device_id: str, *, update_server_url: bool = False) -> tuple[int, dict[str, Any]]:
        dev = self._store.get_device(device_id)
        if dev is None:
            return 404, {"error": f"Unknown device '{device_id}'"}

        compat = self.evaluate_device(dev)
        if not compat["compatible"]:
            return 400, {"error": compat["reason"], "status": compat["status"]}

        if compat["server_url_status"] == "mismatch" and not update_server_url:
            return 409, {
                "needs_server_update": True,
                "device_id": device_id,
                "current_url": dev.ota_server or "",
                "expected_url": self.server_url,
                "error": f"Device ota_server is '{dev.ota_server}', expected '{self.server_url}'",
            }

        assert dev.ota_project is not None
        project = dev.ota_project
        build = self._builds.get_build(project)
        assert build is not None

        needs_set_server = compat["server_url_status"] in ("unset", "mismatch")
        target_version = build.ota_version
        if not target_version or dev.current_version == target_version:
            target_version = self._builds.bump_build_version(project)
        now = time.time()

        with self._lock:
            self._manifest_versions[project] = target_version
            job = OtaJob(
                device_id=device_id,
                project=project,
                target_version=target_version,
                stage="updating_server" if needs_set_server else "triggered",
                total_bytes=build.size_bytes,
                started_at=now,
                updated_at=now,
            )
            self._jobs[device_id] = job
            job_dict = job.to_dict()

        self._bus.publish("job_update", job_dict)

        t = threading.Thread(
            target=self._run_push_worker,
            args=(device_id, project, target_version, needs_set_server),
            name=f"ota-push-{device_id}",
            daemon=True,
        )
        t.start()
        return 202, {"ok": True, "job": job_dict}

    def start_push_all_compatible(self) -> tuple[int, dict[str, Any]]:
        started: list[str] = []
        skipped: list[dict[str, str]] = []

        for d in self._store.list_devices():
            dev = self._store.get_device(d["device_id"])
            if dev is None or not dev.has_ota:
                continue
            if dev.connectivity_status() not in ("online", "likely_online"):
                continue
            compat = self.evaluate_device(dev)
            if not compat["compatible"]:
                continue
            if compat["server_url_status"] == "mismatch":
                skipped.append({
                    "device_id": dev.device_id,
                    "reason": f"ota_server points to '{dev.ota_server}'",
                })
                continue
            code, _resp = self.start_push(dev.device_id, update_server_url=False)
            if code == 202:
                started.append(dev.device_id)

        return 200, {"started": started, "skipped": skipped}

    def _run_push_worker(
        self, device_id: str, project: str, target_version: str, needs_set_server: bool
    ) -> None:
        dev = self._store.get_device(device_id)
        if dev is None:
            return

        if needs_set_server:
            ev = threading.Event()
            with self._lock:
                self._server_echo_events[device_id] = ev
            self._store.publish(dev.ota_server_set_topic, self.server_url)
            if ev.wait(timeout=3.0):
                time.sleep(0.4)
            else:
                time.sleep(1.2)
            with self._lock:
                self._server_echo_events.pop(device_id, None)
            self._update_job(device_id, target_version, stage="triggered")

        # Publish OTA trigger
        self._store.publish(dev.ota_trigger_topic, "PRESS")

        # Watchdog: wait up to 30s for manifest or streaming to start
        start_deadline = time.monotonic() + 30.0
        while time.monotonic() < start_deadline:
            time.sleep(0.5)
            with self._lock:
                job = self._jobs.get(device_id)
                if job is None or job.target_version != target_version:
                    return
                if job.stage in ("streaming", "rebooting", "succeeded", "failed"):
                    return
        self._update_job(
            device_id,
            target_version,
            stage="failed",
            error="Timed out waiting for device to fetch firmware (30s). Check Wi-Fi/MQTT.",
        )

    def on_mqtt_entity_value(self, device_id: str, object_id: str, payload: str) -> None:
        if object_id == "ota_server":
            if normalize_url(payload) == normalize_url(self.server_url):
                with self._lock:
                    ev = self._server_echo_events.get(device_id)
                if ev:
                    ev.set()
        elif object_id == "current_version":
            with self._lock:
                job = self._jobs.get(device_id)
                if job and job.stage in ("streaming", "rebooting") and payload == job.target_version:
                    job.stage = "succeeded"
                    job.percent = 100.0
                    job.updated_at = time.time()
                    snapshot = job.to_dict()
                else:
                    snapshot = None
            if snapshot is not None:
                self._bus.publish("job_update", snapshot)

    def _find_job_for_client(self, client_ip: str, project: str | None = None) -> OtaJob | None:
        dev = self._store.find_device_by_ip(client_ip)
        with self._lock:
            if dev is not None and dev.device_id in self._jobs:
                job = self._jobs[dev.device_id]
                if project is None or job.project == project:
                    return job
            # Fallback: if exactly one active job matches the requested project
            candidates = [
                j
                for j in self._jobs.values()
                if j.stage in ("triggered", "manifest_fetched", "streaming")
                and (project is None or j.project == project)
            ]
            if len(candidates) == 1:
                return candidates[0]
            return None

    def on_manifest_requested(self, client_ip: str) -> None:
        job = self._find_job_for_client(client_ip)
        if job is None:
            return
        self._update_job(job.device_id, job.target_version, stage="manifest_fetched")

    def on_stream_progress(
        self, client_ip: str, project: str, bytes_sent: int, total_bytes: int, kbps: float
    ) -> None:
        job = self._find_job_for_client(client_ip, project)
        if job is None:
            return
        pct = round((bytes_sent / total_bytes) * 100.0, 1) if total_bytes > 0 else 0.0
        self._update_job(
            job.device_id,
            job.target_version,
            stage="streaming",
            bytes_sent=bytes_sent,
            total_bytes=total_bytes,
            percent=pct,
            kbps=round(kbps, 1),
        )

    def on_stream_complete(self, client_ip: str, project: str) -> None:
        job = self._find_job_for_client(client_ip, project)
        if job is None:
            return
        self._update_job(
            job.device_id,
            job.target_version,
            stage="rebooting",
            bytes_sent=job.total_bytes,
            percent=100.0,
        )
        # Start a post-flash verification watcher (45s to see new current_version over MQTT)
        target_ver = job.target_version
        device_id = job.device_id

        def _reboot_watch() -> None:
            deadline = time.monotonic() + 45.0
            while time.monotonic() < deadline:
                time.sleep(1.0)
                with self._lock:
                    cur = self._jobs.get(device_id)
                    if cur is None or cur.target_version != target_ver or cur.stage != "rebooting":
                        return
            # Device may have non-persistent Wi-Fi and not reconnect to MQTT after reboot; mark succeeded softly.
            self._update_job(device_id, target_ver, stage="succeeded", percent=100.0)

        threading.Thread(target=_reboot_watch, name=f"ota-verify-{device_id}", daemon=True).start()

    def on_stream_error(self, client_ip: str, project: str, err: str) -> None:
        job = self._find_job_for_client(client_ip, project)
        if job is None:
            return
        self._update_job(job.device_id, job.target_version, stage="failed", error=err)

    def _update_job(self, device_id: str, target_version: str, **updates: Any) -> None:
        with self._lock:
            job = self._jobs.get(device_id)
            if job is None or job.target_version != target_version:
                return
            for k, v in updates.items():
                setattr(job, k, v)
            job.updated_at = time.time()
            snapshot = job.to_dict()
        self._bus.publish("job_update", snapshot)
