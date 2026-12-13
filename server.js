const path = require('path');
const express = require('express');
const mqtt = require('mqtt');

const PORT = Number(process.env.PORT) || 3000;
const DEFAULT_TOPIC = process.env.MQTT_TOPIC || 'priya-enterprise-bms/esp32-wokwi-01/telemetry';
const MAX_HISTORY = 60;

const BROKERS = [
  { id: 'emqx', name: 'EMQX', url: 'mqtt://broker.emqx.io:1883' },
  { id: 'mosquitto', name: 'Mosquitto', url: 'mqtt://test.mosquitto.org:1883' },
  { id: 'hivemq', name: 'HiveMQ', url: 'mqtt://broker.hivemq.com:1883' }
];

const app = express();
app.use(express.json({ limit: '16kb' }));

let currentTopic = DEFAULT_TOPIC;
let latestTelemetry = null;
let history = [];
let lastReceivedAt = null;
let lastDedupKey = '';
let lastDedupTime = 0;

const sseClients = new Set();
const mqttClients = new Map();
const brokerStatus = new Map();

function getBrokerList() {
  return BROKERS.map((b) => brokerStatus.get(b.id));
}

function broadcastEvent(eventName, payload) {
  const frame = `event: ${eventName}\ndata: ${JSON.stringify(payload)}\n\n`;
  for (const res of sseClients) {
    try {
      res.write(frame);
    } catch {
      sseClients.delete(res);
    }
  }
}

function broadcastStatus() {
  broadcastEvent('status', {
    topic: currentTopic,
    brokers: getBrokerList(),
    lastReceivedAt
  });
}

function normalizeTelemetry(raw, brokerInfo, isRetained) {
  if (!raw || typeof raw !== 'object') return null;
  if (!Array.isArray(raw.cells) || raw.cells.length !== 4) return null;

  const cells = raw.cells.map((v) => Number(v));
  if (cells.some((v) => !Number.isFinite(v))) return null;

  const nowIso = new Date().toISOString();
  return {
    cells,
    soc: Number(raw.soc) || 0,
    imbalance: Number(raw.imbalance) || 0,
    state: typeof raw.state === 'string' ? raw.state : 'NORMAL',
    weakestCell: Number(raw.weakestCell) || 1,
    fault: typeof raw.fault === 'string' ? raw.fault : 'NONE',
    transition: Boolean(raw.transition),
    seq: Number(raw.seq) || null,
    timestamp: Number(raw.timestamp) || null,
    wifi: raw.wifi !== undefined ? Boolean(raw.wifi) : true,
    mqtt: raw.mqtt !== undefined ? Boolean(raw.mqtt) : true,
    broker: typeof raw.broker === 'string' ? raw.broker : brokerInfo.name,
    mqttState: raw.mqttState !== undefined ? Number(raw.mqttState) : 0,
    retained: Boolean(isRetained),
    receivedVia: `${brokerInfo.name} (TCP 1883)`,
    receivedAt: nowIso
  };
}

function handleIncomingMessage(brokerInfo, topic, payloadBuffer, packet) {
  if (topic !== currentTopic) return;

  let parsed;
  try {
    parsed = JSON.parse(payloadBuffer.toString('utf8'));
  } catch {
    return;
  }

  const telemetry = normalizeTelemetry(parsed, brokerInfo, packet && packet.retain);
  if (!telemetry) return;

  const now = Date.now();
  const dedupKey = `${telemetry.seq ?? ''}-${telemetry.timestamp ?? ''}`;
  if (dedupKey !== '-' && dedupKey === lastDedupKey && now - lastDedupTime < 400) {
    return;
  }
  lastDedupKey = dedupKey;
  lastDedupTime = now;

  latestTelemetry = telemetry;
  lastReceivedAt = telemetry.receivedAt;
  history.push({
    receivedAt: telemetry.receivedAt,
    soc: telemetry.soc,
    imbalance: telemetry.imbalance,
    cells: telemetry.cells,
    state: telemetry.state
  });
  if (history.length > MAX_HISTORY) {
    history.shift();
  }

  const status = brokerStatus.get(brokerInfo.id);
  if (status) {
    status.lastMessageAt = telemetry.receivedAt;
  }

  broadcastEvent('telemetry', telemetry);
}

