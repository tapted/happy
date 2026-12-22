# ESP32 Local OTA Development Workflow (`ota_push.py` & `ota_manager`)

This library includes two local Over-The-Air (OTA) development tools:

- **`ota_push.py`** (`idf.py ota`): One-shot CLI build & push for quick terminal updates.
- **`ota_manager/`** (VS Code task / standalone script): Persistent local web dashboard & multi-preset OTA server
  that scrapes MQTT for all devices, shows live diagnostics & Wi-Fi reachability, watches all
  `CMakePresets.json` builds, and provides 1-click pushes with live progress bars and `Open Logs`.

## 🧠 Context: The Architecture

Managing firmware versions during rapid local development presents a classic "Chicken and Egg"
problem:

1. If the ESP32 doesn't see a *newer* version number in the update manifest, it will refuse to
   download the binary.
2. If you hardcode the version in C++ or CMake, you have to manually bump it every single build, or
   the ESP32 will ignore the update.
3. If you use a Git Hash for the version, the version only changes when you make a commit—which you
   don't want to do for every minor edit during local debugging.

**The Solution:** We decouple the firmware version from the C++ compiler. When you run `idf.py ota`,
the build compiles the binary and hands off to `ota_push.py`. The script discovers (or validates) the
target device over MQTT, verifies its project name and OTA server URL, generates a `manifest.json`
with an auto-incrementing local revision (`1.0.0-a1b2c3d-r4`), hosts the build directory over HTTP,
and pokes the ESP32 via MQTT.

The ESP32 trusts the version string in the manifest. Once it successfully downloads and flashes the
new binary, it saves the version string to NVS so it knows its own identity on the next boot.

---

## 🚀 Setup & Installation

### 1. Prerequisites

Install the Paho MQTT Python client (`v1.x` or `v2.x`) in the Python environment used by `idf.py`:

```bash
pip install paho-mqtt
```

### 2. Local MQTT Configuration (`.ota_config.json`)

Create a `.ota_config.json` file in your project root so broker details and credentials stay out of
`CMakeLists.txt` and version control:

```json
{
  "broker": "10.1.0.201",
  "port": 1883,
  "user": "mqtt_user",
  "password": "mqtt_password"
}
```

- `port`, `user`, and `password` are optional (`port` defaults to `1883`).
- Every setting can also be overridden via CLI flags (`--broker`, `--port`, `--user`, `--password`,
  `--config`) or environment variables (`OTA_BROKER`, `OTA_MQTT_PORT`, `OTA_USER`, `OTA_PASSWORD`).
  Precedence is **CLI flags → environment variables → `.ota_config.json`**.

### 3. Git Configuration

Ignore both the local credentials file and the local revision/last-device state file in your
`.gitignore`:

```text
# Local OTA credentials and revision tracker
.ota_config.json
.ota_revision.json
```

### 4. CMake Integration

Add the `ota` custom target to your **root `CMakeLists.txt`** (not `main/CMakeLists.txt`):

```cmake
# --- Local Network OTA Target ---

# Fallback base version if not defined earlier in CMake
if(NOT PROJECT_VER)
    set(PROJECT_VER "1.0.0")
endif()

# Prefer ESP-IDF's venv (${PYTHON}) over `python3`, which bypasses Windows venvs
if(DEFINED PYTHON AND NOT PYTHON STREQUAL "")
    set(_OTA_PYTHON "${PYTHON}")
else()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_OTA_PYTHON "${Python3_EXECUTABLE}")
endif()

add_custom_target(ota
    DEPENDS app
    COMMAND "${_OTA_PYTHON}" -u "${CMAKE_SOURCE_DIR}/deps/happy/scripts/ota_push.py"
        --bin "${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bin"
        --project "${CMAKE_PROJECT_NAME}"
        --base-version "${PROJECT_VER}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Building and pushing OTA update to ESP32..."
    USES_TERMINAL
)
```

#### Multi-Board / `CMakePresets.json` Projects

