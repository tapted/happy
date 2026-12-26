import { describe, it } from 'node:test';
import assert from 'node:assert/strict';
import {
  computeNextTrigger,
  describeDayMask,
  detectAlarmComposites,
  formatCountdown,
  formatDayMaskDays,
  formatTriggerWhen,
  parseDayMaskDays,
} from '../src/composites.ts';
import type { EntityModel } from '../src/types.ts';

function makeEntity(domain: string, objectId: string, rawState: string): EntityModel {
  return {
    id: `dongley_${objectId}`,
    domain,
    discoveryTopic: `homeassistant/${domain}/dongley/${objectId}/config`,
    stateTopic: `dongley/${objectId}/state`,
    commandTopic: `dongley/${objectId}/set`,
    discovery: { name: objectId, unique_id: `dongley_${objectId}` },
    rawState,
    lastUpdated: 1000,
    section: 'controls',
    isNumeric: false,
    history: [],
  };
}

describe('alarm composites', () => {
  it('merges multiple AlarmController entity groups and leaves unrelated entities alone', () => {
    const entities: EntityModel[] = [
      makeEntity('time', 'alarm_2_time', '09:00:00'),
      makeEntity('text', 'alarm_2_day_mas', 'S_____S'),
      makeEntity('select', 'alarm_2_tone', 'Gentle'),
      makeEntity('button', 'alarm_2_test', '1970-01-01T00:00:00Z'),
      makeEntity('time', 'alarm_1_time', '07:15:00'),
      makeEntity('text', 'alarm_1_day_mas', '_MTWTF_'),
      makeEntity('select', 'alarm_1_tone', 'Chime'),
      makeEntity('button', 'alarm_1_test', '1970-01-01T00:00:00Z'),
      // 2-digit alarm id truncated to 15 chars ("alarm_10_day_ma")
      makeEntity('time', 'alarm_10_time', '06:30:00'),
      makeEntity('text', 'alarm_10_day_ma', 'SMTWTFS'),
      // Unrelated entity
      makeEntity('switch', 'night_mode', 'OFF'),
    ];

    const { alarms, consumedEntityIds } = detectAlarmComposites(entities);
    assert.equal(alarms.length, 3);
    assert.deepEqual(
      alarms.map((a) => a.alarmId),
      [1, 2, 10],
    );
    assert.equal(alarms[0].tone?.rawState, 'Chime');
    assert.equal(alarms[0].testBtn?.domain, 'button');
    assert.equal(alarms[2].tone, undefined);
    assert.equal(consumedEntityIds.size, 10);
    assert.equal(consumedEntityIds.has('dongley_night_mode'), false);
  });

  it('parses and formats DayMask strings accurately', () => {
    const weekdays = parseDayMaskDays('_MTWTF_');
    assert.deepEqual(weekdays, [false, true, true, true, true, true, false]);
    assert.equal(formatDayMaskDays(weekdays), '_MTWTF_');
    assert.equal(describeDayMask(weekdays), 'Weekdays');
    assert.equal(describeDayMask(parseDayMaskDays('S_____S')), 'Weekends');
    assert.equal(describeDayMask(parseDayMaskDays('SMTWTFS')), 'Every day');
    assert.equal(describeDayMask(parseDayMaskDays('_______')), 'Off');
  });

  it('computes next trigger and countdown across same-day, next-day, and multi-day spans', () => {
    // Friday 2026-12-25 06:00:00 local time (getDay() === 5)
    const friMorning = new Date(2026, 11, 25, 6, 0, 0, 0);
    const sameDay = computeNextTrigger('07:15:00', '_MTWTF_', friMorning);
    assert.ok(sameDay);
    assert.equal(sameDay.dayOffset, 0);
    assert.equal(formatCountdown(sameDay), 'in 1h 15m');
    assert.equal(formatTriggerWhen(sameDay), 'Today · 07:15');

    // Friday 2026-12-25 08:00:00 -> next weekday trigger is Monday (3 days later)
    const friAfter = new Date(2026, 11, 25, 8, 0, 0, 0);
    const nextMon = computeNextTrigger('07:15:00', '_MTWTF_', friAfter);
    assert.ok(nextMon);
    assert.equal(nextMon.dayOffset, 3);
    assert.equal(nextMon.target.getDay(), 1);
    assert.equal(formatCountdown(nextMon), 'in 2d 23h');
    assert.equal(formatTriggerWhen(nextMon), 'Mon · 07:15');

    // Disabled mask returns null
    assert.equal(computeNextTrigger('07:15:00', '_______', friMorning), null);
  });
});