function connectBroker(brokerInfo) {
  brokerStatus.set(brokerInfo.id, {
    id: brokerInfo.id,
    name: brokerInfo.name,
    url: brokerInfo.url,
    connected: false,
    error: null,
    lastMessageAt: null
  });

  const client = mqtt.connect(brokerInfo.url, {
    clientId: `bms-local-${brokerInfo.id}-${Math.random().toString(16).slice(2, 10)}`,
    clean: true,
    connectTimeout: 8000,
    reconnectPeriod: 4000,
    keepalive: 30
  });

  client.on('connect', () => {
    const status = brokerStatus.get(brokerInfo.id);
    status.connected = true;
    status.error = null;

    client.subscribe(currentTopic, { qos: 0 }, (err) => {
      if (err) {
        status.error = err.message;
      }
      broadcastStatus();
    });
  });

  client.on('reconnect', () => {
    const status = brokerStatus.get(brokerInfo.id);
    status.connected = false;
    broadcastStatus();
  });

  client.on('offline', () => {
    const status = brokerStatus.get(brokerInfo.id);
    status.connected = false;
    broadcastStatus();
  });

  client.on('error', (err) => {
    const status = brokerStatus.get(brokerInfo.id);
    status.connected = false;
    status.error = err ? err.message : 'Connection error';
    broadcastStatus();
  });

  client.on('message', (topic, message, packet) => {
    handleIncomingMessage(brokerInfo, topic, message, packet);
  });

  mqttClients.set(brokerInfo.id, client);
}

for (const broker of BROKERS) {
  connectBroker(broker);
}

// Serve static vendor asset and main dashboard without exposing server source files
app.use('/vendor', express.static(path.join(__dirname, 'vendor')));

app.get('/', (req, res) => {
  res.sendFile(path.join(__dirname, 'index.html'));
});

app.get('/api/health', (req, res) => {
  res.json({
    ok: true,
    mode: 'local-server',
    port: PORT,
    topic: currentTopic,
    brokers: getBrokerList(),
    lastReceivedAt,
    uptimeSec: Math.round(process.uptime())
  });
});

app.get('/api/telemetry', (req, res) => {
  res.json({
    topic: currentTopic,
    latest: latestTelemetry,
    history,
    brokers: getBrokerList(),
    lastReceivedAt
  });
});

app.post('/api/topic', (req, res) => {
  const nextTopic = typeof req.body?.topic === 'string' ? req.body.topic.trim() : '';
  if (!nextTopic || nextTopic.length > 128 || /[+#\s]/.test(nextTopic)) {
    return res.status(400).json({
      ok: false,
      error: 'Topic must be 1-128 characters with no spaces or MQTT wildcards (+, #).'
    });
  }

  if (nextTopic === currentTopic) {
    return res.json({ ok: true, topic: currentTopic });
  }

  const prevTopic = currentTopic;
  currentTopic = nextTopic;
  latestTelemetry = null;
  history = [];
  lastReceivedAt = null;
  lastDedupKey = '';

  for (const [id, client] of mqttClients.entries()) {
    if (client.connected) {
      client.unsubscribe(prevTopic, () => {
        client.subscribe(currentTopic, { qos: 0 }, (err) => {
          if (err) {
            const status = brokerStatus.get(id);
            if (status) status.error = err.message;
          }
          broadcastStatus();
        });
      });
    }
  }

  broadcastStatus();
  return res.json({ ok: true, topic: currentTopic });
});

app.get('/events', (req, res) => {
  res.setHeader('Content-Type', 'text/event-stream');
  res.setHeader('Cache-Control', 'no-cache');
  res.setHeader('Connection', 'keep-alive');
  res.flushHeaders?.();

  sseClients.add(res);

  res.write(`event: status\ndata: ${JSON.stringify({
    topic: currentTopic,
    brokers: getBrokerList(),
    lastReceivedAt,
    history
  })}\n\n`);

  if (latestTelemetry) {
    res.write(`event: telemetry\ndata: ${JSON.stringify(latestTelemetry)}\n\n`);
  }

  const heartbeat = setInterval(() => {
    try {
      res.write(': ping\n\n');
    } catch {
      clearInterval(heartbeat);
      sseClients.delete(res);
    }
  }, 15000);

  req.on('close', () => {
    clearInterval(heartbeat);
    sseClients.delete(res);
  });
});

const server = app.listen(PORT, () => {
  console.log(`BMS Live Dashboard running at http://localhost:${PORT}`);
  console.log(`Listening on MQTT topic: ${currentTopic}`);
});

server.on('error', (err) => {
  if (err.code === 'EADDRINUSE') {
    console.error(`Port ${PORT} is already in use. Try: $env:PORT=3001; npm start`);
    process.exit(1);
  }
  console.error('Server error:', err);
  process.exit(1);
});

