import { describe, it } from 'node:test';
import assert from 'node:assert/strict';
import {
  classifySection,
  computeStats,
  defaultIconFor,
  exportHistoryCsv,
  exportHistoryJson,
  extractDomain,
  formatBytes,
  formatSensorValue,
  hexToRgb,
  parseNumericState,
  rgbToHex,
} from '../src/formatters.ts';
import type { EntityModel } from '../src/types.ts';

describe('formatters', () => {
  it('extracts HA domain from discovery topics', () => {
    assert.equal(extractDomain('homeassistant/sensor/puck_1E80/temp/config'), 'sensor');
    assert.equal(extractDomain('homeassistant/light/puck_1E80/led/config'), 'light');
    assert.equal(extractDomain('homeassistant/button/dev/reboot/config'), 'button');
  });

  it('classifies entities into controls, sensors, and diagnostics', () => {
    assert.equal(classifySection('sensor', { entity_category: 'diagnostic' }), 'diagnostics');
    assert.equal(classifySection('light', { command_topic: 'x/set' }), 'controls');
    assert.equal(classifySection('button', { command_topic: 'x/set' }), 'controls');
    assert.equal(classifySection('sensor', { device_class: 'temperature' }), 'sensors');
  });

  it('parses numeric states and rejects non-numeric strings', () => {
    assert.equal(parseNumericState('38.4', { device_class: 'temperature' }), 38.4);
    assert.equal(parseNumericState('-12', {}), -12);
    assert.equal(parseNumericState('10.1.0.142', {}), null);
    assert.equal(parseNumericState('2026-01-01T00:00:00Z', { device_class: 'timestamp' }), null);
    assert.equal(parseNumericState('unknown', {}), null);
  });

  it('formats data_size in bytes to human-readable units', () => {
    assert.deepEqual(formatBytes(512), { value: '512', unit: 'B' });
    assert.deepEqual(formatBytes(102400), { value: '100.0', unit: 'KiB' });
    assert.deepEqual(formatBytes(2 * 1024 * 1024), { value: '2.00', unit: 'MiB' });

    const f = formatSensorValue('108544', {
      device_class: 'data_size',
      unit_of_measurement: 'B',
    });
    assert.equal(f.text, '106.0');
    assert.equal(f.unit, 'KiB');
    assert.equal(f.isTextual, false);
  });

  it('formats timestamps relative to now', () => {
    const now = Date.parse('2026-12-20T12:00:00Z');
    const f = formatSensorValue('2026-12-20T11:55:00Z', { device_class: 'timestamp' }, now);
    assert.equal(f.text, '5m ago');
    assert.equal(f.isTextual, true);
  });

  it('computes stats and RGB conversions accurately', () => {
    const stats = computeStats([
      { t: 1000, v: 10 },
      { t: 2000, v: 20 },
      { t: 3000, v: 30 },
    ]);
    assert.deepEqual(stats, { count: 3, latest: 30, min: 10, max: 30, avg: 20 });
    assert.equal(rgbToHex(56, 189, 248), '#38bdf8');
    assert.deepEqual(hexToRgb('#38bdf8'), { r: 56, g: 189, b: 248 });
    assert.equal(hexToRgb('bad'), null);
    assert.equal(defaultIconFor('light'), 'mdi:lightbulb');
    assert.equal(defaultIconFor('sensor', 'temperature'), 'mdi:thermometer');
  });

  it('exports CSV and JSON history', () => {
    const entity: EntityModel = {
      id: 'puck_temp',
      domain: 'sensor',
      discoveryTopic: 'homeassistant/sensor/puck/temp/config',
      stateTopic: 'puck/temp/state',
      discovery: { name: 'Temp', unit_of_measurement: '°C', device_class: 'temperature' },
      rawState: '25.5',
      lastUpdated: 1700000000000,
      section: 'sensors',
      isNumeric: true,
      history: [{ t: 1700000000000, v: 25.5 }],
    };
    const csv = exportHistoryCsv(entity);
    assert.match(csv, /^timestamp_iso,timestamp_ms,value\n/);
    assert.match(csv, /1700000000000,25\.5/);

    const json = JSON.parse(exportHistoryJson(entity));
    assert.equal(json.id, 'puck_temp');
    assert.equal(json.samples.length, 1);
    assert.equal(json.samples[0].value, 25.5);
  });
});
