"""Background TCP port-80 reachability prober for discovered devices."""

from __future__ import annotations

import socket
import threading
import time
from concurrent.futures import ThreadPoolExecutor

from .mqtt_store import MqttDeviceStore


def _probe_tcp(ip: str, port: int = 80, timeout: float = 1.0) -> tuple[bool, float | None]:
    t0 = time.monotonic()
    try:
        with socket.create_connection((ip, port), timeout=timeout):
            elapsed_ms = (time.monotonic() - t0) * 1000.0
            return True, elapsed_ms
    except OSError:
        return False, None


class ReachabilityProber:
    """Periodically probes <device_ip>:80 to determine live Wi-Fi reachability."""

    def __init__(
        self,
        store: MqttDeviceStore,
        interval_sec: float = 10.0,
        timeout_sec: float = 1.0,
        port: int = 80,
    ) -> None:
        self._store = store
        self._interval = interval_sec
        self._timeout = timeout_sec
        self._port = port
        self._stop_event = threading.Event()
        self._wake_event = threading.Event()
        self._thread: threading.Thread | None = None
        self._pool = ThreadPoolExecutor(max_workers=8, thread_name_prefix="ota-probe")

    def start(self) -> None:
        if self._thread and self._thread.is_alive():
            return
        self._stop_event.clear()
        self._thread = threading.Thread(target=self._loop, name="reachability-prober", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop_event.set()
        self._wake_event.set()
        if self._thread:
            self._thread.join(timeout=2.0)
        self._pool.shutdown(wait=False)

    def probe_now(self) -> None:
        """Trigger an immediate probe sweep."""
        self._wake_event.set()

    def run_once(self) -> None:
        targets = self._store.devices_with_ips()
        if not targets:
            return

        def _check(item: tuple[str, str]) -> None:
            device_id, ip = item
            reachable, latency_ms = _probe_tcp(ip, self._port, self._timeout)
            self._store.update_probe_result(device_id, reachable, latency_ms)

        list(self._pool.map(_check, targets))

    def _loop(self) -> None:
        # Initial short wait so retained MQTT ip_address messages arrive first.
        self._wake_event.wait(timeout=2.0)
        while not self._stop_event.is_set():
            self._wake_event.clear()
            try:
                self.run_once()
            except Exception as exc:
                print(f"[OTA] Prober error: {exc}", flush=True)
            self._wake_event.wait(timeout=self._interval)
