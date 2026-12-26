import {
  describeDayMask,
  detectAlarmComposites,
  parseDayMaskDays,
  type AlarmComposite,
} from '../composites.ts';
import { DashboardStore } from '../store.ts';
import type { ConnectionStatus, EntityModel, SectionKind } from '../types.ts';
import type { HappyAlarmCard } from './cards/alarm-card.ts';
import type { HappyBaseCard } from './cards/base-card.ts';
import { createCardForDomain } from './cards/card-registry.ts';
import type { HappyChartModal } from './happy-chart-modal.ts';

interface SectionMeta {
  kind: SectionKind;
  title: string;
  icon: string;
}

const SECTIONS: SectionMeta[] = [
  { kind: 'controls', title: 'Controls', icon: 'mdi:tune-variant' },
  { kind: 'sensors', title: 'Sensors', icon: 'mdi:chart-line' },
  { kind: 'diagnostics', title: 'Diagnostics', icon: 'mdi:stethoscope' },
];

const THEME_STORAGE_KEY = 'happy-dashboard-theme';

export class HappyDashboard extends HTMLElement {
  private readonly store = new DashboardStore();
  private readonly cardsById = new Map<string, { domain: string; el: HappyBaseCard }>();
  private readonly alarmCardsByKey = new Map<string, { alarm: AlarmComposite; el: HappyAlarmCard }>();
  private readonly entityIdToAlarmKey = new Map<string, string>();
  private filterQuery = '';
  private tickTimer: ReturnType<typeof setInterval> | null = null;

  private titleEl!: HTMLElement;
  private metaEl!: HTMLElement;
  private statusPillEl!: HTMLElement;
  private statusTextEl!: HTMLElement;
  private logsBtnEl!: HTMLElement;
  private themeBtnEl!: HTMLElement;
  private summaryEl!: HTMLElement;
  private sectionsHostEl!: HTMLElement;
  private emptyEl!: HTMLElement;
  private toastHostEl!: HTMLElement;
  private chartModalEl!: HappyChartModal;

  connectedCallback(): void {
    this.initTheme();
    this.renderShell();
    this.wireEvents();
    void this.store.start().catch((err) => {
      const msg = err instanceof Error ? err.message : String(err);
      this.showToast(`Failed to load device snapshot: ${msg}`, 'danger');
    });

    this.tickTimer = setInterval(() => {
      for (const entity of this.store.entities) {
        const entry = this.cardsById.get(entity.id);
        if (entry && !entry.el.classList.contains('happy-hidden')) {
          entry.el.updateEntity(entity);
        }
      }
    }, 10_000);
  }

  disconnectedCallback(): void {
    this.store.stop();
    if (this.tickTimer !== null) {
      clearInterval(this.tickTimer);
      this.tickTimer = null;
    }
  }

  private initTheme(): void {
    const saved = localStorage.getItem(THEME_STORAGE_KEY);
    const isDark = saved ? saved === 'dark' : true;
    this.applyTheme(isDark);
  }

  private applyTheme(isDark: boolean): void {
    document.documentElement.classList.toggle('sl-theme-dark', isDark);
    document.documentElement.classList.toggle('sl-theme-light', !isDark);
    localStorage.setItem(THEME_STORAGE_KEY, isDark ? 'dark' : 'light');
    if (this.themeBtnEl) {
      const icon = this.themeBtnEl.querySelector('iconify-icon');
      if (icon) icon.setAttribute('icon', isDark ? 'mdi:weather-sunny' : 'mdi:weather-night');
    }
  }

