import http from 'node:http';
import { buildDashboardHtml } from './build.mjs';

const PORT = Number(process.env.PORT ?? 4173);

const DEVICE = {
  identifiers: ['puck_1E80'],
  name: '1E80 Knob',
  manufacturer: 'Espressif ESP32-S3',
  model: 'Waveshare Knob 1.8',
  sw_version: '1.0.0-dev',
};

const bootIso = new Date(Date.now() - 3725 * 1000).toISOString();

const entities = [
  {
    discovery_topic: 'homeassistant/light/puck_1E80/status_led/config',
    state_topic: 'puck_1E80/status_led/state',
    command_topic: 'puck_1E80/status_led/set',
    discovery: {
      name: 'Ambient Ring LED',
      unique_id: 'puck_1E80_status_led',
      state_topic: 'puck_1E80/status_led/state',
      command_topic: 'puck_1E80/status_led/set',
      schema: 'json',
      icon: 'mdi:led-strip-variant',
      brightness: true,
      color_mode: true,
      supported_color_modes: ['rgb'],
      effect: true,
      effect_list: ['Solid', 'Pulse', 'Rainbow', 'Audio Reactive'],
      device: DEVICE,
    },
    state: JSON.stringify({
      state: 'ON',
      color_mode: 'rgb',
      brightness: 196,
      color: { r: 56, g: 189, b: 248 },
      effect: 'Solid',
    }),
  },
  {
    discovery_topic: 'homeassistant/switch/puck_1E80/night_mode/config',
    state_topic: 'puck_1E80/night_mode/state',
    command_topic: 'puck_1E80/night_mode/set',
    discovery: {
      name: 'Night Dimming',
      unique_id: 'puck_1E80_night_mode',
      state_topic: 'puck_1E80/night_mode/state',
      command_topic: 'puck_1E80/night_mode/set',
      icon: 'mdi:weather-night',
      device: DEVICE,
    },
    state: 'OFF',
  },
  {
    discovery_topic: 'homeassistant/select/puck_1E80/audio_profile/config',
    state_topic: 'puck_1E80/audio_profile/state',
    command_topic: 'puck_1E80/audio_profile/set',
    discovery: {
      name: 'Audio EQ Profile',
      unique_id: 'puck_1E80_audio_profile',
      state_topic: 'puck_1E80/audio_profile/state',
      command_topic: 'puck_1E80/audio_profile/set',
      icon: 'mdi:equalizer',
      options: ['Flat', 'Warm Bass', 'Vocal Boost', 'Late Night'],
      device: DEVICE,
    },
    state: 'Warm Bass',
  },
  // Composite AlarmController #1 (matches HAPPY::Entities::AlarmController exact IDs)
  {
    discovery_topic: 'homeassistant/time/puck_1E80/alarm_1_time/config',
    state_topic: 'puck_1E80/alarm_1_time/state',
    command_topic: 'puck_1E80/alarm_1_time/set',
    discovery: {
      name: 'Alarm 1 Time',
      unique_id: 'puck_1E80_alarm_1_time',
      state_topic: 'puck_1E80/alarm_1_time/state',
      command_topic: 'puck_1E80/alarm_1_time/set',
      icon: 'mdi:alarm',
      device: DEVICE,
    },
    state: '07:15:00',
  },
  {
    discovery_topic: 'homeassistant/text/puck_1E80/alarm_1_day_mas/config',
    state_topic: 'puck_1E80/alarm_1_day_mas/state',
    command_topic: 'puck_1E80/alarm_1_day_mas/set',
    discovery: {
      name: 'Alarm 1 Days',
      unique_id: 'puck_1E80_alarm_1_day_mas',
      state_topic: 'puck_1E80/alarm_1_day_mas/state',
      command_topic: 'puck_1E80/alarm_1_day_mas/set',
      optimistic: true,
      icon: 'mdi:calendar-range',
      device: DEVICE,
    },
    state: '_MTWTF_',
  },
  {
    discovery_topic: 'homeassistant/select/puck_1E80/alarm_1_tone/config',
    state_topic: 'puck_1E80/alarm_1_tone/state',
    command_topic: 'puck_1E80/alarm_1_tone/set',
    discovery: {
      name: 'Alarm 1 Tone',
      unique_id: 'puck_1E80_alarm_1_tone',
      state_topic: 'puck_1E80/alarm_1_tone/state',
      command_topic: 'puck_1E80/alarm_1_tone/set',
      icon: 'mdi:music-note',
      options: ['Sunrise Chime', 'Classic Bell', 'Retro Beep', 'Gentle Harp'],
      device: DEVICE,
    },
    state: 'Sunrise Chime',
  },
  {
    discovery_topic: 'homeassistant/button/puck_1E80/alarm_1_test/config',
    state_topic: 'puck_1E80/alarm_1_test/state',
    command_topic: 'puck_1E80/alarm_1_test/set',
    discovery: {
      name: 'Test Alarm 1',
      unique_id: 'puck_1E80_alarm_1_test',
      state_topic: 'puck_1E80/alarm_1_test/state',
      command_topic: 'puck_1E80/alarm_1_test/set',
      icon: 'mdi:play-circle-outline',
      device: DEVICE,
    },
    state: '1970-01-01T00:00:00Z',
  },
  // Composite AlarmController #2
  {
    discovery_topic: 'homeassistant/time/puck_1E80/alarm_2_time/config',
    state_topic: 'puck_1E80/alarm_2_time/state',
    command_topic: 'puck_1E80/alarm_2_time/set',
    discovery: {
      name: 'Alarm 2 Time',
      unique_id: 'puck_1E80_alarm_2_time',
      state_topic: 'puck_1E80/alarm_2_time/state',
      command_topic: 'puck_1E80/alarm_2_time/set',
      icon: 'mdi:alarm',
      device: DEVICE,
    },
    state: '09:00:00',
  },
  {
    discovery_topic: 'homeassistant/text/puck_1E80/alarm_2_day_mas/config',
    state_topic: 'puck_1E80/alarm_2_day_mas/state',
    command_topic: 'puck_1E80/alarm_2_day_mas/set',
    discovery: {
      name: 'Alarm 2 Days',
      unique_id: 'puck_1E80_alarm_2_day_mas',
      state_topic: 'puck_1E80/alarm_2_day_mas/state',
      command_topic: 'puck_1E80/alarm_2_day_mas/set',
      optimistic: true,
      icon: 'mdi:calendar-range',
      device: DEVICE,
    },
    state: 'S_____S',
  },
  {
    discovery_topic: 'homeassistant/select/puck_1E80/alarm_2_tone/config',
    state_topic: 'puck_1E80/alarm_2_tone/state',
    command_topic: 'puck_1E80/alarm_2_tone/set',
    discovery: {
      name: 'Alarm 2 Tone',
      unique_id: 'puck_1E80_alarm_2_tone',
      state_topic: 'puck_1E80/alarm_2_tone/state',
      command_topic: 'puck_1E80/alarm_2_tone/set',
      icon: 'mdi:music-note',
      options: ['Sunrise Chime', 'Classic Bell', 'Retro Beep', 'Gentle Harp'],
      device: DEVICE,
    },
    state: 'Gentle Harp',
  },
  {
    discovery_topic: 'homeassistant/button/puck_1E80/alarm_2_test/config',
    state_topic: 'puck_1E80/alarm_2_test/state',
    command_topic: 'puck_1E80/alarm_2_test/set',
    discovery: {
      name: 'Test Alarm 2',
      unique_id: 'puck_1E80_alarm_2_test',
      state_topic: 'puck_1E80/alarm_2_test/state',
      command_topic: 'puck_1E80/alarm_2_test/set',
      icon: 'mdi:play-circle-outline',
      device: DEVICE,
    },
    state: '1970-01-01T00:00:00Z',
  },
  {
    discovery_topic: 'homeassistant/text/puck_1E80/ota_server/config',
    state_topic: 'puck_1E80/ota_server/state',
    command_topic: 'puck_1E80/ota_server/set',
    discovery: {
      name: 'OTA Server IP',
      unique_id: 'puck_1E80_ota_server',
      state_topic: 'puck_1E80/ota_server/state',
      command_topic: 'puck_1E80/ota_server/set',
      optimistic: true,
      icon: 'mdi:server-network',
      device: DEVICE,
    },
    state: '10.1.0.50:8080',
  },
  {
    discovery_topic: 'homeassistant/button/puck_1E80/ota_trigger/config',
    state_topic: 'puck_1E80/ota_trigger/state',
    command_topic: 'puck_1E80/ota_trigger/set',
    discovery: {
      name: 'Check & Apply Update',
      unique_id: 'puck_1E80_ota_trigger',
      state_topic: 'puck_1E80/ota_trigger/state',
      command_topic: 'puck_1E80/ota_trigger/set',
      icon: 'mdi:cellphone-arrow-down',
      device: DEVICE,
    },
    state: '1970-01-01T00:00:00Z',
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/temperature/config',
    state_topic: 'puck_1E80/temperature/state',
    discovery: {
      name: 'SoC Temperature',
      unique_id: 'puck_1E80_temperature',
      state_topic: 'puck_1E80/temperature/state',
      device_class: 'temperature',
      unit_of_measurement: '°C',
      icon: 'mdi:thermometer',
      device: DEVICE,
    },
    state: '38.4',
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/batt/config',
    state_topic: 'puck_1E80/batt/state',
    discovery: {
      name: 'Battery',
      unique_id: 'puck_1E80_batt',
      state_topic: 'puck_1E80/batt/state',
      device_class: 'battery',
      unit_of_measurement: '%',
      entity_category: 'diagnostic',
      device: DEVICE,
    },
    state: '87',
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/free_iram/config',
    state_topic: 'puck_1E80/free_iram/state',
    discovery: {
      name: 'Free Internal RAM',
      unique_id: 'puck_1E80_free_iram',
      state_topic: 'puck_1E80/free_iram/state',
      device_class: 'data_size',
      unit_of_measurement: 'B',
      icon: 'mdi:memory',
      entity_category: 'diagnostic',
      device: DEVICE,
    },
    state: '108420',
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/free_spiram/config',
    state_topic: 'puck_1E80/free_spiram/state',
    discovery: {
      name: 'Free External RAM',
      unique_id: 'puck_1E80_free_spiram',
      state_topic: 'puck_1E80/free_spiram/state',
      device_class: 'data_size',
      unit_of_measurement: 'B',
      icon: 'mdi:expansion-card',
      entity_category: 'diagnostic',
      device: DEVICE,
    },
    state: '7142912',
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/boot_time/config',
    state_topic: 'puck_1E80/boot_time/state',
    discovery: {
      name: 'Boot Time',
      unique_id: 'puck_1E80_boot_time',
      state_topic: 'puck_1E80/boot_time/state',
      device_class: 'timestamp',
      icon: 'mdi:clock-start',
      entity_category: 'diagnostic',
      device: DEVICE,
    },
    state: bootIso,
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/game/config',
    state_topic: 'puck_1E80/game/state',
    discovery: {
      name: 'Active Game',
      unique_id: 'puck_1E80_game',
      state_topic: 'puck_1E80/game/state',
      icon: 'mdi:gamepad-variant',
      entity_category: 'diagnostic',
      device: DEVICE,
    },
    state: 'Lobby (Sendspin)',
  },
  {
    discovery_topic: 'homeassistant/sensor/puck_1E80/ip_address/config',
    state_topic: 'puck_1E80/ip_address/state',
    discovery: {
      name: 'IP Address',
      unique_id: 'puck_1E80_ip_address',
      state_topic: 'puck_1E80/ip_address/state',
      icon: 'mdi:ip-network',
      entity_category: 'diagnostic',
      device: DEVICE,
    },
    state: '10.1.0.142',
  },
];

