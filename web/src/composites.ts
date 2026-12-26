import type { EntityModel } from './types.ts';

export const DAY_LETTERS = ['S', 'M', 'T', 'W', 'T', 'F', 'S'] as const;
export const DAY_SHORT_NAMES = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'] as const;
export const DAY_FULL_NAMES = [
  'Sunday',
  'Monday',
  'Tuesday',
  'Wednesday',
  'Thursday',
  'Friday',
  'Saturday',
] as const;

export interface AlarmComposite {
  key: string; // e.g. "alarm_1"
  alarmId: number;
  title: string; // e.g. "Alarm 1"
  time: EntityModel;
  dayMask: EntityModel;
  tone?: EntityModel;
  testBtn?: EntityModel;
  memberIds: string[];
}

export interface CompositeGroupingResult {
  alarms: AlarmComposite[];
  consumedEntityIds: Set<string>;
}

/**
 * Extracts the object_id segment from a discovery topic:
 * "homeassistant/<domain>/<device_id>/<object_id>/config" -> "<object_id>"
 */
export function extractObjectId(discoveryTopic: string): string {
  const parts = discoveryTopic.split('/').filter(Boolean);
  if (parts.length >= 2 && parts[parts.length - 1] === 'config') {
    return parts[parts.length - 2];
  }
  return parts[parts.length - 1] ?? '';
}

type AlarmRole = 'time' | 'dayMask' | 'tone' | 'testBtn';

function matchAlarmEntity(entity: EntityModel): { alarmId: number; role: AlarmRole } | null {
  const objId = extractObjectId(entity.discoveryTopic);
  // Matches AlarmController::IdBuf outputs:
  //   alarm_<N>_time    (domain: time)
  //   alarm_<N>_day_mas (domain: text; 15-char NVS limit -> "alarm_10_day_ma" for N >= 10)
  //   alarm_<N>_tone    (domain: select)
  //   alarm_<N>_test    (domain: button)
  const m = objId.match(/^alarm_(\d+)_(time|day_ma[sk]?|tone|test)$/);
  if (!m) return null;

  const alarmId = Number(m[1]);
  if (!Number.isInteger(alarmId)) return null;

  const suffix = m[2];
  if (suffix === 'time' && entity.domain === 'time') return { alarmId, role: 'time' };
  if (suffix.startsWith('day_ma') && entity.domain === 'text') return { alarmId, role: 'dayMask' };
  if (suffix === 'tone' && entity.domain === 'select') return { alarmId, role: 'tone' };
  if (suffix === 'test' && entity.domain === 'button') return { alarmId, role: 'testBtn' };
  return null;
}

/**
 * Detects HAPPY::Entities::AlarmController composite groups from flat HA entities.
 * Requires at least `time` + `dayMask` for a given numeric alarm ID to merge into an alarm card.
 */
export function detectAlarmComposites(entities: EntityModel[]): CompositeGroupingResult {
  const buckets = new Map<
    number,
    {
      time?: EntityModel;
      dayMask?: EntityModel;
      tone?: EntityModel;
      testBtn?: EntityModel;
    }
  >();

  for (const entity of entities) {
    const match = matchAlarmEntity(entity);
    if (!match) continue;
    let bucket = buckets.get(match.alarmId);
    if (!bucket) {
      bucket = {};
      buckets.set(match.alarmId, bucket);
    }
    bucket[match.role] = entity;
  }

  const alarms: AlarmComposite[] = [];
  const consumedEntityIds = new Set<string>();

  const sortedIds = Array.from(buckets.keys()).sort((a, b) => a - b);
  for (const alarmId of sortedIds) {
    const b = buckets.get(alarmId)!;
    if (!b.time || !b.dayMask) continue;

    const memberIds = [b.time.id, b.dayMask.id];
    if (b.tone) memberIds.push(b.tone.id);
    if (b.testBtn) memberIds.push(b.testBtn.id);

    for (const id of memberIds) consumedEntityIds.add(id);

    alarms.push({
      key: `alarm_${alarmId}`,
      alarmId,
      title: `Alarm ${alarmId}`,
      time: b.time,
      dayMask: b.dayMask,
      tone: b.tone,
      testBtn: b.testBtn,
      memberIds,
    });
  }

  return { alarms, consumedEntityIds };
}

