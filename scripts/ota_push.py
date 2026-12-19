#!/usr/bin/env python3
import argparse
import json
import os
import subprocess
import socket
import threading
import time
import webbrowser
from http.server import SimpleHTTPRequestHandler, HTTPServer
import paho.mqtt.client as mqtt
import paho.mqtt.publish as publish

OTA_PORT = 8032

download_started = threading.Event()
download_finished = threading.Event()
esp_ip = None
browser_opened = False

class OtaRequestHandler(SimpleHTTPRequestHandler):
    def do_GET(self):
        global esp_ip, browser_opened
        print(f"[OTA] Serving to {self.client_address[0]}: {self.path}...")
        if esp_ip is None and not self.client_address[0].startswith('127.'):
            esp_ip = self.client_address[0]
        
        # Open the SPA when the manifest is pulled
        is_manifest = self.path.endswith('manifest.json')
        if is_manifest and esp_ip and not browser_opened:
            print(f"[OTA] Opening Live Logs at http://{esp_ip}/", flush=True)
            webbrowser.open(f"http://{esp_ip}/logs/")
            browser_opened = True

        is_bin = self.path.endswith('.bin')
        
        if is_bin:
            print(f"\n[OTA] ESP32 requested {self.path}. Streaming to flash...", flush=True)
            download_started.set()
            
        # This call blocks while the file is transmitted over the socket
        super().do_GET() 
        
        if is_bin:
            print(f"\n[OTA] Transfer complete! ESP32 should now reboot.", flush=True)
            download_finished.set()

    def log_message(self, format, *args):
        print(f"[HTTP] {self.client_address[0]} - {format%args}", flush=True)

def get_local_ip():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(('10.255.255.255', 1))
            return s.getsockname()[0]
        except Exception:
            return '127.0.0.1'

def get_git_hash(repo_dir):
    try:
        return subprocess.check_output(
            ['git', 'rev-parse', '--short', 'HEAD'], 
            cwd=repo_dir
        ).decode('utf-8').strip()
    except Exception:
        return "nogit"

def load_ota_state(repo_dir):
    state_file = os.path.join(repo_dir, '.ota_revision.json')
    if os.path.exists(state_file):
        try:
            with open(state_file, 'r') as f:
                data = json.load(f)
                if isinstance(data, dict):
                    return data
        except Exception:
            pass
    return {}

def save_ota_state(repo_dir, state):
    state_file = os.path.join(repo_dir, '.ota_revision.json')
    with open(state_file, 'w') as f:
        json.dump(state, f, indent=2)

def get_dynamic_version(repo_dir, base_version):
    state = load_ota_state(repo_dir)
    current_hash = get_git_hash(repo_dir)
    rev = 1

    # If the git hash hasn't changed, increment the counter
    if state.get("hash") == current_hash:
        rev = state.get("rev", 0) + 1

    state["hash"] = current_hash
    state["rev"] = rev
    save_ota_state(repo_dir, state)

    return f"{base_version}-{current_hash}-r{rev}"

def load_ota_config(repo_dir, config_path=None):
    path = config_path or os.path.join(repo_dir, '.ota_config.json')
    if not os.path.exists(path):
        return {}
    try:
        with open(path, 'r') as f:
            data = json.load(f)
            return data if isinstance(data, dict) else {}
    except Exception as e:
        print(f"[OTA] Warning: failed to parse {path}: {e}", flush=True)
        return {}

def normalize_url(url):
    u = url.strip().rstrip('/')
    if u and '://' not in u:
        u = f"http://{u}"
    return u

def print_big_warning(title, lines):
    border = "!" * 72
    print(f"\n{border}", flush=True)
    print(f"  WARNING: {title}", flush=True)
    for line in lines:
        print(f"  {line}", flush=True)
    print(f"{border}\n", flush=True)

def create_mqtt_client():
    if hasattr(mqtt, "CallbackAPIVersion"):
        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    return mqtt.Client()

def prompt_yes_no(prompt):
    try:
        answer = input(prompt).strip().lower()
    except EOFError:
        return False
    return answer in ('y', 'yes')

