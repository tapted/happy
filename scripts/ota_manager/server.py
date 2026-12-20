"""Multi-threaded HTTP server for dashboard UI, REST API, SSE stream, and OTA firmware hosting."""

from __future__ import annotations

import json
import os
import queue
import time
import urllib.parse
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any

from .builds import BuildRegistry
from .config import OtaConfig
from .mqtt_store import EventBus, MqttDeviceStore
from .ota_engine import OtaEngine
from .prober import ReachabilityProber

STATIC_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "static")
CHUNK_SIZE = 16384

_CONTENT_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".js": "application/javascript; charset=utf-8",
    ".svg": "image/svg+xml",
    ".json": "application/json; charset=utf-8",
}


class OtaHttpServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(
        self,
        server_address: tuple[str, int],
        *,
        config: OtaConfig,
        builds: BuildRegistry,
        store: MqttDeviceStore,
        prober: ReachabilityProber | None,
        engine: OtaEngine,
        event_bus: EventBus,
    ) -> None:
        self.config = config
        self.builds = builds
        self.store = store
        self.prober = prober
        self.engine = engine
        self.event_bus = event_bus
        super().__init__(server_address, OtaManagerHandler)

    def build_full_state(self) -> dict[str, Any]:
        jobs = self.engine.list_jobs()
        devices_out: list[dict[str, Any]] = []
        for d in self.store.list_devices():
            dev_obj = self.store.get_device(d["device_id"])
            if dev_obj is not None:
                d["compat"] = self.engine.evaluate_device(dev_obj)
            d["job"] = jobs.get(d["device_id"])
            devices_out.append(d)

        return {
            "server_url": self.config.server_url,
            "http_port": self.server_address[1],
            "broker": f"{self.config.broker}:{self.config.broker_port}",
            "mqtt_connected": self.store.connected,
            "mqtt_error": self.store.last_error,
            "repo_dir": self.config.repo_dir,
            "builds": self.builds.list_builds(),
            "devices": devices_out,
            "jobs": jobs,
        }


class OtaManagerHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server: OtaHttpServer  # type: ignore[assignment]

    def log_message(self, format: str, *args: Any) -> None:
        # Keep console output focused on OTA events rather than noisy static/API polls.
        msg = format % args
        if "/firmware/" in msg or "/manifest.json" in msg or "/api/devices/" in msg or "/api/push-all" in msg:
            print(f"[HTTP] {self.client_address[0]} - {msg}", flush=True)

    def _send_bytes(self, status: int, body: bytes, content_type: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _send_json(self, status: int, data: Any) -> None:
        body = json.dumps(data, indent=2).encode("utf-8")
        self._send_bytes(status, body, "application/json; charset=utf-8")

    def _read_json_body(self) -> dict[str, Any]:
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length <= 0:
            return {}
        raw = self.rfile.read(length)
        try:
            parsed = json.loads(raw.decode("utf-8"))
            return parsed if isinstance(parsed, dict) else {}
        except Exception:
            return {}

    def do_GET(self) -> None:
        parsed = urllib.parse.urlsplit(self.path)
        path = parsed.path

        if path == "/" or path == "/index.html":
            self._serve_static("index.html")
            return

        if path == "/favicon.ico":
            self._serve_static("favicon.svg")
            return

        if path.startswith("/static/"):
            rel = path[len("/static/"):]
            self._serve_static(rel)
            return

        if path == "/api/health":
            self._send_json(
                HTTPStatus.OK,
                {
                    "app": "happy_ota_manager",
                    "pid": os.getpid(),
                    "repo_dir": self.server.config.repo_dir,
                    "server_url": self.server.config.server_url,
                },
            )
            return

        if path == "/api/state":
            self._send_json(HTTPStatus.OK, self.server.build_full_state())
            return

        if path == "/api/events":
            self._serve_sse()
            return

        if path == "/manifest.json":
            manifest = self.server.engine.build_manifest()
            self.server.engine.on_manifest_requested(self.client_address[0])
            self._send_json(HTTPStatus.OK, manifest)
            return

        if path.startswith("/firmware/"):
            self._serve_firmware(path)
            return

        self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Not found: {path}"})

    def do_POST(self) -> None:
        parsed = urllib.parse.urlsplit(self.path)
        path = parsed.path

        if path == "/api/probe":
            if self.server.prober:
                self.server.prober.probe_now()
            self._send_json(HTTPStatus.OK, {"ok": True})
            return

        if path == "/api/push-all":
            status, payload = self.server.engine.start_push_all_compatible()
            self._send_json(status, payload)
            return

        parts = [urllib.parse.unquote(p) for p in path.strip("/").split("/")]
        if len(parts) == 4 and parts[0] == "api" and parts[1] == "devices":
            device_id, action = parts[2], parts[3]
            if action == "push":
                body = self._read_json_body()
                status, payload = self.server.engine.start_push(
                    device_id, update_server_url=bool(body.get("update_server_url", False))
                )
                self._send_json(status, payload)
                return
            if action == "set-server":
                status, payload = self.server.engine.set_device_server_url(device_id)
                self._send_json(status, payload)
                return

        self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Not found: {path}"})

    def _serve_static(self, rel_path: str) -> None:
        clean = os.path.normpath(rel_path).lstrip(os.sep)
        if clean.startswith("..") or os.path.isabs(clean):
            self._send_json(HTTPStatus.FORBIDDEN, {"error": "Invalid path"})
            return
        full_path = os.path.join(STATIC_DIR, clean)
        if not os.path.isfile(full_path):
            self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Static file not found: {rel_path}"})
            return
        ext = os.path.splitext(full_path)[1].lower()
        ctype = _CONTENT_TYPES.get(ext, "application/octet-stream")
        with open(full_path, "rb") as f:
            data = f.read()
        self._send_bytes(HTTPStatus.OK, data, ctype)

    def _serve_sse(self) -> None:
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "keep-alive")
        self.end_headers()

        sub = self.server.event_bus.subscribe()
        try:
            # Send initial full state snapshot
            init_payload = json.dumps(self.server.build_full_state())
            self.wfile.write(f"event: snapshot\ndata: {init_payload}\n\n".encode("utf-8"))
            self.wfile.flush()

            while True:
                try:
                    event_type, data = sub.get(timeout=15.0)
                    if event_type == "device_update" and isinstance(data, dict):
                        dev_obj = self.server.store.get_device(data.get("device_id", ""))
                        if dev_obj is not None:
                            data = dict(data)
                            data["compat"] = self.server.engine.evaluate_device(dev_obj)
                            data["job"] = self.server.engine.list_jobs().get(dev_obj.device_id)
                    encoded = json.dumps(data)
                    self.wfile.write(f"event: {event_type}\ndata: {encoded}\n\n".encode("utf-8"))
                    self.wfile.flush()
                except queue.Empty:
                    self.wfile.write(b": heartbeat\n\n")
                    self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, OSError):
            pass
        finally:
            self.server.event_bus.unsubscribe(sub)

    def _serve_firmware(self, path: str) -> None:
        # Expected: /firmware/<project>/<filename>
        parts = [urllib.parse.unquote(p) for p in path.strip("/").split("/")]
        if len(parts) < 3:
            self._send_json(HTTPStatus.NOT_FOUND, {"error": "Invalid firmware path"})
            return
        project = parts[1]
        artifact = self.server.builds.get_build(project)
        if artifact is None or not artifact.exists or not os.path.isfile(artifact.bin_path):
            self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Firmware not found for '{project}'"})
            return

        client_ip = self.client_address[0]
        total_bytes = os.path.getsize(artifact.bin_path)
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(total_bytes))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()

        bytes_sent = 0
        t_start = time.monotonic()
        last_emit = 0.0
        try:
            with open(artifact.bin_path, "rb") as f:
                while True:
                    chunk = f.read(CHUNK_SIZE)
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    bytes_sent += len(chunk)
                    now = time.monotonic()
                    if now - last_emit >= 0.15 or bytes_sent >= total_bytes:
                        elapsed = max(now - t_start, 0.001)
                        kbps = (bytes_sent / 1024.0) / elapsed
                        self.server.engine.on_stream_progress(
                            client_ip, project, bytes_sent, total_bytes, kbps
                        )
                        last_emit = now
            self.wfile.flush()
            self.server.engine.on_stream_complete(client_ip, project)
            print(f"[OTA] Streamed {artifact.bin_filename} ({project}) to {client_ip} ({total_bytes} B)", flush=True)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, OSError) as exc:
            self.server.engine.on_stream_error(client_ip, project, f"Transfer interrupted: {exc}")
