import { classifySection, extractDomain, parseNumericState } from './formatters.ts';
import type {
  ConnectionStatus,
  DeviceInfo,
  EntityModel,
  SnapshotResponse,
} from './types.ts';

const MAX_HISTORY_POINTS = 500;
const REGISTRY_REFRESH_DEBOUNCE_MS = 350;

export class DashboardStore extends EventTarget {
  private entitiesById = new Map<string, EntityModel>();
  private idByStateTopic = new Map<string, string>();
  private order: string[] = [];
  private deviceInfo: DeviceInfo | null = null;
  private logsUrl: string | null = null;
  private status: ConnectionStatus = 'connecting';
  private eventSource: EventSource | null = null;
  private registryTimer: ReturnType<typeof setTimeout> | null = null;
  private apiPrefix: string;

  constructor(apiPrefix = '/api/happy') {
    super();
    this.apiPrefix = apiPrefix.replace(/\/$/, '');
  }

  get entities(): EntityModel[] {
    return this.order
      .map((id) => this.entitiesById.get(id))
      .filter((e): e is EntityModel => e !== undefined);
  }

  getEntity(id: string): EntityModel | undefined {
    return this.entitiesById.get(id);
  }

  get device(): DeviceInfo | null {
    return this.deviceInfo;
  }

  get logsLink(): string | null {
    return this.logsUrl;
  }

  get connectionStatus(): ConnectionStatus {
    return this.status;
  }

  async start(): Promise<void> {
    await this.refreshSnapshot();
    this.connectEvents();
  }

  stop(): void {
    if (this.eventSource) {
      this.eventSource.close();
      this.eventSource = null;
    }
    if (this.registryTimer !== null) {
      clearTimeout(this.registryTimer);
      this.registryTimer = null;
    }
  }

  async refreshSnapshot(): Promise<void> {
    const resp = await fetch(`${this.apiPrefix}/snapshot`, { cache: 'no-store' });
    if (!resp.ok) {
      throw new Error(`Snapshot failed (${resp.status})`);
    }
    const data = (await resp.json()) as SnapshotResponse;
    this.applySnapshot(data, Date.now());
  }

  applySnapshot(data: SnapshotResponse, nowMs = Date.now()): void {
    this.logsUrl = data.logs_url ?? null;

    const nextIds = new Set<string>();
    const nextOrder: string[] = [];
    let foundDevice: DeviceInfo | null = null;

    for (const dto of data.entities ?? []) {
      const domain = extractDomain(dto.discovery_topic);
      const id = dto.discovery.unique_id || dto.state_topic || dto.discovery_topic;
      nextIds.add(id);
      nextOrder.push(id);

      if (!foundDevice && dto.discovery.device) {
        foundDevice = dto.discovery.device;
      }

      const existing = this.entitiesById.get(id);
      const numericVal = parseNumericState(dto.state, dto.discovery);
      const isNumeric = (existing?.isNumeric ?? false) || numericVal !== null;
      const history = existing ? existing.history : [];

      if (numericVal !== null) {
        const last = history[history.length - 1];
        if (!last || last.v !== numericVal || nowMs - last.t >= 1000) {
          history.push({ t: nowMs, v: numericVal });
          if (history.length > MAX_HISTORY_POINTS) {
            history.splice(0, history.length - MAX_HISTORY_POINTS);
          }
        }
      }

      const model: EntityModel = {
        id,
        domain,
        discoveryTopic: dto.discovery_topic,
        stateTopic: dto.state_topic,
        commandTopic: dto.discovery.command_topic,
        discovery: dto.discovery,
        rawState: dto.state,
        lastUpdated: nowMs,
        section: classifySection(domain, dto.discovery),
        isNumeric,
        history,
      };

      this.entitiesById.set(id, model);
      this.idByStateTopic.set(dto.state_topic, id);
    }

    // Prune removed entities
    for (const oldId of Array.from(this.entitiesById.keys())) {
      if (!nextIds.has(oldId)) {
        const removed = this.entitiesById.get(oldId);
        if (removed) this.idByStateTopic.delete(removed.stateTopic);
        this.entitiesById.delete(oldId);
      }
    }

    this.order = nextOrder;
    this.deviceInfo = foundDevice;
    this.dispatchEvent(new CustomEvent('snapshot'));
  }

  applyStateUpdate(stateTopic: string, payload: string, nowMs = Date.now()): EntityModel | null {
    const id = this.idByStateTopic.get(stateTopic);
    if (!id) return null;
    const entity = this.entitiesById.get(id);
    if (!entity) return null;

    entity.rawState = payload;
    entity.lastUpdated = nowMs;

    const num = parseNumericState(payload, entity.discovery);
    if (num !== null) {
      entity.isNumeric = true;
      entity.history.push({ t: nowMs, v: num });
      if (entity.history.length > MAX_HISTORY_POINTS) {
        entity.history.splice(0, entity.history.length - MAX_HISTORY_POINTS);
      }
    }

    this.dispatchEvent(new CustomEvent('entity-update', { detail: entity }));
    return entity;
  }

  clearHistory(entityId: string): void {
    const entity = this.entitiesById.get(entityId);
    if (!entity) return;
    entity.history.length = 0;
    const num = parseNumericState(entity.rawState, entity.discovery);
    if (num !== null) {
      entity.history.push({ t: entity.lastUpdated, v: num });
    }
    this.dispatchEvent(new CustomEvent('entity-update', { detail: entity }));
  }

  async sendCommand(commandTopic: string, payload: string): Promise<void> {
    const resp = await fetch(`${this.apiPrefix}/command`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ topic: commandTopic, payload }),
    });
    if (!resp.ok) {
      const msg = await resp.text().catch(() => '');
      throw new Error(msg || `Command rejected (${resp.status})`);
    }
  }

  private setStatus(next: ConnectionStatus): void {
    if (this.status === next) return;
    this.status = next;
    this.dispatchEvent(new CustomEvent('status', { detail: next }));
  }

  private connectEvents(): void {
    if (this.eventSource) {
      this.eventSource.close();
    }
    const es = new EventSource(`${this.apiPrefix}/events`);
    this.eventSource = es;

    es.onopen = () => {
      const wasReconnecting = this.status === 'reconnecting' || this.status === 'offline';
      this.setStatus('connected');
      if (wasReconnecting) {
        void this.refreshSnapshot().catch(() => {});
      }
    };

    es.onerror = () => {
      this.setStatus(es.readyState === EventSource.CLOSED ? 'offline' : 'reconnecting');
    };

    es.addEventListener('state', (ev) => {
      try {
        const msg = JSON.parse((ev as MessageEvent).data) as { topic: string; payload: string };
        this.applyStateUpdate(msg.topic, msg.payload, Date.now());
      } catch {
        // Ignore malformed frame
      }
    });

    es.addEventListener('registry', () => {
      if (this.registryTimer !== null) clearTimeout(this.registryTimer);
      this.registryTimer = setTimeout(() => {
        this.registryTimer = null;
        void this.refreshSnapshot().catch(() => {});
      }, REGISTRY_REFRESH_DEBOUNCE_MS);
    });
  }
}
