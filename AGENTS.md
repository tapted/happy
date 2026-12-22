# `happy` — Project Guide for AI Agents

HAPPY (Home Assistant Plus Plus — Your-way) is a standalone, zero-exception, zero-allocation-hot-path C++26 ESP-IDF component providing protocol-agnostic smart home entities and transports (MQTT Auto-Discovery, embedded HTTP dashboard), consumed as a git submodule across multiple ESP32 projects.

**Read first:**
- [`README.md`](README.md) — Design philosophy (*Hardware-First, Protocol-Second*), Entities vs. Transports architecture, and Quick Start.
- [`scripts/README.md`](scripts/README.md) — `ota_push.py` and the `ota_manager` web dashboard tooling.

---

## 1. Repository Boundaries & Component Layout

- **Standalone ESP-IDF Component:** `happy` is registered via [`CMakeLists.txt`](CMakeLists.txt) and must remain free of consumer-specific headers, board pinouts, or Kconfig symbols (`CONFIG_DONGLEY_*`, `CONFIG_ESPUCK_*`, etc.).
- **Required Sibling Dependencies:**
  - `espbase` (`espbase/intrusive_list.hpp`, `espbase/main_loop.hpp`, `espbase/esp_result.hpp`, `espbase/nvs_store.hpp`, `espbase/esp_task.hpp`, `espbase/pm_lock.hpp`)
  - `stack_json` (`stack_json/buffer.hpp`, `stack_json/printer.hpp`, `stack_json/json.hpp`)
- **`REQUIRES` vs. `PRIV_REQUIRES`:**
  - Keep `REQUIRES` minimal — only components whose headers are `#include`d in public `src/happy/**/*.hpp` headers (currently `esp_driver_gpio`, `espbase`, `stack_json`).
  - Forward-declare ESP-IDF types in public headers (as `mqtt_device.hpp` and `http_dashboard.hpp` do) and place implementation-only dependencies in `PRIV_REQUIRES`.
  - When adding a new `.cpp` file under `src/happy/`, add it to `HAPPY_SRCS` in [`CMakeLists.txt`](CMakeLists.txt) (and to [`tests/CMakeLists.txt`](tests/CMakeLists.txt) if covered by host unit tests).

---

## 2. Optional Component Dependencies (Build-Time Enforcement)

Optional hardware drivers (such as `esp-idf-lib/dht`) must **not** rely on `#if __has_include(...)` with a silent runtime fallback (`ESP_ERR_NOT_SUPPORTED`):
- A silent fallback turns a missing or misnamed CMake dependency into a runtime failure instead of a build failure.
- Checking `__has_include` in a header is also fragile: a consumer (`main`) may have the managed component on its own include path even when `happy` itself was not linked against it.

### Required Pattern for Optional Components

1. **Detect and export from [`CMakeLists.txt`](CMakeLists.txt)** using `happy_optional_component()` **after** `idf_component_register()` and **after** the `if(CMAKE_BUILD_EARLY_EXPANSION) return() endif()` guard:
   ```cmake
   happy_optional_component(HAPPY_HAS_DHT esp-idf-lib__dht dht)
   ```
   - `BUILD_COMPONENTS` is an ESP-IDF build property (`idf_build_get_property(build_components BUILD_COMPONENTS)`), **not** a plain CMake variable, and is only populated after early expansion.
   - Always list the managed-component namespace-prefixed name (e.g., `esp-idf-lib__dht`) as well as the bare name (`dht`) in case a consumer vendors the component locally.
   - When found, `happy_optional_component()` links the component `PRIVATE` into `${COMPONENT_LIB}` and exports a `PUBLIC` compile definition `HAPPY_HAS_<FEATURE>=1`.

2. **Fail fast at compile time in the public header** (`src/happy/sensors/<feature>.hpp`):
   ```cpp
   #pragma once

   #if !defined(HAPPY_HAS_<FEATURE>) && !defined(HAPPY_<FEATURE>_MOCK)
   #error "<Class> requires the <namespace>/<component> component (add it to idf_component.yml)."
   #endif
   ```
   This guarantees that any consumer including the header without the backing component gets an immediate, actionable compile error instead of a runtime `ESP_ERR_NOT_SUPPORTED`.

3. **Guard the `.cpp` translation unit** (`src/happy/sensors/<feature>.cpp`):
   - Wrap the file in `#if defined(HAPPY_HAS_<FEATURE>) || defined(HAPPY_<FEATURE>_MOCK)` so consumers that do not use the feature still compile `happy` cleanly (as an empty TU).
   - Inside the file, guard hardware-driver includes and calls with `#if defined(HAPPY_HAS_<FEATURE>)` (unconditionally `#include`ing the driver header so a broken include path is a hard error).

4. **Enable host unit tests** in [`tests/CMakeLists.txt`](tests/CMakeLists.txt) by adding `HAPPY_<FEATURE>_MOCK` to `target_compile_definitions(happy_tests PRIVATE ...)` so test subclasses can mock hardware I/O without the ESP-IDF driver.

---

## 3. Web Dashboard SPA (`web/`)

- `CMakeLists.txt` bundles and gzips `web/src/*` via `esbuild` into `${CMAKE_CURRENT_BINARY_DIR}/happy_generated/dashboard.html.gz` and embeds it into `happy` with `EMBED_FILES`.
- `web/node_modules/esbuild` must be installed (`npm --prefix web install`) before building ESP-IDF firmware.
- Host tests define `HAPPY_HTTP_DASHBOARD_NO_EMBED` and pass `html_gz_override` in `HttpDashboardConfig`.

---

## 4. Verification Checklist

When changing `happy`:
1. **Run host unit tests** (`deps/happy/tests/`):
   - Reconfigure with `-DFETCHCONTENT_UPDATES_DISCONNECTED=ON` if `_deps/` is already populated, build `happy_tests`, and run `ctest --output-on-failure`.
2. **Build an ESP-IDF consumer** (e.g., `dongley` with `idf.py build`):
   - Confirm no new warnings under `-Wall -Wextra -Wunused`.
   - For optional components, verify the symbol is linked in the consumer's `.map` file (e.g., `dht_read_data` for `HAPPY_HAS_DHT`).