def select_discovered_device(repo_dir, expected_project, devices):
    """Pick a device matching expected_project from discovered MQTT devices.

    devices: dict[device_prefix, {"project": str|None, "server": str|None}]
    Returns selected device_prefix or None to abort.
    """
    matching = sorted(
        dev for dev, info in devices.items() if info.get("project") == expected_project
    )
    others = sorted(
        dev for dev, info in devices.items() if info.get("project") != expected_project
    )

    if len(matching) == 1:
        chosen = matching[0]
        print(f"[OTA] Auto-selected '{chosen}' (only device matching project '{expected_project}').", flush=True)
        return chosen

    if len(matching) == 0:
        lines = [f"No MQTT devices found with ota_project == '{expected_project}'."]
        if others:
            lines.append("Other devices seen on broker:")
            for dev in others:
                proj = devices[dev].get("project") or "(unset)"
                lines.append(f"  - {dev}  (ota_project: {proj})")
        else:
            lines.append("No retained +/ota_project/state messages were seen on the broker.")
        lines.append("Check that the right preset is selected, or set OTA_DEVICE=<device> to target explicitly.")
        print_big_warning("NO MATCHING OTA DEVICES FOUND", lines)
        return None

    # Multiple matching devices — prompt with last-used device as default.
    ota_state = load_ota_state(repo_dir)
    last_devices = ota_state.get("last_devices") if isinstance(ota_state.get("last_devices"), dict) else {}
    last_used = last_devices.get(expected_project)
    default_idx = matching.index(last_used) if last_used in matching else 0

    print(f"\n[OTA] Multiple devices match project '{expected_project}':", flush=True)
    for idx, dev in enumerate(matching, start=1):
        srv = devices[dev].get("server") or "(unset)"
        tag = "  [default]" if (idx - 1) == default_idx else ""
        print(f"  [{idx}] {dev}  (server: {srv}){tag}", flush=True)

    while True:
        try:
            raw = input(f"Select device [{default_idx + 1}] (or 'q' to abort): ").strip()
        except EOFError:
            print(f"[OTA] Non-interactive stdin; using default '{matching[default_idx]}'.", flush=True)
            chosen = matching[default_idx]
            break
        if raw == "":
            chosen = matching[default_idx]
            break
        if raw.lower() in ('q', 'quit', 'exit'):
            print("[OTA] Aborted.", flush=True)
            return None
        if raw.isdigit():
            choice = int(raw) - 1
            if 0 <= choice < len(matching):
                chosen = matching[choice]
                break
        if raw in matching:
            chosen = raw
            break
        print(f"Invalid selection '{raw}'. Enter 1-{len(matching)} or 'q'.", flush=True)

    last_devices[expected_project] = chosen
    ota_state["last_devices"] = last_devices
    save_ota_state(repo_dir, ota_state)
    return chosen