  private renderShell(): void {
    const isDark = document.documentElement.classList.contains('sl-theme-dark');
    this.innerHTML = `
      <div class="happy-shell">
        <header class="happy-header">
          <div class="happy-brand">
            <div class="happy-logo">
              <iconify-icon icon="mdi:chip"></iconify-icon>
            </div>
            <div class="happy-title-group">
              <div class="happy-title-row">
                <h1 class="happy-title" data-role="title">HAPPY Device</h1>
              </div>
              <div class="happy-meta" data-role="meta">Loading device metadata…</div>
            </div>
          </div>

          <div class="happy-actions">
            <span class="happy-status-pill" data-role="status-pill" data-status="connecting">
              <span class="happy-dot"></span>
              <span data-role="status-text">Connecting…</span>
            </span>

            <sl-button size="small" variant="default" data-action="refresh">
              <iconify-icon slot="prefix" icon="mdi:refresh"></iconify-icon>
              Refresh
            </sl-button>

            <sl-button size="small" variant="default" data-role="logs-btn" class="happy-hidden" target="_blank">
              <iconify-icon slot="prefix" icon="mdi:console-line"></iconify-icon>
              Logs
            </sl-button>

            <sl-button size="small" variant="default" data-action="theme" title="Toggle theme">
              <iconify-icon icon="${isDark ? 'mdi:weather-sunny' : 'mdi:weather-night'}"></iconify-icon>
            </sl-button>
          </div>
        </header>

        <div class="happy-toolbar">
          <sl-input class="happy-search" size="small" clearable placeholder="Filter entities by name, domain, or class…" data-role="search">
            <iconify-icon slot="prefix" icon="mdi:magnify"></iconify-icon>
          </sl-input>
          <div class="happy-summary-chips" data-role="summary"></div>
        </div>

        <main data-role="sections"></main>

        <div class="happy-empty happy-hidden" data-role="empty">
          <iconify-icon icon="mdi:radar" style="font-size: 40px; margin-bottom: 10px;"></iconify-icon>
          <div style="font-weight: 600; margin-bottom: 4px;">No entities visible</div>
          <div style="font-size: 0.85rem;">Waiting for HAPPY entities to register on this device.</div>
        </div>
      </div>

      <happy-chart-modal></happy-chart-modal>
      <div class="happy-toast-stack" data-role="toasts"></div>
    `;

    this.titleEl = this.querySelector('[data-role="title"]')!;
    this.metaEl = this.querySelector('[data-role="meta"]')!;
    this.statusPillEl = this.querySelector('[data-role="status-pill"]')!;
    this.statusTextEl = this.querySelector('[data-role="status-text"]')!;
    this.logsBtnEl = this.querySelector('[data-role="logs-btn"]')!;
    this.themeBtnEl = this.querySelector('[data-action="theme"]')!;
    this.summaryEl = this.querySelector('[data-role="summary"]')!;
    this.sectionsHostEl = this.querySelector('[data-role="sections"]')!;
    this.emptyEl = this.querySelector('[data-role="empty"]')!;
    this.toastHostEl = this.querySelector('[data-role="toasts"]')!;
    this.chartModalEl = this.querySelector('happy-chart-modal') as HappyChartModal;
    this.chartModalEl.setStore(this.store);
  }

  private wireEvents(): void {
    this.store.addEventListener('snapshot', () => this.renderSnapshot());
    this.store.addEventListener('entity-update', (ev) => {
      const entity = (ev as CustomEvent<EntityModel>).detail;
      const alarmKey = this.entityIdToAlarmKey.get(entity.id);
      if (alarmKey) {
        const alarmEntry = this.alarmCardsByKey.get(alarmKey);
        if (alarmEntry) alarmEntry.el.refreshFromStore();
        return;
      }
      const entry = this.cardsById.get(entity.id);
      if (entry) {
        entry.el.updateEntity(entity);
      }
    });
    this.store.addEventListener('status', (ev) => {
      this.updateStatus((ev as CustomEvent<ConnectionStatus>).detail);
    });

    this.querySelector('[data-action="refresh"]')?.addEventListener('click', async () => {
      try {
        await this.store.refreshSnapshot();
        this.showToast('Refreshed device snapshot', 'success');
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        this.showToast(`Refresh failed: ${msg}`, 'danger');
      }
    });

    this.themeBtnEl.addEventListener('click', () => {
      const currentlyDark = document.documentElement.classList.contains('sl-theme-dark');
      this.applyTheme(!currentlyDark);
    });

    const searchInput = this.querySelector('[data-role="search"]') as (HTMLElement & { value: string }) | null;
    searchInput?.addEventListener('sl-input', () => {
      this.filterQuery = (searchInput.value ?? '').trim().toLowerCase();
      this.applyFilter();
    });
    searchInput?.addEventListener('sl-clear', () => {
      this.filterQuery = '';
      this.applyFilter();
    });

    this.addEventListener('happy-open-chart', (ev) => {
      const entity = (ev as CustomEvent<EntityModel>).detail;
      this.chartModalEl.openFor(entity);
    });

    this.addEventListener('happy-toast', (ev) => {
      const { message, variant } = (ev as CustomEvent<{ message: string; variant?: 'info' | 'success' | 'danger' }>).detail;
      this.showToast(message, variant ?? 'info');
    });
  }