/**
 * Parses a 7-character DayMask string (e.g. "_MTWTF_") into 7 booleans [Sun..Sat].
 */
export function parseDayMaskDays(raw: string): boolean[] {
  const days = [false, false, false, false, false, false, false];
  const s = raw.trim();
  if (s.length < 7) return days;
  for (let i = 0; i < 7; i++) {
    days[i] = s[i] !== '_' && s[i] !== ' ';
  }
  return days;
}

/**
 * Serializes 7 booleans [Sun..Sat] into HAPPY's canonical 7-char DayMask payload (e.g. "_MTWTF_").
 */
export function formatDayMaskDays(days: readonly boolean[]): string {
  let out = '';
  for (let i = 0; i < 7; i++) {
    out += days[i] ? DAY_LETTERS[i] : '_';
  }
  return out;
}

export function parseTimeHms(raw: string): { hour: number; minute: number; second: number } | null {
  const m = raw.trim().match(/^(\d{1,2}):(\d{2})(?::(\d{2}))?$/);
  if (!m) return null;
  const hour = Number(m[1]);
  const minute = Number(m[2]);
  const second = m[3] !== undefined ? Number(m[3]) : 0;
  if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
    return null;
  }
  return { hour, minute, second };
}

export interface NextTriggerInfo {
  target: Date;
  diffMs: number;
  dayOffset: number; // 0 = today, 1 = tomorrow, 2..7 = later
}

/**
 * Computes the next upcoming local-time trigger for an alarm given its HH:MM(:SS) string
 * and 7-char DayMask string. Returns null if no days are enabled or time is invalid.
 */
export function computeNextTrigger(
  timeStr: string,
  dayMaskStr: string,
  now: Date = new Date(),
): NextTriggerInfo | null {
  const hms = parseTimeHms(timeStr);
  if (!hms) return null;
  const days = parseDayMaskDays(dayMaskStr);
  if (!days.some(Boolean)) return null;

  for (let offset = 0; offset <= 7; offset++) {
    const candidate = new Date(
      now.getFullYear(),
      now.getMonth(),
      now.getDate() + offset,
      hms.hour,
      hms.minute,
      hms.second,
      0,
    );
    if (days[candidate.getDay()] && candidate.getTime() > now.getTime()) {
      return {
        target: candidate,
        diffMs: candidate.getTime() - now.getTime(),
        dayOffset: offset,
      };
    }
  }
  return null;
}

export function formatCountdown(info: NextTriggerInfo): string {
  const totalSec = Math.max(0, Math.floor(info.diffMs / 1000));
  const days = Math.floor(totalSec / 86400);
  const hours = Math.floor((totalSec % 86400) / 3600);
  const mins = Math.floor((totalSec % 3600) / 60);
  const secs = totalSec % 60;

  if (days > 0) {
    return hours > 0 ? `in ${days}d ${hours}h` : `in ${days}d`;
  }
  if (hours > 0) {
    return mins > 0 ? `in ${hours}h ${mins}m` : `in ${hours}h`;
  }
  if (mins > 0) {
    return `in ${mins}m ${String(secs).padStart(2, '0')}s`;
  }
  return `in ${secs}s`;
}

export function formatTriggerWhen(info: NextTriggerInfo): string {
  const hh = String(info.target.getHours()).padStart(2, '0');
  const mm = String(info.target.getMinutes()).padStart(2, '0');
  const dayName = DAY_SHORT_NAMES[info.target.getDay()];
  if (info.dayOffset === 0) return `Today · ${hh}:${mm}`;
  if (info.dayOffset === 1) return `Tomorrow · ${hh}:${mm}`;
  return `${dayName} · ${hh}:${mm}`;
}

export function describeDayMask(days: readonly boolean[]): string {
  const count = days.filter(Boolean).length;
  if (count === 0) return 'Off';
  if (count === 7) return 'Every day';
  const isWeekdays = !days[0] && days[1] && days[2] && days[3] && days[4] && days[5] && !days[6];
  if (isWeekdays) return 'Weekdays';
  const isWeekends = days[0] && !days[1] && !days[2] && !days[3] && !days[4] && !days[5] && days[6];
  if (isWeekends) return 'Weekends';
  return days
    .map((on, i) => (on ? DAY_SHORT_NAMES[i] : null))
    .filter(Boolean)
    .join(', ');
}
