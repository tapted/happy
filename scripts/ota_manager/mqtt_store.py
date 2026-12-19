"""MQTT device/diagnostics scraper and thread-safe SSE EventBus."""

from __future__ import annotations

import ipaddress
import json
import queue
import threading
import time
from dataclasses import asdict, dataclass, field
from typing import Any, Callable

try:
    import paho.mqtt.client as mqtt
except ImportError:  # pragma: no cover - allows importing in minimal test envs
    mqtt = None  # type: ignore[assignment]


class EventBus:
    """Thread-safe pub/sub fan-out for Server-Sent Events (SSE) clients."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._subscribers: list[queue.Queue[tuple[str, Any]]] = []

    def subscribe(self) -> queue.Queue[tuple[str, Any]]:
        q: queue.Queue[tuple[str, Any]] = queue.Queue(maxsize=256)
        with self._lock:
            self._subscribers.append(q)
        return q

    def unsubscribe(self, q: queue.Queue[tuple[str, Any]]) -> None:
        with self._lock:
            if q in self._subscribers:
                self._subscribers.remove(q)

    def publish(self, event_type: str, data: Any) -> None:
        with self._lock:
            subs = list(self._subscribers)
        for q in subs:
            try:
                q.put_nowait((event_type, data))
            except queue.Full:
                # Drop oldest event to keep slow clients current.
                try:
                    q.get_nowait()
                    q.put_nowait((event_type, data))
                except queue.Empty:
                    pass


@dataclass
class EntityInfo:
    object_id: str
    domain: str = ""
    name: str = ""
    value: str | None = None
    unit: str = ""
    icon: str = ""
    entity_category: str = ""
    device_class: str = ""
    state_topic: str = ""
    command_topic: str = ""
    updated_at: float = 0.0

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


@dataclass
class DeviceRecord:
    device_id: str
    name: str = ""
    model: str = ""
    manufacturer: str = ""
    sw_version: str = ""

    # OTA-related fields
    has_ota: bool = False
    ota_project: str | None = None
    ota_server: str | None = None
    current_version: str | None = None
    base_version: str | None = None
    ota_trigger_topic: str = ""
    ota_server_set_topic: str = ""

    # Key diagnostics
    ip_address: str = ""
    compile_date: str = ""
    boot_time: str = ""
    reboot_reason: str = ""
    firmware_size: str = ""
    free_iram: str = ""
    free_iram_at_boot: str = ""
    free_spiram: str = ""
    fs_used_space: str = ""
    temperature: str = ""
    battery: str = ""
    active_game: str = ""

    # Connectivity & reachability
    lwt_status: str = ""
    status_state: str = ""
    last_mqtt_seen: float = 0.0
    tcp_reachable: bool | None = None
    tcp_latency_ms: float | None = None
    last_probe_time: float = 0.0

    # All discovered entities
    entities: dict[str, EntityInfo] = field(default_factory=dict)

    def has_valid_ip(self) -> bool:
        if not self.ip_address:
            return False
        try:
            addr = ipaddress.ip_address(self.ip_address.strip())
            return not addr.is_unspecified and not addr.is_loopback
        except ValueError:
            return False

    def connectivity_status(self, now: float | None = None) -> str:
        now = now if now is not None else time.time()
        if self.tcp_reachable is True:
            return "online"
        if self.tcp_reachable is False:
            # Recently seen on MQTT even if port 80 is closed / sleeping
            if self.lwt_status != "offline" and (now - self.last_mqtt_seen) < 90.0:
                return "mqtt_only"
            return "offline"
        # Not yet probed or no IP
        if self.lwt_status == "offline":
            return "offline"
        if self.status_state == "online" or (self.last_mqtt_seen > 0 and (now - self.last_mqtt_seen) < 120.0):
            return "likely_online"
        return "offline"

    def to_dict(self, now: float | None = None) -> dict[str, Any]:
        return {
            "device_id": self.device_id,
            "name": self.name or self.device_id,
            "model": self.model,
            "manufacturer": self.manufacturer,
            "sw_version": self.sw_version,
            "has_ota": self.has_ota,
            "ota_project": self.ota_project,
            "ota_server": self.ota_server,
            "current_version": self.current_version,
            "base_version": self.base_version,
            "ota_trigger_topic": self.ota_trigger_topic,
            "ota_server_set_topic": self.ota_server_set_topic,
            "ip_address": self.ip_address,
            "has_valid_ip": self.has_valid_ip(),
            "logs_url": f"http://{self.ip_address}/logs/" if self.has_valid_ip() else "",
            "compile_date": self.compile_date,
            "boot_time": self.boot_time,
            "reboot_reason": self.reboot_reason,
            "firmware_size": self.firmware_size,
            "free_iram": self.free_iram,
            "free_iram_at_boot": self.free_iram_at_boot,
            "free_spiram": self.free_spiram,
            "fs_used_space": self.fs_used_space,
            "temperature": self.temperature,
            "battery": self.battery,
            "active_game": self.active_game,
            "lwt_status": self.lwt_status,
            "status_state": self.status_state,
            "last_mqtt_seen": self.last_mqtt_seen,
            "tcp_reachable": self.tcp_reachable,
            "tcp_latency_ms": self.tcp_latency_ms,
            "last_probe_time": self.last_probe_time,
            "connectivity": self.connectivity_status(now),
            "entities": [
                e.to_dict() for e in sorted(self.entities.values(), key=lambda x: x.object_id)
            ],
        }


_DIAGNOSTIC_FIELD_MAP: dict[str, str] = {
    "ip_address": "ip_address",
    "compile_date": "compile_date",
    "boot_time": "boot_time",
    "reboot_reason": "reboot_reason",
    "firmware_size": "firmware_size",
    "free_iram": "free_iram",
    "free_iram_at_boot": "free_iram_at_boot",
    "free_spiram": "free_spiram",
    "fs_used_space": "fs_used_space",
    "temperature": "temperature",
    "batt": "battery",
    "battery": "battery",
    "game": "active_game",
}

_OTA_ENTITY_IDS = {"ota_project", "ota_server", "ota_trigger", "current_version", "base_version"}


def _create_mqtt_client() -> Any:
    if mqtt is None:
        raise RuntimeError("paho-mqtt is not installed. Run: pip install paho-mqtt")
    if hasattr(mqtt, "CallbackAPIVersion"):
        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    return mqtt.Client()


class MqttDeviceStore:
    """Connects to MQTT, scrapes HA discovery + HAPPY state topics, and stores DeviceRecords."""

    def __init__(
        self,
        broker: str,
        broker_port: int = 1883,
        user: str | None = None,
        password: str | None = None,
        event_bus: EventBus | None = None,
        on_entity_value: Callable[[str, str, str], None] | None = None,
    ) -> None:
        self._broker = broker
        self._broker_port = broker_port
        self._user = user
        self._password = password
        self._bus = event_bus or EventBus()
        self._on_entity_value = on_entity_value

        self._lock = threading.RLock()
        self._devices: dict[str, DeviceRecord] = {}
        self._state_topic_index: dict[str, tuple[str, str]] = {}
        self._extra_subscriptions: set[str] = set()
        self._connected = False
        self._last_error: str = ""
        self._client: Any = None

    @property
    def connected(self) -> bool:
        with self._lock:
            return self._connected

    @property
    def last_error(self) -> str:
        with self._lock:
            return self._last_error

    def start(self) -> None:
        if not self._broker:
            self._last_error = "No MQTT broker configured"
            return
        client = _create_mqtt_client()
        if self._user and self._password:
            client.username_pw_set(self._user, self._password)
        client.on_connect = self._on_connect
        client.on_disconnect = self._on_disconnect
        client.on_message = self._on_message
        client.reconnect_delay_set(min_delay=1, max_delay=15)
        self._client = client

        try:
            client.connect_async(self._broker, self._broker_port, keepalive=30)
            client.loop_start()
        except Exception as exc:
            with self._lock:
                self._last_error = str(exc)
            print(f"[OTA] MQTT start failed ({self._broker}:{self._broker_port}): {exc}", flush=True)

    def stop(self) -> None:
        if self._client is not None:
            try:
                self._client.loop_stop()
                self._client.disconnect()
            except Exception:
                pass
            self._client = None

    def publish(self, topic: str, payload: str, qos: int = 0, retain: bool = False) -> bool:
        client = self._client
        if client is None:
            return False
        info = client.publish(topic, payload=payload, qos=qos, retain=retain)
        try:
            info.wait_for_publish(timeout=5.0)
        except Exception:
            pass
        return True

    def _on_connect(self, client: Any, _userdata: Any, _flags: Any, _reason_code: Any, *_args: Any) -> None:
        with self._lock:
            self._connected = True
            self._last_error = ""
            extra = list(self._extra_subscriptions)
        topics = [
            ("homeassistant/+/+/+/config", 0),
            ("+/+/state", 0),
            ("+/status", 0),
        ] + [(t, 0) for t in extra]
        client.subscribe(topics)
        self._bus.publish("mqtt_status", {"connected": True, "error": ""})

    def _on_disconnect(self, _client: Any, _userdata: Any, *_args: Any) -> None:
        with self._lock:
            self._connected = False
        self._bus.publish("mqtt_status", {"connected": False, "error": self._last_error})

    def _on_message(self, _client: Any, _userdata: Any, msg: Any) -> None:
        payload = msg.payload.decode("utf-8", errors="replace").strip()
        self.ingest_message(msg.topic, payload, retained=bool(getattr(msg, "retain", False)))

    def _get_or_create_device(self, device_id: str) -> DeviceRecord:
        dev = self._devices.get(device_id)
        if dev is None:
            dev = DeviceRecord(device_id=device_id)
            self._devices[device_id] = dev
        return dev

    def ingest_message(self, topic: str, payload: str, retained: bool = False, now: float | None = None) -> None:
        """Process an incoming MQTT message (callable directly in unit tests)."""
        ts = now if now is not None else time.time()
        parts = topic.split("/")

        # 1. Home Assistant MQTT discovery: homeassistant/<domain>/<device_id>/<object_id>/config
        if len(parts) == 5 and parts[0] == "homeassistant" and parts[4] == "config":
            self._ingest_discovery(parts[1], parts[2], parts[3], payload, ts)
            return

        # 2. LWT availability topic: <device_id>/status
        if len(parts) == 2 and parts[1] == "status":
            device_id = parts[0]
            if device_id == "homeassistant":
                return
            with self._lock:
                dev = self._get_or_create_device(device_id)
                dev.lwt_status = payload.lower()
                if not retained:
                    dev.last_mqtt_seen = ts
                snapshot = dev.to_dict(ts)
            self._bus.publish("device_update", snapshot)
            return

        # 3. Direct indexed state_topic from HA discovery (covers custom topic layouts too)
        indexed = self._state_topic_index.get(topic)
        if indexed is not None:
            device_id, object_id = indexed
            self._ingest_entity_state(device_id, object_id, topic, payload, retained, ts)
            return

        # 4. Standard HAPPY state topic: <device_id>/<object_id>/state
        if len(parts) == 3 and parts[2] == "state":
            device_id, object_id = parts[0], parts[1]
            if device_id == "homeassistant":
                return
            self._ingest_entity_state(device_id, object_id, topic, payload, retained, ts)

    def _ingest_discovery(
        self, domain: str, node_id: str, object_id: str, payload: str, ts: float
    ) -> None:
        if not payload:
            return
        try:
            doc = json.loads(payload)
        except json.JSONDecodeError:
            return
        if not isinstance(doc, dict):
            return

        dev_info = doc.get("device") if isinstance(doc.get("device"), dict) else {}
        identifiers = dev_info.get("identifiers")
        device_id = node_id
        if isinstance(identifiers, list) and identifiers and isinstance(identifiers[0], str):
            device_id = identifiers[0]
        elif isinstance(identifiers, str) and identifiers:
            device_id = identifiers

        state_topic = str(doc.get("state_topic") or doc.get("stat_t") or "")
        command_topic = str(doc.get("command_topic") or doc.get("cmd_t") or "")
        subscribe_extra: str | None = None

        with self._lock:
            dev = self._get_or_create_device(device_id)
            if dev_info.get("name"):
                dev.name = str(dev_info["name"])
            if dev_info.get("model"):
                dev.model = str(dev_info["model"])
            if dev_info.get("manufacturer"):
                dev.manufacturer = str(dev_info["manufacturer"])
            if dev_info.get("sw_version"):
                dev.sw_version = str(dev_info["sw_version"])

            ent = dev.entities.get(object_id) or EntityInfo(object_id=object_id)
            ent.domain = domain
            if doc.get("name"):
                ent.name = str(doc["name"])
            if doc.get("unit_of_measurement"):
                ent.unit = str(doc["unit_of_measurement"])
            if doc.get("icon"):
                ent.icon = str(doc["icon"])
            if doc.get("entity_category"):
                ent.entity_category = str(doc["entity_category"])
            if doc.get("device_class"):
                ent.device_class = str(doc["device_class"])
            if state_topic:
                ent.state_topic = state_topic
                self._state_topic_index[state_topic] = (device_id, object_id)
                # Subscribe dynamically if this state_topic doesn't match +/+/state
                st_parts = state_topic.split("/")
                if not (len(st_parts) == 3 and st_parts[2] == "state"):
                    if state_topic not in self._extra_subscriptions:
                        self._extra_subscriptions.add(state_topic)
                        subscribe_extra = state_topic
            if command_topic:
                ent.command_topic = command_topic
            dev.entities[object_id] = ent

            if object_id == "ota_trigger" and command_topic:
                dev.has_ota = True
                dev.ota_trigger_topic = command_topic
            elif object_id == "ota_server" and command_topic:
                dev.has_ota = True
                dev.ota_server_set_topic = command_topic
            elif object_id in _OTA_ENTITY_IDS:
                dev.has_ota = True

            if dev.has_ota:
                if not dev.ota_trigger_topic:
                    dev.ota_trigger_topic = f"{device_id}/ota_trigger/set"
                if not dev.ota_server_set_topic:
                    dev.ota_server_set_topic = f"{device_id}/ota_server/set"

            snapshot = dev.to_dict(ts)

        if subscribe_extra and self._client is not None and self.connected:
            try:
                self._client.subscribe(subscribe_extra, 0)
            except Exception:
                pass

        self._bus.publish("device_update", snapshot)

    def _ingest_entity_state(
        self,
        device_id: str,
        object_id: str,
        topic: str,
        payload: str,
        retained: bool,
        ts: float,
    ) -> None:
        with self._lock:
            dev = self._get_or_create_device(device_id)
            if not retained:
                dev.last_mqtt_seen = ts

            ent = dev.entities.get(object_id) or EntityInfo(object_id=object_id)
            ent.value = payload
            ent.state_topic = ent.state_topic or topic
            ent.updated_at = ts
            dev.entities[object_id] = ent

            if object_id == "ota_project":
                dev.has_ota = True
                dev.ota_project = payload
            elif object_id == "ota_server":
                dev.has_ota = True
                dev.ota_server = payload
            elif object_id == "current_version":
                dev.has_ota = True
                dev.current_version = payload
            elif object_id == "base_version":
                dev.has_ota = True
                dev.base_version = payload
            elif object_id == "status":
                dev.status_state = payload.lower()
                if payload.lower() == "online":
                    dev.lwt_status = "online"
            elif object_id in _DIAGNOSTIC_FIELD_MAP:
                setattr(dev, _DIAGNOSTIC_FIELD_MAP[object_id], payload)

            if dev.has_ota:
                if not dev.ota_trigger_topic:
                    dev.ota_trigger_topic = f"{device_id}/ota_trigger/set"
                if not dev.ota_server_set_topic:
                    dev.ota_server_set_topic = f"{device_id}/ota_server/set"

            snapshot = dev.to_dict(ts)

        if self._on_entity_value:
            self._on_entity_value(device_id, object_id, payload)
        self._bus.publish("device_update", snapshot)

    def update_probe_result(
        self, device_id: str, reachable: bool, latency_ms: float | None, now: float | None = None
    ) -> None:
        ts = now if now is not None else time.time()
        snapshot = None
        with self._lock:
            dev = self._devices.get(device_id)
            if dev is None:
                return
            changed = (dev.tcp_reachable != reachable) or (
                latency_ms is not None
                and (dev.tcp_latency_ms is None or abs(dev.tcp_latency_ms - latency_ms) >= 5.0)
            )
            dev.tcp_reachable = reachable
            dev.tcp_latency_ms = round(latency_ms, 1) if latency_ms is not None else None
            dev.last_probe_time = ts
            if changed:
                snapshot = dev.to_dict(ts)
        if snapshot is not None:
            self._bus.publish("device_update", snapshot)

    def list_devices(self) -> list[dict[str, Any]]:
        now = time.time()
        with self._lock:
            return [
                d.to_dict(now)
                for d in sorted(
                    self._devices.values(),
                    key=lambda x: (not x.has_ota, x.connectivity_status(now) != "online", x.device_id),
                )
            ]

    def get_device(self, device_id: str) -> DeviceRecord | None:
        with self._lock:
            return self._devices.get(device_id)

    def find_device_by_ip(self, ip: str) -> DeviceRecord | None:
        with self._lock:
            for dev in self._devices.values():
                if dev.ip_address == ip:
                    return dev
            return None

    def devices_with_ips(self) -> list[tuple[str, str]]:
        with self._lock:
            return [(d.device_id, d.ip_address) for d in self._devices.values() if d.has_valid_ip()]
