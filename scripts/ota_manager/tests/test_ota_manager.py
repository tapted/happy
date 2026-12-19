"""Unit and HTTP smoke tests for HAPPY OTA Manager."""

from __future__ import annotations

import json
import os
import struct
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

# Ensure deps/happy/scripts is importable regardless of working directory.
SCRIPTS_DIR = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if SCRIPTS_DIR not in sys.path:
    sys.path.insert(0, SCRIPTS_DIR)

from ota_manager.builds import (  # noqa: E402
    ESP_APP_DESC_FMT,
    ESP_APP_DESC_MAGIC,
    ESP_APP_DESC_OFFSET,
    BuildRegistry,
    parse_esp_app_desc,
)
from ota_manager.config import (  # noqa: E402
    OtaConfig,
    format_ota_version,
    normalize_url,
    resolve_build_ota_version,
)
from ota_manager.mqtt_store import EventBus, MqttDeviceStore  # noqa: E402
from ota_manager.ota_engine import OtaEngine  # noqa: E402
from ota_manager.server import OtaHttpServer  # noqa: E402


def _make_fake_bin(path: str, *, version: str = "1.2.3", project: str = "espuck", payload_size: int = 32768) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    header_pad = b"\x00" * ESP_APP_DESC_OFFSET
    desc = struct.pack(
        ESP_APP_DESC_FMT,
        ESP_APP_DESC_MAGIC,
        0,
        b"\x00" * 8,
        version.encode("utf-8").ljust(32, b"\x00")[:32],
        project.encode("utf-8").ljust(32, b"\x00")[:32],
        b"10:20:30".ljust(16, b"\x00"),
        b"Dec 19 2026".ljust(16, b"\x00"),
        b"v6.1".ljust(32, b"\x00"),
    )
    body = b"\xAA" * max(0, payload_size - len(header_pad) - len(desc))
    with open(path, "wb") as f:
        f.write(header_pad + desc + body)


class _StubStore(MqttDeviceStore):
    def __init__(self, bus: EventBus, on_entity_value=None) -> None:
        super().__init__(broker="127.0.0.1", event_bus=bus, on_entity_value=on_entity_value)
        self.published: list[tuple[str, str]] = []

    def publish(self, topic: str, payload: str, qos: int = 0, retain: bool = False) -> bool:
        self.published.append((topic, payload))
        return True


