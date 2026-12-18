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

def get_dynamic_version(repo_dir, base_version):
    state_file = os.path.join(repo_dir, '.ota_revision.json')
    current_hash = get_git_hash(repo_dir)
    rev = 1

    # Read existing state
    if os.path.exists(state_file):
        try:
            with open(state_file, 'r') as f:
                state = json.load(f)
            # If the git hash hasn't changed, increment the counter
            if state.get("hash") == current_hash:
                rev = state.get("rev", 0) + 1
        except Exception:
            pass # Reset to 1 on parse error

    # Save new state
    with open(state_file, 'w') as f:
        json.dump({"hash": current_hash, "rev": rev}, f)

    return f"{base_version}-{current_hash}-r{rev}"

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

def preflight_check_mqtt(broker, user, password, trigger_topic, expected_project, expected_url):
    """Inspect retained ota_server/ota_project MQTT state before triggering OTA.

    Returns True to proceed with OTA, or False to abort.
    """
    parts = trigger_topic.rsplit('/', 2)
    if len(parts) != 3 or parts[2] != 'set':
        print(f"[OTA] Cannot derive device prefix from topic '{trigger_topic}'; skipping MQTT pre-flight check.", flush=True)
        return True

    device_prefix = parts[0]
    server_state_topic = f"{device_prefix}/ota_server/state"
    server_set_topic = f"{device_prefix}/ota_server/set"
    project_state_topic = f"{device_prefix}/ota_project/state"

    state = {}
    connected = threading.Event()
    server_updated = threading.Event()
    expected_norm = normalize_url(expected_url)

    def on_connect(client, userdata, flags, reason_code, *args):
        client.subscribe([(server_state_topic, 0), (project_state_topic, 0)])
        connected.set()

    def on_message(client, userdata, msg):
        payload = msg.payload.decode('utf-8', errors='replace').strip()
        state[msg.topic] = payload
        if msg.topic == server_state_topic and normalize_url(payload) == expected_norm:
            server_updated.set()

    client = create_mqtt_client()
    if user and password:
        client.username_pw_set(user, password)
    client.on_connect = on_connect
    client.on_message = on_message

    try:
        client.connect(broker, 1883, keepalive=30)
    except Exception as e:
        print(f"[OTA] Failed to connect to MQTT broker {broker}: {e}", flush=True)
        return False

    client.loop_start()
    try:
        if not connected.wait(timeout=5.0):
            print(f"[OTA] Timed out connecting to MQTT broker {broker}.", flush=True)
            return False

        # Wait briefly for retained messages on both state topics.
        deadline = time.monotonic() + 1.5
        while time.monotonic() < deadline:
            if server_state_topic in state and project_state_topic in state:
                break
            time.sleep(0.05)

        device_project = state.get(project_state_topic)
        device_server = state.get(server_state_topic)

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
                return False

        # 2. Check server URL — auto-set if unset, otherwise warn and offer to update.
        def set_server_url_and_wait():
            server_updated.clear()
            print(f"[OTA] Setting {server_set_topic} -> {expected_url}", flush=True)
            info = client.publish(server_set_topic, payload=expected_url)
            info.wait_for_publish(timeout=5.0)
            print("[OTA] Waiting for ota_server update to propagate to device...", flush=True)
            if server_updated.wait(timeout=3.0):
                print(f"[OTA] Device confirmed ota_server = {state.get(server_state_topic)}", flush=True)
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

        return True
    finally:
        client.loop_stop()
        client.disconnect()

def main():
    parser = argparse.ArgumentParser(description="HAPPY Firmware Local OTA Server")
    parser.add_argument("--bin", required=True, help="Path to the compiled .bin file")
    parser.add_argument("--project", required=True, help="Project name")
    parser.add_argument("--base-version", required=True, help="Base Firmware version (e.g., 1.0.0)")
    parser.add_argument("--broker", required=True, help="MQTT Broker IP")
    parser.add_argument("--topic", required=True, help="MQTT Trigger Topic")
    parser.add_argument("--user", required=False, help="MQTT Username", default=None)
    parser.add_argument("--password", required=False, help="MQTT Password", default=None)
    args = parser.parse_args()

    # We assume the script is run from the project root (where .git is)
    repo_dir = os.getcwd() 
    build_dir = os.path.dirname(os.path.abspath(args.bin))
    bin_filename = os.path.basename(args.bin)
    local_ip = get_local_ip()
    expected_url = f"http://{local_ip}:{OTA_PORT}"

    if not preflight_check_mqtt(
        args.broker, args.user, args.password, args.topic, args.project, expected_url
    ):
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
    print(f"[OTA] Pushing MQTT trigger to {args.topic} on {args.broker}...", flush=True)
    
    time.sleep(0.5)
    try:
        auth_dict = None
        if args.user and args.password:
            auth_dict = {'username': args.user, 'password': args.password}
        publish.single(args.topic, payload="PRESS", hostname=args.broker, auth=auth_dict)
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