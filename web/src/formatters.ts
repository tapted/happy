import type { DiscoveryPayload, EntityModel, SamplePoint, SectionKind } from './types.ts';

/**
 * Extracts the Home Assistant domain from a discovery topic:
 * "homeassistant/<domain>/<node_id>/<object_id>/config" -> "<domain>"
 */
export function extractDomain(discoveryTopic: string): string {
  const parts = discoveryTopic.split('/').filter(Boolean);
  if (parts.length >= 2 && parts[0] === 'homeassistant') {
    return parts[1];
  }
  return parts[0] ?? 'sensor';
}

export function classifySection(domain: string, discovery: DiscoveryPayload): SectionKind {
  if (discovery.entity_category === 'diagnostic') {
    return 'diagnostics';
  }
  if (discovery.command_topic || domain === 'light' || domain === 'switch' ||
      domain === 'button' || domain === 'select' || domain === 'text' || domain === 'time') {
    return 'controls';
  }
  return 'sensors';
}

/**
 * Parses a raw sensor string as a finite number. Rejects timestamps, IP addresses, empty strings, etc.
 */
export function parseNumericState(raw: string, discovery: DiscoveryPayload): number | null {
  if (discovery.device_class === 'timestamp') return null;
  const trimmed = raw.trim();
  if (!trimmed) return null;
  if (!/^[+-]?(\d+(\.\d+)?|\.\d+)([eE][+-]?\d+)?$/.test(trimmed)) {
    return null;
  }
  const n = Number(trimmed);
  return Number.isFinite(n) ? n : null;
}

export interface FormattedValue {
  text: string;
  unit: string;
  tooltip?: string;
  isTextual: boolean;
}

export function formatBytes(bytes: number): { value: string; unit: string } {
  const abs = Math.abs(bytes);
  if (abs >= 1024 * 1024) {
    return { value: (bytes / (1024 * 1024)).toFixed(2), unit: 'MiB' };
  }
  if (abs >= 1024) {
    return { value: (bytes / 1024).toFixed(1), unit: 'KiB' };
  }
  return { value: String(Math.round(bytes)), unit: 'B' };
}

export function formatRelativeTime(timestampMs: number, nowMs = Date.now()): string {
  const diffSec = Math.round((nowMs - timestampMs) / 1000);
  if (Math.abs(diffSec) < 5) return 'just now';
  if (diffSec < 0) return 'in the future';
  if (diffSec < 60) return `${diffSec}s ago`;
  const diffMin = Math.floor(diffSec / 60);
  if (diffMin < 60) return `${diffMin}m ago`;
  const diffHr = Math.floor(diffMin / 60);
  if (diffHr < 24) return `${diffHr}h ${diffMin % 60}m ago`;
  const diffDays = Math.floor(diffHr / 24);
  return `${diffDays}d ${diffHr % 24}h ago`;
}

export function formatSensorValue(
  raw: string,
  discovery: DiscoveryPayload,
  nowMs = Date.now(),
): FormattedValue {
  const trimmed = raw.trim();
  if (!trimmed || trimmed === 'unknown' || trimmed === 'unavailable') {
    return { text: trimmed || '—', unit: '', isTextual: true };
  }

  if (discovery.device_class === 'timestamp') {
    const parsed = Date.parse(trimmed);
    if (!Number.isNaN(parsed)) {
      const d = new Date(parsed);
      return {
        text: formatRelativeTime(parsed, nowMs),
        unit: '',
        tooltip: d.toLocaleString(),
        isTextual: true,
      };
    }
  }

  const num = parseNumericState(trimmed, discovery);
  if (num !== null) {
    if (discovery.device_class === 'data_size' && discovery.unit_of_measurement === 'B') {
      const scaled = formatBytes(num);
      return {
        text: scaled.value,
        unit: scaled.unit,
        tooltip: `${num.toLocaleString()} B`,
        isTextual: false,
      };
    }
    const displayNum = Number.isInteger(num) ? String(num) : Number(num.toFixed(2)).toString();
    return {
      text: displayNum,
      unit: discovery.unit_of_measurement ?? '',
      isTextual: false,
    };
  }

  return {
    text: trimmed,
    unit: discovery.unit_of_measurement ?? '',
    isTextual: true,
  };
}

export function defaultIconFor(domain: string, deviceClass?: string): string {
  if (deviceClass) {
    const classIcons: Record<string, string> = {
      temperature: 'mdi:thermometer',
      humidity: 'mdi:water-percent',
      battery: 'mdi:battery',
      data_size: 'mdi:database',
      timestamp: 'mdi:clock-outline',
      voltage: 'mdi:flash',
      current: 'mdi:current-ac',
      power: 'mdi:lightning-bolt',
      signal_strength: 'mdi:wifi',
    };
    if (classIcons[deviceClass]) return classIcons[deviceClass];
  }
  const domainIcons: Record<string, string> = {
    light: 'mdi:lightbulb',
    switch: 'mdi:toggle-switch',
    button: 'mdi:gesture-tap-button',
    select: 'mdi:form-dropdown',
    text: 'mdi:form-textbox',
    time: 'mdi:clock-edit-outline',
    sensor: 'mdi:gauge',
  };
  return domainIcons[domain] ?? 'mdi:chip';
}

export interface SeriesStats {
  count: number;
  latest: number;
  min: number;
  max: number;
  avg: number;
}

export function computeStats(history: SamplePoint[]): SeriesStats | null {
  if (history.length === 0) return null;
  let min = history[0].v;
  let max = history[0].v;
  let sum = 0;
  for (const pt of history) {
    if (pt.v < min) min = pt.v;
    if (pt.v > max) max = pt.v;
    sum += pt.v;
  }
  return {
    count: history.length,
    latest: history[history.length - 1].v,
    min,
    max,
    avg: sum / history.length,
  };
}

export function rgbToHex(r: number, g: number, b: number): string {
  const clamp = (n: number) => Math.max(0, Math.min(255, Math.round(n)));
  return (
    '#' +
    [clamp(r), clamp(g), clamp(b)]
      .map((n) => n.toString(16).padStart(2, '0'))
      .join('')
  );
}

export function hexToRgb(hex: string): { r: number; g: number; b: number } | null {
  const clean = hex.trim().replace(/^#/, '');
  if (!/^[0-9a-fA-F]{6}$/.test(clean)) return null;
  return {
    r: parseInt(clean.slice(0, 2), 16),
    g: parseInt(clean.slice(2, 4), 16),
    b: parseInt(clean.slice(4, 6), 16),
  };
}

export function exportHistoryCsv(entity: EntityModel): string {
  const header = 'timestamp_iso,timestamp_ms,value\n';
  const rows = entity.history.map((pt) => `${new Date(pt.t).toISOString()},${pt.t},${pt.v}`);
  return header + rows.join('\n') + (rows.length ? '\n' : '');
}

export function exportHistoryJson(entity: EntityModel): string {
  return JSON.stringify(
    {
      id: entity.id,
      name: entity.discovery.name ?? entity.id,
      unit: entity.discovery.unit_of_measurement ?? null,
      device_class: entity.discovery.device_class ?? null,
      samples: entity.history.map((pt) => ({
        timestamp: new Date(pt.t).toISOString(),
        t: pt.t,
        value: pt.v,
      })),
    },
    null,
    2,
  );
}
