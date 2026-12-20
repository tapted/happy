import { describe, it } from 'node:test';
import assert from 'node:assert/strict';
import { DashboardStore } from '../src/store.ts';

describe('DashboardStore', () => {
  it('parses snapshot, records numeric history, and handles live SSE state updates', () => {
    const store = new DashboardStore();
    let snapshotEvents = 0;
    let updateEvents = 0;
    store.addEventListener('snapshot', () => snapshotEvents++);
    store.addEventListener('entity-update', () => updateEvents++);

    store.applySnapshot(
      {
        logs_url: '/logs/',
        entities: [
          {
            discovery_topic: 'homeassistant/sensor/puck_1E80/temp/config',
            discovery: {
              name: 'Temperature',
              unique_id: 'puck_1E80_temp',
              state_topic: 'puck_1E80/temp/state',
              device_class: 'temperature',
              unit_of_measurement: '°C',
              device: { name: '1E80 Knob', model: 'Waveshare Knob 1.8' },
            },
            state_topic: 'puck_1E80/temp/state',
            state: '36.5',
          },
          {
            discovery_topic: 'homeassistant/switch/puck_1E80/relay/config',
            discovery: {
              name: 'Relay',
              unique_id: 'puck_1E80_relay',
              state_topic: 'puck_1E80/relay/state',
              command_topic: 'puck_1E80/relay/set',
            },
            state_topic: 'puck_1E80/relay/state',
            state: 'OFF',
          },
        ],
      },
      10_000,
    );

    assert.equal(snapshotEvents, 1);
    assert.equal(store.logsLink, '/logs/');
    assert.equal(store.device?.name, '1E80 Knob');
    assert.equal(store.entities.length, 2);

    const temp = store.getEntity('puck_1E80_temp')!;
    assert.equal(temp.isNumeric, true);
    assert.deepEqual(temp.history, [{ t: 10_000, v: 36.5 }]);

    store.applyStateUpdate('puck_1E80/temp/state', '37.2', 12_000);
    assert.equal(updateEvents, 1);
    assert.equal(temp.rawState, '37.2');
    assert.equal(temp.history.length, 2);
    assert.equal(temp.history[1].v, 37.2);

    // Re-applying snapshot preserves accumulated history and prunes removed entities
    store.applySnapshot(
      {
        entities: [
          {
            discovery_topic: 'homeassistant/sensor/puck_1E80/temp/config',
            discovery: {
              name: 'Temperature',
              unique_id: 'puck_1E80_temp',
              state_topic: 'puck_1E80/temp/state',
              device_class: 'temperature',
              unit_of_measurement: '°C',
            },
            state_topic: 'puck_1E80/temp/state',
            state: '37.5',
          },
        ],
      },
      14_000,
    );

    assert.equal(store.entities.length, 1);
    assert.equal(store.getEntity('puck_1E80_relay'), undefined);
    assert.equal(store.getEntity('puck_1E80_temp')!.history.length, 3);
  });
});
