(() => {
  const state = {
    serverUrl: "",
    broker: "",
    mqttConnected: false,
    mqttError: "",
    builds: [],
    devices: new Map(),
    jobs: new Map(),
    filter: "all",
    search: "",
    expanded: new Set(),
  };

  const els = {
    mqttPill: document.getElementById("mqtt-pill"),
    ssePill: document.getElementById("sse-pill"),
    serverUrlPill: document.getElementById("server-url-pill"),
    buildsGrid: document.getElementById("builds-grid"),
    buildsSubtitle: document.getElementById("builds-subtitle"),
    devicesGrid: document.getElementById("devices-grid"),
    deviceCount: document.getElementById("device-count"),
    searchInput: document.getElementById("search-input"),
    filterChips: document.getElementById("filter-chips"),
    btnProbe: document.getElementById("btn-probe"),
    btnPushAll: document.getElementById("btn-push-all"),
    modalBackdrop: document.getElementById("modal-backdrop"),
    modalTitle: document.getElementById("modal-title"),
    modalBody: document.getElementById("modal-body"),
    modalCancel: document.getElementById("modal-cancel"),
    modalConfirm: document.getElementById("modal-confirm"),
    toastContainer: document.getElementById("toast-container"),
  };

  let modalConfirmHandler = null;

  function esc(str) {
    if (str === null || str === undefined) return "";
    return String(str)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  function formatBytes(val) {
    const n = Number(val);
    if (!Number.isFinite(n) || n <= 0) return String(val || "—");
    if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(2)} MB`;
    if (n >= 1024) return `${(n / 1024).toFixed(1)} KB`;
    return `${n} B`;
  }

  function formatAgo(epochSec) {
    if (!epochSec) return "never";
    const diff = Math.max(0, Math.floor(Date.now() / 1000 - epochSec));
    if (diff < 5) return "just now";
    if (diff < 60) return `${diff}s ago`;
    if (diff < 3600) return `${Math.floor(diff / 60)}m ago`;
    if (diff < 86400) return `${Math.floor(diff / 3600)}h ago`;
    return `${Math.floor(diff / 86400)}d ago`;
  }

  function showToast(message, kind = "info") {
    const div = document.createElement("div");
    div.className = `toast ${kind}`;
    div.textContent = message;
    els.toastContainer.appendChild(div);
    setTimeout(() => div.remove(), 4500);
  }

  function openModal(title, body, onConfirm) {
    els.modalTitle.textContent = title;
    els.modalBody.textContent = body;
    modalConfirmHandler = onConfirm;
    els.modalBackdrop.classList.remove("hidden");
  }

  function closeModal() {
    els.modalBackdrop.classList.add("hidden");
    modalConfirmHandler = null;
  }

  els.modalCancel.addEventListener("click", closeModal);
  els.modalBackdrop.addEventListener("click", (e) => {
    if (e.target === els.modalBackdrop) closeModal();
  });
  els.modalConfirm.addEventListener("click", () => {
    const fn = modalConfirmHandler;
    closeModal();
    if (fn) fn();
  });

  function renderHeader() {
    els.serverUrlPill.textContent = state.serverUrl || "http://…";
    if (state.mqttConnected) {
      els.mqttPill.className = "pill pill-green";
      els.mqttPill.textContent = `MQTT: ${state.broker}`;
    } else {
      els.mqttPill.className = "pill pill-red";
      els.mqttPill.textContent = state.mqttError
        ? `MQTT: ${state.mqttError}`
        : `MQTT: disconnected`;
    }
  }

  function renderBuilds() {
    if (!state.builds.length) {
      els.buildsSubtitle.textContent = "No CMake presets or --bin targets configured";
      els.buildsGrid.innerHTML = `<div class="empty-state">No firmware build targets discovered.</div>`;
      return;
    }

    const readyCount = state.builds.filter((b) => b.exists).length;
    els.buildsSubtitle.textContent = `${readyCount}/${state.builds.length} built · watching for rebuilds`;

    els.buildsGrid.innerHTML = state.builds
      .map((b) => {
        const badge = b.exists
          ? `<span class="pill pill-green">Ready</span>`
          : `<span class="pill pill-muted">Not built</span>`;
        const meta = b.exists
          ? `
            <span>${formatBytes(b.size_bytes)}</span>
            <span>Built ${formatAgo(b.mtime)}</span>
            ${b.ota_version ? `<span class="mono">${esc(b.ota_version)}</span>` : b.app_version ? `<span class="mono">${esc(b.app_version)}</span>` : ""}
            ${b.sha256_short ? `<span class="mono">#${esc(b.sha256_short)}</span>` : ""}
            ${b.compile_date ? `<span>${esc(b.compile_date)} ${esc(b.compile_time)}</span>` : ""}
          `
          : `<span>Expected: <span class="mono">${esc(b.bin_path)}</span></span>`;

        return `
          <div class="build-card ${b.exists ? "" : "missing"}">
            <div class="build-top">
              <span class="build-project">${esc(b.project)}</span>
              ${badge}
            </div>
            <div class="muted">${esc(b.display_name || b.bin_filename)}</div>
            <div class="build-meta">${meta}</div>
          </div>
        `;
      })
      .join("");
  }

  function connectivityPill(dev) {
    const c = dev.connectivity;
    if (c === "online") {
      const ms = dev.tcp_latency_ms !== null && dev.tcp_latency_ms !== undefined
        ? ` · ${Math.round(dev.tcp_latency_ms)}ms`
        : "";
      return `<span class="pill pill-green">Online${ms}</span>`;
    }
    if (c === "likely_online") {
      return `<span class="pill pill-amber">Likely Online</span>`;
    }
    if (c === "mqtt_only") {
      return `<span class="pill pill-amber" title="Recent MQTT activity, but TCP :80 unreachable">MQTT Only</span>`;
    }
    return `<span class="pill pill-muted">Offline</span>`;
  }

  function compatPill(compat) {
    if (!compat) return "";
    if (compat.status === "compatible") {
      return compat.up_to_date
        ? `<span class="pill pill-green">Up to date</span>`
        : `<span class="pill pill-amber">Update ready</span>`;
    }
    if (compat.status === "incompatible") return `<span class="pill pill-red">Incompatible</span>`;
    if (compat.status === "not_built") return `<span class="pill pill-amber">Not Built</span>`;
    return `<span class="pill pill-muted">Read-only</span>`;
  }

  function renderJobProgress(job) {
    if (!job) return "";
    const stageLabels = {
      updating_server: "Updating device ota_server…",
      triggered: "Triggered — waiting for device…",
      manifest_fetched: "Device fetched manifest.json…",
      streaming: `Streaming ${job.percent.toFixed(1)}% · ${formatBytes(job.bytes_sent)} / ${formatBytes(job.total_bytes)}${job.kbps ? ` · ${job.kbps} KB/s` : ""}`,
      rebooting: "Transfer complete — rebooting & verifying…",
      succeeded: `Updated to ${job.target_version}`,
      failed: `Failed: ${job.error || "Unknown error"}`,
    };
    const label = stageLabels[job.stage] || job.stage;
    const isIndeterminate = ["updating_server", "triggered", "manifest_fetched", "rebooting"].includes(job.stage);
    const fillClass =
      job.stage === "succeeded"
        ? "succeeded"
        : job.stage === "failed"
        ? "failed"
        : isIndeterminate
        ? "indeterminate"
        : "";
    const widthPct = job.stage === "succeeded" || job.stage === "failed" ? 100 : job.percent;

    return `
      <div class="progress-box">
        <div class="progress-header">
          <span>${esc(label)}</span>
          <span class="mono">${esc(job.target_version)}</span>
        </div>
        <div class="progress-track">
          <div class="progress-fill ${fillClass}" style="width: ${widthPct}%"></div>
        </div>
      </div>
    `;
  }

  function matchesFilters(dev) {
    if (state.filter === "online" && dev.connectivity !== "online" && dev.connectivity !== "likely_online") {
      return false;
    }
    if (state.filter === "ota" && !dev.has_ota) {
      return false;
    }
    if (state.filter === "compatible" && !(dev.compat && dev.compat.compatible)) {
      return false;
    }
    if (state.search) {
      const q = state.search.toLowerCase();
      const hay = [
        dev.name,
        dev.device_id,
        dev.model,
        dev.ota_project,
        dev.ip_address,
        dev.current_version,
      ]
        .filter(Boolean)
        .join(" ")
        .toLowerCase();
      if (!hay.includes(q)) return false;
    }
    return true;
  }

  function renderDevices() {
    const all = Array.from(state.devices.values());
    all.sort((a, b) => {
      if (a.has_ota !== b.has_ota) return a.has_ota ? -1 : 1;
      const aOn = a.connectivity === "online" ? 0 : a.connectivity === "likely_online" ? 1 : 2;
      const bOn = b.connectivity === "online" ? 0 : b.connectivity === "likely_online" ? 1 : 2;
      if (aOn !== bOn) return aOn - bOn;
      return a.device_id.localeCompare(b.device_id);
    });

    const filtered = all.filter(matchesFilters);
    els.deviceCount.textContent = `${filtered.length} / ${all.length}`;

    if (!filtered.length) {
      els.devicesGrid.innerHTML = `<div class="empty-state">No devices match the current filter.</div>`;
      return;
    }

    els.devicesGrid.innerHTML = filtered
      .map((dev) => {
        const compat = dev.compat || { compatible: false, status: "no_ota", server_url_status: "n/a" };
        const job = state.jobs.get(dev.device_id) || dev.job || null;
        const isBusy = job && ["updating_server", "triggered", "manifest_fetched", "streaming", "rebooting"].includes(job.stage);
        const expanded = state.expanded.has(dev.device_id);

        const cardClasses = [
          "device-card",
          dev.connectivity === "online" ? "online" : "",
          compat.status === "incompatible" ? "incompatible" : "",
        ].join(" ");

        let banners = "";
        if (compat.status === "incompatible" || compat.status === "not_built") {
          banners += `
            <div class="banner banner-red">
              <span><strong>Warning:</strong> ${esc(compat.reason)}</span>
            </div>
          `;
        }
        if (dev.has_ota && compat.server_url_status === "mismatch") {
          banners += `
            <div class="banner banner-amber">
              <span><strong>Server URL differs:</strong> <span class="mono">${esc(dev.ota_server)}</span></span>
              <button class="btn btn-warning btn-sm" data-action="set-server" data-id="${esc(dev.device_id)}">
                Point Here
              </button>
            </div>
          `;
        }

        const metrics = [
          ["Version", dev.current_version || dev.base_version || dev.sw_version || "—"],
          ["OTA Project", dev.ota_project || (dev.has_ota ? "(unset)" : "—")],
          ["IP Address", dev.ip_address || "—"],
          ["Free IRAM", dev.free_iram ? formatBytes(dev.free_iram) : "—"],
          ["Free PSRAM", dev.free_spiram ? formatBytes(dev.free_spiram) : "—"],
          ["Battery / Temp", [dev.battery ? `${dev.battery}%` : null, dev.temperature ? `${dev.temperature}°C` : null].filter(Boolean).join(" · ") || "—"],
          ["Reboot Reason", dev.reboot_reason || "—"],
          ["Last MQTT", formatAgo(dev.last_mqtt_seen)],
        ];

        const pushBtn = dev.has_ota
          ? `<button class="btn ${compat.compatible ? "btn-primary" : "btn-secondary"} btn-sm"
                     data-action="push"
                     data-id="${esc(dev.device_id)}"
                     ${!compat.compatible || isBusy ? "disabled" : ""}
                     title="${esc(compat.compatible ? "Push matching build to this device" : compat.reason)}">
               ${isBusy ? "Pushing…" : "Push Update"}
             </button>`
          : "";

        const logsBtn = dev.has_valid_ip
          ? `<a class="btn btn-secondary btn-sm" href="${esc(dev.logs_url)}" target="_blank" rel="noopener">
               Open Logs ↗
             </a>`
          : "";

        const entitiesHtml = expanded
          ? `
            <table class="entities-table">
              <thead><tr><th>Entity</th><th>Value</th></tr></thead>
              <tbody>
                ${(dev.entities || [])
                  .map(
                    (e) => `
                      <tr>
                        <td>${esc(e.name || e.object_id)} <span class="muted mono">(${esc(e.object_id)})</span></td>
                        <td class="val">${esc(e.value ?? "—")}${e.unit ? ` ${esc(e.unit)}` : ""}</td>
                      </tr>
                    `
                  )
                  .join("")}
              </tbody>
            </table>
          `
          : "";

        return `
          <article class="${cardClasses}">
            <div class="card-header">
              <div>
                <h3 class="card-title">${esc(dev.name || dev.device_id)}</h3>
                <div class="card-subtitle">
                  <span class="mono">${esc(dev.device_id)}</span>
                  ${dev.model ? ` · ${esc(dev.model)}` : ""}
                </div>
              </div>
              <div class="card-badges">
                ${connectivityPill(dev)}
                ${compatPill(compat)}
              </div>
            </div>

            ${banners}

            <div class="metrics-grid">
              ${metrics
                .map(
                  ([k, v]) => `
                    <div class="metric">
                      <span class="metric-label">${esc(k)}</span>
                      <span class="metric-value" title="${esc(v)}">${esc(v)}</span>
                    </div>
                  `
                )
                .join("")}
            </div>

            ${renderJobProgress(job)}

            <div class="card-actions">
              ${pushBtn}
              ${logsBtn}
              <button class="btn btn-secondary btn-sm" data-action="toggle-entities" data-id="${esc(dev.device_id)}">
                ${expanded ? "Hide Diagnostics ▴" : `Diagnostics (${(dev.entities || []).length}) ▾`}
              </button>
            </div>

            ${entitiesHtml}
          </article>
        `;
      })
      .join("");
  }

  async function triggerPush(deviceId, updateServerUrl = false) {
    try {
      const resp = await fetch(`/api/devices/${encodeURIComponent(deviceId)}/push`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ update_server_url: updateServerUrl }),
      });
      const data = await resp.json();
      if (resp.status === 409 && data.needs_server_update) {
        openModal(
          `Update ota_server on ${deviceId}?`,
          `This device's ota_server is currently:\n  ${data.current_url}\n\nUpdate it to this host:\n  ${data.expected_url}\nand push the firmware now?`,
          () => triggerPush(deviceId, true)
        );
        return;
      }
      if (!resp.ok) {
        showToast(data.error || `Push failed (${resp.status})`, "error");
        return;
      }
      if (data.job) {
        state.jobs.set(deviceId, data.job);
        renderDevices();
      }
      showToast(`Triggered OTA update on ${deviceId}`, "success");
    } catch (err) {
      showToast(`Network error: ${err.message}`, "error");
    }
  }

  async function setServerUrl(deviceId) {
    try {
      const resp = await fetch(`/api/devices/${encodeURIComponent(deviceId)}/set-server`, {
        method: "POST",
      });
      const data = await resp.json();
      if (!resp.ok) {
        showToast(data.error || "Failed to update ota_server", "error");
        return;
      }
      showToast(`Sent ota_server = ${data.ota_server} to ${deviceId}`, "success");
    } catch (err) {
      showToast(`Network error: ${err.message}`, "error");
    }
  }

  els.devicesGrid.addEventListener("click", (e) => {
    const btn = e.target.closest("button[data-action]");
    if (!btn) return;
    const action = btn.dataset.action;
    const id = btn.dataset.id;
    if (action === "push") {
      triggerPush(id, false);
    } else if (action === "set-server") {
      setServerUrl(id);
    } else if (action === "toggle-entities") {
      if (state.expanded.has(id)) state.expanded.delete(id);
      else state.expanded.add(id);
      renderDevices();
    }
  });

  els.btnProbe.addEventListener("click", async () => {
    await fetch("/api/probe", { method: "POST" });
    showToast("Probing all devices on TCP port 80…");
  });

  els.btnPushAll.addEventListener("click", async () => {
    try {
      const resp = await fetch("/api/push-all", { method: "POST" });
      const data = await resp.json();
      const n = (data.started || []).length;
      const skipped = (data.skipped || []).length;
      if (n === 0 && skipped === 0) {
        showToast("No compatible online devices found to push.", "error");
      } else {
        const msg = `Started OTA on ${n} device(s)` + (skipped ? ` (${skipped} skipped due to server URL mismatch)` : "");
        showToast(msg, n > 0 ? "success" : "error");
      }
    } catch (err) {
      showToast(`Push-all failed: ${err.message}`, "error");
    }
  });

  els.searchInput.addEventListener("input", (e) => {
    state.search = e.target.value.trim();
    renderDevices();
  });

  els.filterChips.addEventListener("click", (e) => {
    const chip = e.target.closest(".chip");
    if (!chip) return;
    state.filter = chip.dataset.filter;
    els.filterChips.querySelectorAll(".chip").forEach((c) => c.classList.toggle("active", c === chip));
    renderDevices();
  });

  function applySnapshot(snap) {
    state.serverUrl = snap.server_url || "";
    state.broker = snap.broker || "";
    state.mqttConnected = Boolean(snap.mqtt_connected);
    state.mqttError = snap.mqtt_error || "";
    state.builds = snap.builds || [];
    state.devices.clear();
    for (const d of snap.devices || []) {
      state.devices.set(d.device_id, d);
    }
    state.jobs.clear();
    for (const [k, v] of Object.entries(snap.jobs || {})) {
      state.jobs.set(k, v);
    }
    renderHeader();
    renderBuilds();
    renderDevices();
  }

  function connectSse() {
    const es = new EventSource("/api/events");
    es.onopen = () => {
      els.ssePill.className = "pill pill-green";
      els.ssePill.textContent = "Live: connected";
    };
    es.onerror = () => {
      els.ssePill.className = "pill pill-amber";
      els.ssePill.textContent = "Live: reconnecting…";
    };
    es.addEventListener("snapshot", (e) => {
      applySnapshot(JSON.parse(e.data));
    });
    es.addEventListener("mqtt_status", (e) => {
      const msg = JSON.parse(e.data);
      state.mqttConnected = Boolean(msg.connected);
      state.mqttError = msg.error || "";
      renderHeader();
    });
    es.addEventListener("builds_update", (e) => {
      state.builds = JSON.parse(e.data);
      renderBuilds();
      // Refresh full state so device compatibility badges recompute against new builds
      fetch("/api/state").then((r) => r.json()).then(applySnapshot).catch(() => {});
    });
    es.addEventListener("device_update", (e) => {
      const dev = JSON.parse(e.data);
      state.devices.set(dev.device_id, dev);
      renderDevices();
    });
    es.addEventListener("job_update", (e) => {
      const job = JSON.parse(e.data);
      state.jobs.set(job.device_id, job);
      renderDevices();
    });
  }

  // Periodically refresh relative timestamps ("2m ago")
  setInterval(() => {
    renderBuilds();
    renderDevices();
  }, 15000);

  connectSse();
})();