class TestBuilds(unittest.TestCase):
    def test_parse_esp_app_desc_and_presets_discovery(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            presets = {
                "version": 3,
                "configurePresets": [
                    {"name": "default", "binaryDir": "build/default", "displayName": "Default"},
                    {"name": "knob", "binaryDir": "build/knob", "displayName": "Knob"},
                ],
            }
            with open(os.path.join(tmp, "CMakePresets.json"), "w", encoding="utf-8") as f:
                json.dump(presets, f)

            default_bin = os.path.join(tmp, "build", "default", "espuck.bin")
            _make_fake_bin(default_bin, version="2.0.0", project="espuck")

            desc = parse_esp_app_desc(default_bin)
            self.assertIsNotNone(desc)
            assert desc is not None
            self.assertEqual(desc.version, "2.0.0")
            self.assertEqual(desc.project_name, "espuck")
            self.assertEqual(desc.idf_ver, "v6.1")

            reg = BuildRegistry(repo_dir=tmp, project_base_name="espuck")
            builds = {b["project"]: b for b in reg.list_builds()}
            self.assertIn("espuck_default", builds)
            self.assertIn("espuck_knob", builds)
            self.assertTrue(builds["espuck_default"]["exists"])
            self.assertEqual(builds["espuck_default"]["app_version"], "2.0.0")
            self.assertFalse(builds["espuck_knob"]["exists"])

            # Detect new build appearing on refresh
            knob_bin = os.path.join(tmp, "build", "knob", "espuck.bin")
            _make_fake_bin(knob_bin, version="2.0.1", project="espuck")
            self.assertTrue(reg.refresh(notify=False))
            self.assertTrue(reg.get_build("espuck_knob").exists)  # type: ignore[union-attr]


class TestMqttStore(unittest.TestCase):
    def test_discovery_and_state_ingestion(self) -> None:
        bus = EventBus()
        store = _StubStore(bus)

        disc_payload = json.dumps({
            "name": "OTA Project Name",
            "state_topic": "puck_1E80/ota_project/state",
            "command_topic": "puck_1E80/ota_project/set",
            "device": {
                "identifiers": ["puck_1E80"],
                "name": "1E80 Puck",
                "model": "Waveshare 1.85C V2",
                "manufacturer": "Espressif ESP32-S3",
                "sw_version": "1.0.0",
            },
        })
        store.ingest_message("homeassistant/text/puck_1E80/ota_project/config", disc_payload, retained=True)
        store.ingest_message("puck_1E80/ota_project/state", "espuck_default", retained=True)
        store.ingest_message("puck_1E80/ip_address/state", "10.1.0.142", retained=True)
        store.ingest_message("puck_1E80/current_version/state", "1.0.0-abc-r1", retained=True)
        store.ingest_message("puck_1E80/batt/state", "87", retained=False)

        # Also ingest a read-only non-OTA device
        store.ingest_message("sensor_01/temperature/state", "22.5", retained=False)

        dev = store.get_device("puck_1E80")
        self.assertIsNotNone(dev)
        assert dev is not None
        self.assertTrue(dev.has_ota)
        self.assertEqual(dev.name, "1E80 Puck")
        self.assertEqual(dev.model, "Waveshare 1.85C V2")
        self.assertEqual(dev.ota_project, "espuck_default")
        self.assertEqual(dev.ip_address, "10.1.0.142")
        self.assertEqual(dev.battery, "87")
        self.assertEqual(dev.connectivity_status(), "likely_online")

        store.update_probe_result("puck_1E80", True, 3.4)
        self.assertEqual(dev.connectivity_status(), "online")

        ro = store.get_device("sensor_01")
        self.assertIsNotNone(ro)
        assert ro is not None
        self.assertFalse(ro.has_ota)
        self.assertEqual(ro.temperature, "22.5")


class TestOtaEngineAndServer(unittest.TestCase):
    def test_compatibility_manifest_and_http_streaming(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            default_bin = os.path.join(tmp, "build", "default", "espuck.bin")
            _make_fake_bin(default_bin, version="1.0.0", payload_size=40000)

            bus = EventBus()
            builds = BuildRegistry(
                repo_dir=tmp,
                project_base_name="espuck",
                explicit_bin=default_bin,
                explicit_project="espuck_default",
            )
            cfg = OtaConfig(broker="127.0.0.1", http_port=8032, repo_dir=tmp, project_base_name="espuck")
            engine_ref: list[OtaEngine] = []
            store = _StubStore(bus, on_entity_value=lambda d, o, p: engine_ref[0].on_mqtt_entity_value(d, o, p))
            engine = OtaEngine(cfg, builds, store, bus)
            engine_ref.append(engine)

            # Compatible device with mismatched server URL
            store.ingest_message("puck_1E80/ota_project/state", "espuck_default", retained=True)
            store.ingest_message("puck_1E80/ota_server/state", "http://10.9.9.9:8032", retained=True)
            store.ingest_message("puck_1E80/ip_address/state", "127.0.0.1", retained=True)

            # Incompatible device
            store.ingest_message("puck_B460/ota_project/state", "espuck_knob", retained=True)

            self.assertEqual(engine.evaluate_device(store.get_device("puck_B460"))["status"], "incompatible")  # type: ignore[arg-type]

            # Push without update_server_url returns 409 confirmation requirement
            code, resp = engine.start_push("puck_1E80", update_server_url=False)
            self.assertEqual(code, 409)
            self.assertTrue(resp["needs_server_update"])

            # Push with update_server_url=True starts job and updates manifest
            code, resp = engine.start_push("puck_1E80", update_server_url=True)
            self.assertEqual(code, 202)
            target_ver = resp["job"]["target_version"]

            # Simulate device echoing new ota_server
            store.ingest_message("puck_1E80/ota_server/state", cfg.server_url, retained=False)

            # Spin up real HTTP server on an ephemeral port
            srv = OtaHttpServer(
                ("127.0.0.1", 0),
                config=cfg,
                builds=builds,
                store=store,
                prober=None,
                engine=engine,
                event_bus=bus,
            )
            port = srv.server_address[1]
            t = threading.Thread(target=srv.serve_forever, daemon=True)
            t.start()
            try:
                # Health check
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/health", timeout=3) as r:
                    self.assertEqual(r.status, 200)
                    self.assertEqual(json.loads(r.read())["app"], "happy_ota_manager")

                # Dashboard HTML
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/", timeout=3) as r:
                    self.assertEqual(r.status, 200)
                    self.assertIn(b"HAPPY OTA Manager", r.read())

                # Manifest fetch
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/manifest.json", timeout=3) as r:
                    manifest = json.loads(r.read())
                    self.assertIn("espuck_default", manifest)
                    self.assertEqual(manifest["espuck_default"]["version"], target_ver)
                    image_rel = manifest["espuck_default"]["image"]

                # Firmware download streams full 40000 bytes and transitions job to rebooting
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/{image_rel}", timeout=3) as r:
                    data = r.read()
                    self.assertEqual(len(data), 40000)

                time.sleep(0.1)
                job = engine.list_jobs()["puck_1E80"]
                self.assertEqual(job["stage"], "rebooting")
                self.assertEqual(job["percent"], 100.0)

                # Device reports new current_version over MQTT -> job transitions to succeeded
                store.ingest_message("puck_1E80/current_version/state", target_ver, retained=False)
                self.assertEqual(engine.list_jobs()["puck_1E80"]["stage"], "succeeded")
            finally:
                srv.shutdown()
                srv.server_close()

    def test_normalize_url(self) -> None:
        self.assertEqual(normalize_url("10.1.0.50:8032/"), "http://10.1.0.50:8032")
        self.assertEqual(normalize_url("http://10.1.0.50:8032"), "http://10.1.0.50:8032")
        self.assertEqual(normalize_url(""), "")

    def test_version_sync_and_no_duplicate_git_hash(self) -> None:
        self.assertEqual(format_ota_version("da4d73f-dirty", "da4d73f", 1), "da4d73f-dirty-r1")
        self.assertEqual(format_ota_version("1.0.0", "da4d73f", 2), "1.0.0-da4d73f-r2")

        with tempfile.TemporaryDirectory() as tmp:
            v1 = resolve_build_ota_version(tmp, "espuck_default", "aaa111", "da4d73f-dirty")
            v1_again = resolve_build_ota_version(tmp, "espuck_default", "aaa111", "da4d73f-dirty")
            self.assertEqual(v1, v1_again)
            self.assertTrue(v1.endswith("-r1"))

            # Rebuilt binary (new sha256) bumps to -r2
            v2 = resolve_build_ota_version(tmp, "espuck_default", "bbb222", "da4d73f-dirty")
            self.assertNotEqual(v1, v2)
            self.assertTrue(v2.endswith("-r2"))

            # Forced re-push bumps to -r3
            v3 = resolve_build_ota_version(tmp, "espuck_default", "bbb222", "da4d73f-dirty", force_bump=True)
            self.assertTrue(v3.endswith("-r3"))


if __name__ == "__main__":
    unittest.main()