const sseClients = new Set();

function broadcastState(topic, payload) {
  const frame = `event: state\ndata: ${JSON.stringify({ topic, payload })}\n\n`;
  for (const res of sseClients) {
    res.write(frame);
  }
}

// Simulate live telemetry every 1.5s
let tick = 0;
setInterval(() => {
  tick++;
  const temp = entities.find((e) => e.discovery.unique_id === 'puck_1E80_temperature');
  const iram = entities.find((e) => e.discovery.unique_id === 'puck_1E80_free_iram');
  const batt = entities.find((e) => e.discovery.unique_id === 'puck_1E80_batt');
  if (temp) {
    const val = (38.2 + Math.sin(tick / 4) * 1.4 + (Math.random() - 0.5) * 0.3).toFixed(1);
    temp.state = val;
    broadcastState(temp.state_topic, val);
  }
  if (iram) {
    const val = String(Math.round(108000 + Math.cos(tick / 3) * 4200 + (Math.random() - 0.5) * 800));
    iram.state = val;
    broadcastState(iram.state_topic, val);
  }
  if (batt && tick % 5 === 0) {
    const cur = Math.max(20, Number(batt.state) - (Math.random() > 0.7 ? 1 : 0));
    batt.state = String(cur);
    broadcastState(batt.state_topic, batt.state);
  }
}, 1500);

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url ?? '/', `http://localhost:${PORT}`);

  if (req.method === 'GET' && url.pathname === '/') {
    try {
      const { html } = await buildDashboardHtml();
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-cache' });
      res.end(html);
    } catch (err) {
      res.writeHead(500, { 'Content-Type': 'text/plain' });
      res.end(String(err));
    }
    return;
  }

  if (req.method === 'GET' && url.pathname === '/api/happy/snapshot') {
    const snapshot = {
      logs_url: '/logs/',
      entities: entities.map((e) => ({
        discovery_topic: e.discovery_topic,
        discovery: e.discovery,
        state_topic: e.state_topic,
        state: e.state,
      })),
    };
    res.writeHead(200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify(snapshot));
    return;
  }

  if (req.method === 'GET' && url.pathname === '/api/happy/events') {
    res.writeHead(200, {
      'Content-Type': 'text/event-stream',
      'Cache-Control': 'no-cache',
      Connection: 'keep-alive',
    });
    res.write(': connected\n\n');
    sseClients.add(res);
    req.on('close', () => sseClients.delete(res));
    return;
  }

  if (req.method === 'POST' && url.pathname === '/api/happy/command') {
    let body = '';
    req.on('data', (chunk) => { body += chunk; });
    req.on('end', () => {
      try {
        const { topic, payload } = JSON.parse(body);
        const entity = entities.find((e) => e.command_topic === topic);
        if (!entity) {
          res.writeHead(404, { 'Content-Type': 'text/plain' });
          res.end('Unknown command topic');
          return;
        }
        if (entity.discovery.schema === 'json') {
          const prev = JSON.parse(entity.state);
          const patch = typeof payload === 'string' ? JSON.parse(payload) : payload;
          entity.state = JSON.stringify({ ...prev, ...patch });
        } else if (entity.discovery_topic.includes('/button/')) {
          entity.state = new Date().toISOString();
        } else {
          entity.state = String(payload);
        }
        broadcastState(entity.state_topic, entity.state);
        res.writeHead(200, { 'Content-Type': 'application/json' });
        res.end('{"ok":true}');
      } catch (err) {
        res.writeHead(400, { 'Content-Type': 'text/plain' });
        res.end(String(err));
      }
    });
    return;
  }

  if (req.method === 'GET' && url.pathname === '/logs/') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end('<html><body style="background:#121212;color:#eee;font-family:monospace;padding:20px"><h2>Mock /logs/ console</h2><p>In firmware this serves espbase network_logger.html</p><p><a href="/" style="color:#38bdf8">Back to Dashboard</a></p></body></html>');
    return;
  }

  res.writeHead(404);
  res.end('Not found');
});

server.listen(PORT, '127.0.0.1', () => {
  console.log(`[happy-dev] Mock HAPPY dashboard running at http://127.0.0.1:${PORT}/`);
});
