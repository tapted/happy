#!/usr/bin/env python3
"""CLI entrypoint for HAPPY Local OTA Manager."""

from __future__ import annotations

import argparse
import json
import os
import sys
import urllib.request
import webbrowser

# Support running directly as `python3 deps/happy/scripts/ota_manager/cli.py`
if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from ota_manager.builds import BuildRegistry
from ota_manager.config import resolve_config
from ota_manager.mqtt_store import EventBus, MqttDeviceStore
from ota_manager.ota_engine import OtaEngine
from ota_manager.prober import ReachabilityProber
from ota_manager.server import OtaHttpServer


def _is_already_running(http_port: int) -> bool:
    url = f"http://127.0.0.1:{http_port}/api/health"
    try:
        with urllib.request.urlopen(url, timeout=1.0) as resp:
            if resp.status == 200:
                data = json.loads(resp.read().decode("utf-8"))
                return data.get("app") == "happy_ota_manager"
    except Exception:
        return False
    return False


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="HAPPY Local OTA Manager Dashboard & Server")
    parser.add_argument("--project-name", default="", help="Base CMake project name (e.g. espuck)")
    parser.add_argument("--bin", default=None, help="Path to a compiled .bin file (optional)")
    parser.add_argument("--project", default=None, help="OTA project name for --bin (optional)")
    parser.add_argument("--base-version", default="1.0.0", help="Base firmware version (e.g. 1.0.0)")
    parser.add_argument("--config", default=None, help="Path to .ota_config.json")
    parser.add_argument("--broker", default=None, help="MQTT broker host/IP")
    parser.add_argument("--port", type=int, default=None, help="MQTT broker port")
    parser.add_argument("--user", default=None, help="MQTT username")
    parser.add_argument("--password", default=None, help="MQTT password")
    parser.add_argument("--http-port", type=int, default=None, help="Local HTTP server port (default: 8032)")
    parser.add_argument("--no-browser", action="store_true", help="Do not automatically open browser tab")
    args = parser.parse_args(argv)

    repo_dir = os.getcwd()
    config = resolve_config(
        repo_dir,
        config_path=args.config,
        broker=args.broker,
        broker_port=args.port,
        user=args.user,
        password=args.password,
        http_port=args.http_port,
        project_base_name=args.project_name,
        base_version=args.base_version,
        explicit_bin=args.bin,
        explicit_project=args.project,
        open_browser=not args.no_browser,
    )

    dashboard_url = f"http://localhost:{config.http_port}/"
    if _is_already_running(config.http_port):
        print(f"[OTA] OTA Manager is already running at {dashboard_url}", flush=True)
        if config.open_browser:
            webbrowser.open(dashboard_url)
        return 0

    if not config.broker:
        print(
            "[OTA] Warning: No MQTT broker configured. Create '.ota_config.json' with "
            '{"broker": "...", "user": "...", "password": "..."} or pass --broker.',
            flush=True,
        )

    event_bus = EventBus()
    builds = BuildRegistry(
        repo_dir=config.repo_dir,
        project_base_name=config.project_base_name,
        base_version=config.base_version,
        explicit_bin=config.explicit_bin,
        explicit_project=config.explicit_project,
        on_change=lambda snap: event_bus.publish("builds_update", snap),
    )

    engine_holder: list[OtaEngine] = []

    def _on_entity(device_id: str, object_id: str, payload: str) -> None:
        if engine_holder:
            engine_holder[0].on_mqtt_entity_value(device_id, object_id, payload)

    store = MqttDeviceStore(
        broker=config.broker,
        broker_port=config.broker_port,
        user=config.user,
        password=config.password,
        event_bus=event_bus,
        on_entity_value=_on_entity,
    )
    engine = OtaEngine(config=config, builds=builds, store=store, event_bus=event_bus)
    engine_holder.append(engine)
    prober = ReachabilityProber(store=store)

    server = OtaHttpServer(
        ("0.0.0.0", config.http_port),
        config=config,
        builds=builds,
        store=store,
        prober=prober,
        engine=engine,
        event_bus=event_bus,
    )

    builds.start()
    store.start()
    prober.start()

    print(f"[OTA] HAPPY OTA Manager running at {dashboard_url} (LAN: {config.server_url})", flush=True)
    print(f"[OTA] MQTT broker: {config.broker}:{config.broker_port}", flush=True)
    print(f"[OTA] Watching {len(builds.list_builds())} build target(s). Press Ctrl+C to stop.", flush=True)

    if config.open_browser:
        webbrowser.open(dashboard_url)

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[OTA] Shutting down OTA Manager...", flush=True)
    finally:
        server.shutdown()
        server.server_close()
        prober.stop()
        store.stop()
        builds.stop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