  private updateStatus(status: ConnectionStatus): void {
    this.statusPillEl.dataset.status = status;
    const labels: Record<ConnectionStatus, string> = {
      connecting: 'Connecting…',
      connected: 'Live',
      reconnecting: 'Reconnecting…',
      offline: 'Offline',
    };
    this.statusTextEl.textContent = labels[status];
  }

  private renderSnapshot(): void {
    const dev = this.store.device;
    const title = dev?.name || 'HAPPY Device';
    this.titleEl.textContent = title;
    document.title = `${title} — HAPPY Dashboard`;

    const metaParts: string[] = [];
    if (dev?.model) metaParts.push(dev.model);
    if (dev?.manufacturer) metaParts.push(dev.manufacturer);
    if (dev?.sw_version) metaParts.push(`v${dev.sw_version}`);
    this.metaEl.textContent = metaParts.join(' · ') || 'Home Assistant Plus Plus';

    const logsUrl = this.store.logsLink;
    if (logsUrl) {
      this.logsBtnEl.setAttribute('href', logsUrl);
      this.logsBtnEl.classList.remove('happy-hidden');
    } else {
      this.logsBtnEl.classList.add('happy-hidden');
    }

    const entities = this.store.entities;
    const { alarms, consumedEntityIds } = detectAlarmComposites(entities);

    // Map constituent entity IDs -> alarm composite key for live SSE updates
    this.entityIdToAlarmKey.clear();
    const activeAlarmKeys = new Set<string>();
    for (const alarm of alarms) {
      activeAlarmKeys.add(alarm.key);
      for (const id of alarm.memberIds) {
        this.entityIdToAlarmKey.set(id, alarm.key);
      }
    }
    for (const [key, entry] of this.alarmCardsByKey.entries()) {
      if (!activeAlarmKeys.has(key)) {
        entry.el.remove();
        this.alarmCardsByKey.delete(key);
      }
    }

    const activeStandaloneIds = new Set(
      entities.filter((e) => !consumedEntityIds.has(e.id)).map((e) => e.id),
    );
    for (const [id, entry] of this.cardsById.entries()) {
      if (!activeStandaloneIds.has(id)) {
        entry.el.remove();
        this.cardsById.delete(id);
      }
    }

    const bySection = new Map<SectionKind, EntityModel[]>([
      ['controls', []],
      ['sensors', []],
      ['diagnostics', []],
    ]);
    for (const entity of entities) {
      if (consumedEntityIds.has(entity.id)) continue;
      bySection.get(entity.section)!.push(entity);
    }

    this.sectionsHostEl.innerHTML = '';

    // Dedicated Alarms section when one or more AlarmController composites are present
    if (alarms.length > 0) {
      const secEl = document.createElement('section');
      secEl.className = 'happy-section';
      secEl.dataset.section = 'alarms';

      const hdr = document.createElement('div');
      hdr.className = 'happy-section-header';
      hdr.innerHTML = `
        <h2 class="happy-section-title">
          <iconify-icon icon="mdi:alarm-multiple"></iconify-icon>
          <span>Alarms</span>
        </h2>
        <span class="happy-section-count" data-role="count">${alarms.length}</span>
      `;

      const grid = document.createElement('div');
      grid.className = 'happy-grid happy-grid--alarms';

      for (const alarm of alarms) {
        let entry = this.alarmCardsByKey.get(alarm.key);
        if (!entry) {
          const el = document.createElement('happy-alarm-card') as HappyAlarmCard;
          entry = { alarm, el };
          this.alarmCardsByKey.set(alarm.key, entry);
        } else {
          entry.alarm = alarm;
        }
        entry.el.dataset.alarmKey = alarm.key;
        entry.el.setAlarm(alarm, this.store);
        grid.appendChild(entry.el);
      }

      secEl.append(hdr, grid);
      this.sectionsHostEl.appendChild(secEl);
    }

    for (const meta of SECTIONS) {
      const list = bySection.get(meta.kind)!;
      if (list.length === 0) continue;

      const secEl = document.createElement('section');
      secEl.className = 'happy-section';
      secEl.dataset.section = meta.kind;

      const hdr = document.createElement('div');
      hdr.className = 'happy-section-header';
      hdr.innerHTML = `
        <h2 class="happy-section-title">
          <iconify-icon icon="${meta.icon}"></iconify-icon>
          <span>${meta.title}</span>
        </h2>
        <span class="happy-section-count" data-role="count">${list.length}</span>
      `;

      const grid = document.createElement('div');
      grid.className = 'happy-grid';

      for (const entity of list) {
        let entry = this.cardsById.get(entity.id);
        if (!entry || entry.domain !== entity.domain) {
          const el = createCardForDomain(entity.domain);
          entry = { domain: entity.domain, el };
          this.cardsById.set(entity.id, entry);
        }
        entry.el.dataset.entityId = entity.id;
        entry.el.setContext(entity, this.store);
        grid.appendChild(entry.el);
      }

      secEl.append(hdr, grid);
      this.sectionsHostEl.appendChild(secEl);
    }

    const chartableCount = entities.filter((e) => e.isNumeric).length;
    const summaryParts = [`${entities.length} entities`];
    if (alarms.length > 0) summaryParts.push(`${alarms.length} ${alarms.length === 1 ? 'alarm' : 'alarms'}`);
    summaryParts.push(`${chartableCount} live charts`);
    this.summaryEl.textContent = summaryParts.join(' · ');
    this.applyFilter();
  }