def resolve_and_preflight_mqtt(
    repo_dir, broker, broker_port, user, password, explicit_topic, expected_project, expected_url
):
    """Discover/validate target device and inspect retained ota_server/ota_project MQTT state.

    Returns the trigger topic (e.g. 'puck_1E80/ota_trigger/set') to publish to, or None to abort.
    """
    explicit_prefix = None
    if explicit_topic:
        parts = explicit_topic.rsplit('/', 2)
        if len(parts) == 3 and parts[2] == 'set':
            explicit_prefix = parts[0]
        else:
            print(f"[OTA] Cannot derive device prefix from topic '{explicit_topic}'; skipping MQTT pre-flight check.", flush=True)
            return explicit_topic

    devices = {}
    connected = threading.Event()
    server_updated = threading.Event()
    expected_norm = normalize_url(expected_url)
    watch_server_topic = [None]

    def on_connect(client, userdata, flags, reason_code, *args):
        if explicit_prefix:
            client.subscribe([
                (f"{explicit_prefix}/ota_server/state", 0),
                (f"{explicit_prefix}/ota_project/state", 0),
            ])
        else:
            client.subscribe([
                ("+/ota_server/state", 0),
                ("+/ota_project/state", 0),
            ])
        connected.set()

    def on_message(client, userdata, msg):
        payload = msg.payload.decode('utf-8', errors='replace').strip()
        parts = msg.topic.rsplit('/', 2)
        if len(parts) == 3 and parts[2] == 'state':
            prefix, entity = parts[0], parts[1]
            entry = devices.setdefault(prefix, {})
            if entity == 'ota_project':
                entry["project"] = payload
            elif entity == 'ota_server':
                entry["server"] = payload
        if watch_server_topic[0] and msg.topic == watch_server_topic[0] and normalize_url(payload) == expected_norm:
            server_updated.set()

    client = create_mqtt_client()
    if user and password:
        client.username_pw_set(user, password)
    client.on_connect = on_connect
    client.on_message = on_message

    try:
        client.connect(broker, broker_port, keepalive=30)
    except Exception as e:
        print(f"[OTA] Failed to connect to MQTT broker {broker}:{broker_port}: {e}", flush=True)
        return None

    client.loop_start()
    try:
        if not connected.wait(timeout=5.0):
            print(f"[OTA] Timed out connecting to MQTT broker {broker}:{broker_port}.", flush=True)
            return None

        # Wait briefly for retained messages on state topics.
        deadline = time.monotonic() + 1.5
        while time.monotonic() < deadline:
            if explicit_prefix:
                entry = devices.get(explicit_prefix, {})
                if "project" in entry and "server" in entry:
                    break
            time.sleep(0.05)

        if explicit_prefix:
            device_prefix = explicit_prefix
            trigger_topic = explicit_topic
        else:
            device_prefix = select_discovered_device(repo_dir, expected_project, devices)
            if not device_prefix:
                return None
            trigger_topic = f"{device_prefix}/ota_trigger/set"

        entry = devices.get(device_prefix, {})
        device_project = entry.get("project")
        device_server = entry.get("server")
        server_state_topic = f"{device_prefix}/ota_server/state"
        server_set_topic = f"{device_prefix}/ota_server/set"
        project_state_topic = f"{device_prefix}/ota_project/state"
        watch_server_topic[0] = server_state_topic

        # 1. Check project match — never offer to change ota_project automatically.
        if device_project is None:
            print_big_warning(
                "OTA PROJECT STATE UNKNOWN",
                [
                    f"No retained message received on '{project_state_topic}'.",
                    f"Pushing project: '{expected_project}'.",
                    "The device may be offline or has not published its state yet.",
                ],
            )
        elif device_project != expected_project:
            print_big_warning(
                "OTA PROJECT MISMATCH",
                [
                    f"Device '{device_prefix}' expects project : '{device_project or '(empty)'}'",
                    f"This build is pushing project   : '{expected_project}'",
                    "Refusing to auto-change ota_project (wrong board/preset could brick the device).",
                    "Fix the preset or update ota_project manually in Home Assistant if intentional.",
                ],
            )
            if not prompt_yes_no("Continue anyway? [y/N]: "):
                print("[OTA] Aborted due to project mismatch.", flush=True)
                return None

        # 2. Check server URL — auto-set if unset, otherwise warn and offer to update.
        def set_server_url_and_wait():
            server_updated.clear()
            print(f"[OTA] Setting {server_set_topic} -> {expected_url}", flush=True)
            info = client.publish(server_set_topic, payload=expected_url)
            info.wait_for_publish(timeout=5.0)
            print("[OTA] Waiting for ota_server update to propagate to device...", flush=True)
            if server_updated.wait(timeout=3.0):
                print(f"[OTA] Device confirmed ota_server = {devices.get(device_prefix, {}).get('server')}", flush=True)
                time.sleep(0.5)
            else:
                # Fallback settle wait in case device doesn't echo retained state immediately
                print("[OTA] No state echo yet; waiting 1.5s for propagation...", flush=True)
                time.sleep(1.5)

        if not device_server:
            print(f"[OTA] Device ota_server is unset; auto-configuring to {expected_url}", flush=True)
            set_server_url_and_wait()
        elif normalize_url(device_server) != expected_norm:
            print_big_warning(
                "OTA SERVER URL MISMATCH",
                [
                    f"Device '{device_prefix}' ota_server is : '{device_server}'",
                    f"This host is serving at         : '{expected_url}'",
                ],
            )
            if prompt_yes_no(f"Update device ota_server to '{expected_url}'? [y/N]: "):
                set_server_url_and_wait()
            else:
                print(f"[OTA] Keeping existing ota_server ('{device_server}').", flush=True)
        else:
            print(f"[OTA] Device MQTT config OK (project={device_project}, server={device_server})", flush=True)

        return trigger_topic
    finally:
        client.loop_stop()
        client.disconnect()