If you build multiple hardware variants from one repo using `CMakePresets.json`, you can prevent
accidentally flashing one board's binary onto another by tagging `--project` with the preset name:

1. In each preset's `cacheVariables`, expose `"MY_PRESET": "${presetName}"`.
2. In root `CMakeLists.txt` (before `project(...)`), compute
   `OTA_PROJECT_NAME` (e.g. `myproj_default` / `myproj_knob`), pass `--project ${OTA_PROJECT_NAME}`
   to `ota_push.py`, and expose it as a compile definition to your firmware.
3. Pass that compile definition as the second argument to `OtaController`:
   ```cpp
   HAPPY::Entities::OtaController ota_controller{"1.0.0", MY_OTA_PROJECT_NAME};
   ```
   `ota_project` defaults to `default_project` (or `esp_app_get_description()->project_name` when
   omitted), while still letting any NVS-persisted value take precedence on `load()`.

---

## 🛠️ Usage

Push an update to a matching device on your LAN:

```bash
idf.py ota
# Or with CMake presets:
idf.py --preset default ota
idf.py --preset knob ota
```

### Selecting a Target Device

Target resolution follows this order:

1. **`--topic` CLI flag** (e.g. `--topic puck_1E80/ota_trigger/set`)
2. **`OTA_DEVICE` environment variable** — pass either a device prefix (`puck_1E80`) or a full
   trigger topic (`puck_1E80/ota_trigger/set`):
   ```powershell
   $env:OTA_DEVICE = "puck_1E80"; idf.py --preset default ota
   ```
   ```bash
   OTA_DEVICE=puck_1E80 idf.py --preset default ota
   ```
3. **Automatic MQTT discovery (default when neither is set):**
   `ota_push.py` subscribes to `+/ota_project/state` and `+/ota_server/state` and filters to devices
   whose `ota_project` matches `--project`:
   - **1 matching device:** auto-selected immediately.
   - **Multiple matching devices:** displays a numbered picker showing each device's current
     `ota_server`, with the last-used device for that project as the default (press Enter to repeat).
   - **0 matching devices:** prints a warning listing any other devices seen on the broker (along
     with their `ota_project`) and aborts.

### What Happens Under the Hood?

1. **Compilation:** `ninja` rebuilds the `.bin` if any source files changed.
2. **MQTT Discovery & Pre-Flight Checks:**
   - **Project safety check:** If the target device's `ota_project` does not match `--project`,
     `ota_push.py` prints a prominent warning and asks for confirmation (aborting by default). It
     **never** offers to auto-change `ota_project`, preventing accidental cross-board flashes.
   - **Server URL check:** Compares the device's `ota_server` against `http://<local-ip>:8032`
     (normalizing optional `http://` scheme and trailing `/`):
     - If **unset/empty**, `ota_push.py` automatically publishes `http://<local-ip>:8032` to
       `<device>/ota_server/set` and waits for the device to echo the updated state before
       triggering OTA.
     - If **set to a different URL**, `ota_push.py` prints a warning and offers to update
       `ota_server` on the device (and waits for propagation if accepted).
3. **Version Generation:** Tracks your current Git commit hash in `.ota_revision.json`. If the hash
   hasn't changed since the last OTA, it increments `-r#` (`r1` → `r2`); on a new commit, it resets
   to `r1`. (Also stores the last-selected device per project.)
4. **Manifest Creation:** Writes `manifest.json` into the build directory containing the project
   entry (`version` + `.bin` filename).
5. **Hosting & Trigger:** Starts a temporary HTTP server on port `8032` serving the build directory
   and publishes `"PRESS"` to `<device>/ota_trigger/set`.
6. **Download & Live Logs:** When the ESP32 pulls `manifest.json`, the script opens
   `http://<esp-ip>/logs/` in your browser. Once the `.bin` finishes streaming, the HTTP server
   shuts down and exits cleanly.

---

## 🖥️ Persistent Web Dashboard (`ota_manager`)

For managing multiple devices or iterating across presets, run `ota_manager` directly via Python
rather than as a CMake/Ninja target — a long-running Ninja target holds the `build/<preset>/` lock
and blocks parallel `idf.py build` runs.