  private applyFilter(): void {
    const q = this.filterQuery;
    let totalVisible = 0;

    for (const secEl of Array.from(this.sectionsHostEl.querySelectorAll<HTMLElement>('.happy-section'))) {
      let visibleInSection = 0;

      const alarmCards = Array.from(secEl.querySelectorAll<HTMLElement>('[data-alarm-key]'));
      for (const card of alarmCards) {
        const entry = this.alarmCardsByKey.get(card.dataset.alarmKey ?? '');
        const alarm = entry?.alarm;
        const scheduleText = alarm ? describeDayMask(parseDayMaskDays(alarm.dayMask.rawState)) : '';
        const match =
          !q ||
          !alarm ||
          alarm.title.toLowerCase().includes(q) ||
          alarm.key.toLowerCase().includes(q) ||
          'alarm'.includes(q) ||
          scheduleText.toLowerCase().includes(q) ||
          (alarm.tone?.rawState ?? '').toLowerCase().includes(q);
        card.classList.toggle('happy-hidden', !match);
        if (match) visibleInSection++;
      }

      const cards = Array.from(secEl.querySelectorAll<HTMLElement>('[data-entity-id]'));
      for (const card of cards) {
        const entity = this.store.getEntity(card.dataset.entityId ?? '');
        const match =
          !q ||
          !entity ||
          (entity.discovery.name ?? '').toLowerCase().includes(q) ||
          entity.id.toLowerCase().includes(q) ||
          entity.domain.toLowerCase().includes(q) ||
          (entity.discovery.device_class ?? '').toLowerCase().includes(q);
        card.classList.toggle('happy-hidden', !match);
        if (match) visibleInSection++;
      }
      secEl.classList.toggle('happy-hidden', visibleInSection === 0);
      const badge = secEl.querySelector('[data-role="count"]');
      if (badge) badge.textContent = String(visibleInSection);
      totalVisible += visibleInSection;
    }

    this.emptyEl.classList.toggle('happy-hidden', totalVisible > 0);
  }

  private showToast(message: string, variant: 'info' | 'success' | 'danger' = 'info'): void {
    const el = document.createElement('div');
    el.className = 'happy-toast';
    el.dataset.variant = variant;
    const iconName =
      variant === 'danger'
        ? 'mdi:alert-circle-outline'
        : variant === 'success'
          ? 'mdi:check-circle-outline'
          : 'mdi:information-outline';
    el.innerHTML = `<iconify-icon icon="${iconName}"></iconify-icon><span></span>`;
    el.querySelector('span')!.textContent = message;
    this.toastHostEl.appendChild(el);
    setTimeout(() => el.remove(), 3500);
  }
}

customElements.define('happy-dashboard', HappyDashboard);