def main():
    parser = argparse.ArgumentParser(description="HAPPY Firmware Local OTA Server")
    parser.add_argument("--bin", required=True, help="Path to the compiled .bin file")
    parser.add_argument("--project", required=True, help="Project name")
    parser.add_argument("--base-version", required=True, help="Base Firmware version (e.g., 1.0.0)")
    parser.add_argument("--config", required=False, help="Path to .ota_config.json", default=None)
    parser.add_argument("--broker", required=False, help="MQTT Broker IP", default=None)
    parser.add_argument("--port", required=False, type=int, help="MQTT Broker Port", default=None)
    parser.add_argument("--topic", required=False, help="MQTT Trigger Topic (auto-discovered if omitted)", default=None)
    parser.add_argument("--user", required=False, help="MQTT Username", default=None)
    parser.add_argument("--password", required=False, help="MQTT Password", default=None)
    args = parser.parse_args()

    # We assume the script is run from the project root (where .git is)
    repo_dir = os.getcwd()
    cfg = load_ota_config(repo_dir, args.config)

    broker = args.broker or os.environ.get("OTA_BROKER") or cfg.get("broker")
    broker_port = args.port or int(os.environ.get("OTA_MQTT_PORT") or cfg.get("port") or 1883)
    user = args.user or os.environ.get("OTA_USER") or cfg.get("user")
    password = args.password or os.environ.get("OTA_PASSWORD") or cfg.get("password")

    if not broker:
        print(
            "[OTA] Error: MQTT broker not configured. Create '.ota_config.json' with "
            '{"broker": "...", "user": "...", "password": "..."} or pass --broker.',
            flush=True,
        )
        return

    explicit_topic = args.topic
    if not explicit_topic:
        env_device = os.environ.get("OTA_DEVICE", "").strip()
        if env_device:
            explicit_topic = env_device if '/' in env_device else f"{env_device}/ota_trigger/set"

    build_dir = os.path.dirname(os.path.abspath(args.bin))
    bin_filename = os.path.basename(args.bin)
    local_ip = get_local_ip()
    expected_url = f"http://{local_ip}:{OTA_PORT}"

    trigger_topic = resolve_and_preflight_mqtt(
        repo_dir, broker, broker_port, user, password, explicit_topic, args.project, expected_url
    )
    if not trigger_topic:
        return

    # Generate the dynamic version!
    dynamic_version = get_dynamic_version(repo_dir, args.base_version)
    
    manifest = {
        args.project: {
            "version": dynamic_version,
            "image": bin_filename
        }
    }
    
    manifest_path = os.path.join(build_dir, 'manifest.json')
    with open(manifest_path, 'w') as f:
        json.dump(manifest, f, indent=2)
    print(f"[OTA] Generated manifest.json -> Version: {dynamic_version}", flush=True)

    os.chdir(build_dir)
    server = HTTPServer(('0.0.0.0', OTA_PORT), OtaRequestHandler)
    server_thread = threading.Thread(target=server.serve_forever)
    server_thread.daemon = True
    server_thread.start()
    
    print(f"[OTA] Hosting firmware at {expected_url}", flush=True)
    print(f"[OTA] Pushing MQTT trigger to {trigger_topic} on {broker}:{broker_port}...", flush=True)
    
    time.sleep(0.5)
    try:
        auth_dict = None
        if user and password:
            auth_dict = {'username': user, 'password': password}
        publish.single(trigger_topic, payload="PRESS", hostname=broker, port=broker_port, auth=auth_dict)
    except Exception as e:
        print(f"[OTA] Failed to publish MQTT message: {e}", flush=True)
        server.shutdown()
        return

    print("[OTA] Waiting for ESP32 to begin download...", flush=True)
    
    # Timeout 1: 30 seconds for the ESP32 to receive MQTT and ask for the binary
    if not download_started.wait(timeout=30.0):
        print("[OTA] Timeout! ESP32 did not request the binary. Check device logs.", flush=True)
        server.shutdown()
        return
        
    # Timeout 2: 300 seconds for the binary to finish streaming and flashing
    if not download_finished.wait(timeout=300.0):
        print("[OTA] Timeout! Transfer stalled or ESP32 crashed during flash.", flush=True)
    
    # Safe exit once the second event triggers
    server.shutdown()
    server_thread.join()

if __name__ == "__main__":
    main()