```bash
python -u deps/happy/scripts/ota_manager/cli.py --project-name <cmake_project_name>
```

### VS Code Integration (Recommended)

VS Code only discovers `tasks.json` in the parent workspace's `.vscode/` directory (not inside
submodules). Add a dedicated background task to your project's `.vscode/tasks.json` so it runs in
its own VS Code terminal with zero Ninja lock:

```json
{
  "label": "OTA Manager",
  "type": "shell",
  "command": "python",
  "args": [
    "-u",
    "${workspaceFolder}/deps/happy/scripts/ota_manager/cli.py",
    "--project-name",
    "my_project"
  ],
  "options": {
    "cwd": "${workspaceFolder}"
  },
  "isBackground": true,
  "problemMatcher": [],
  "presentation": {
    "reveal": "always",
    "panel": "dedicated",
    "showReuseMessage": false,
    "clear": true
  }
}
```

*(On Windows with EIM, point `"command"` to a small `scripts/ota_manager.ps1` wrapper that resolves
your ESP-IDF Python venv automatically so the task works without activating an IDF shell first.)*

- Opens `http://localhost:8032/` in your default browser (if already running on port `8032`, it
  detects the existing instance and simply opens the tab).
- Reads the same `.ota_config.json` and `.ota_revision.json` as `ota_push.py` and requires **no
  additional pip packages** beyond `paho-mqtt`.
- Watches all presets in `CMakePresets.json` for rebuilds in real time, scrapes all HA/HAPPY MQTT
  devices and diagnostics, probes `<ip>:80` for live Wi-Fi reachability, and supports 1-click push,
  **Push All Compatible Online**, **Open Logs**, and live streaming progress bars.

---

## ⚠️ Firmware Requirements (C++ Side)

For this workflow to succeed, your ESP32 firmware must be configured to handle updates safely:

1. **`menuconfig` Settings:**
   - Enable HTTP for OTA (ESP-IDF requires HTTPS/TLS by default):
     `Component config -> ESP HTTPS OTA -> Allow HTTP for OTA`
   - Enable App Rollback to prevent bricking if new code crashes on boot:
     `Bootloader config -> App Rollback Support`

2. **NVS Versioning:**
   - `HAPPY::Entities::OtaController` saves the newly downloaded version string to NVS upon a
     successful `esp_https_ota()` flash before calling `esp_restart()`.

3. **Rollback Confirmation:**
   - With App Rollback enabled, new firmware boots in an unconfirmed state. Once your device
     successfully connects to Wi-Fi/MQTT, call `esp_ota_mark_app_valid_cancel_rollback()`. If you
     skip this (or crash before reaching it), the bootloader safely rolls back to the previous image
     on the next reboot.

---

## 🐛 Troubleshooting

- **`No matching OTA devices found`:** Make sure the device is connected to MQTT and has published
  its retained `ota_project/state`, and check the listed devices to verify you built the matching
  preset. You can also target a device directly with `OTA_DEVICE=<device_prefix>`.
- **`OTA PROJECT MISMATCH` warning:** The selected device expects a different `ota_project` than
  the preset you built. Switch presets (e.g. `--preset knob` vs `--preset default`), or update
  `ota_project` manually in Home Assistant if you are intentionally migrating the device.
- **`OTA SERVER URL MISMATCH` warning:** Your host IP changed (e.g. DHCP lease or switching Wi-Fi
  networks) or the device is pointed at another OTA server. Answer `y` at the prompt to update
  `ota_server` automatically.
- **Script times out waiting for download:** Ensure your development machine's firewall allows
  incoming TCP connections on port `8032` and that the ESP32 can route to your machine's local IP.
- **Update loops infinitely:** The ESP32 is failing to persist the new version string to NVS before
  rebooting, so it treats every trigger as a new version.
- **Firmware reverts to old version after successful OTA:** The new firmware crashed before calling
  `esp_ota_mark_app_valid_cancel_rollback()`, or that call is missing from your boot sequence.
