import {
  computeStats,
  exportHistoryCsv,
  exportHistoryJson,
  formatSensorValue,
} from '../formatters.ts';
import type { DashboardStore } from '../store.ts';
import type { ChartInstance, EntityModel } from '../types.ts';

function downloadText(filename: string, content: string, mime: string): void {
  const blob = new Blob([content], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
}

export class HappyChartModal extends HTMLElement {
  private store: DashboardStore | null = null;
  private entityId: string | null = null;
  private paused = false;
  private chart: ChartInstance | null = null;
  private dialogEl: (HTMLElement & { show?: () => void; hide?: () => void; open?: boolean; label?: string }) | null = null;
  private statsEl: HTMLElement | null = null;
  private canvasEl: HTMLCanvasElement | null = null;
  private pauseBtn: HTMLElement | null = null;

  private readonly onEntityUpdate = (ev: Event) => {
    const entity = (ev as CustomEvent<EntityModel>).detail;
    if (!this.paused && this.entityId && entity.id === this.entityId) {
      this.syncChart(entity);
    }
  };

  setStore(store: DashboardStore): void {
    if (this.store) {
      this.store.removeEventListener('entity-update', this.onEntityUpdate);
    }
    this.store = store;
    this.store.addEventListener('entity-update', this.onEntityUpdate);
  }

  connectedCallback(): void {
    if (this.dialogEl) return;
    this.innerHTML = `
      <sl-dialog label="Telemetry Chart" style="--width: min(820px, 94vw);">
        <div class="happy-stats-grid" data-role="stats"></div>
        <div class="happy-chart-canvas-wrap">
          <canvas data-role="canvas"></canvas>
        </div>
        <div slot="footer" class="happy-modal-footer">
          <div class="happy-modal-footer-group">
            <sl-button size="small" variant="default" data-action="pause">Pause</sl-button>
            <sl-button size="small" variant="default" data-action="clear">Clear</sl-button>
          </div>
          <div class="happy-modal-footer-group">
            <sl-button size="small" variant="neutral" data-action="csv">Export CSV</sl-button>
            <sl-button size="small" variant="neutral" data-action="json">Export JSON</sl-button>
            <sl-button size="small" variant="primary" data-action="close">Close</sl-button>
          </div>
        </div>
      </sl-dialog>
    `;

    this.dialogEl = this.querySelector('sl-dialog');
    this.statsEl = this.querySelector('[data-role="stats"]');
    this.canvasEl = this.querySelector('[data-role="canvas"]');
    this.pauseBtn = this.querySelector('[data-action="pause"]');

    this.dialogEl?.addEventListener('sl-after-hide', () => {
      this.entityId = null;
      this.destroyChart();
    });

    this.querySelector('[data-action="pause"]')?.addEventListener('click', () => {
      this.paused = !this.paused;
      if (this.pauseBtn) this.pauseBtn.textContent = this.paused ? 'Resume' : 'Pause';
      if (!this.paused && this.entityId && this.store) {
        const entity = this.store.getEntity(this.entityId);
        if (entity) this.syncChart(entity);
      }
    });

    this.querySelector('[data-action="clear"]')?.addEventListener('click', () => {
      if (this.entityId && this.store) {
        this.store.clearHistory(this.entityId);
      }
    });

    this.querySelector('[data-action="csv"]')?.addEventListener('click', () => {
      const entity = this.currentEntity();
      if (!entity) return;
      downloadText(`${entity.id}.csv`, exportHistoryCsv(entity), 'text/csv;charset=utf-8');
    });

    this.querySelector('[data-action="json"]')?.addEventListener('click', () => {
      const entity = this.currentEntity();
      if (!entity) return;
      downloadText(`${entity.id}.json`, exportHistoryJson(entity), 'application/json;charset=utf-8');
    });

    this.querySelector('[data-action="close"]')?.addEventListener('click', () => {
      this.dialogEl?.hide?.();
    });
  }

  disconnectedCallback(): void {
    if (this.store) {
      this.store.removeEventListener('entity-update', this.onEntityUpdate);
    }
    this.destroyChart();
  }

  openFor(entity: EntityModel): void {
    this.entityId = entity.id;
    this.paused = false;
    if (this.pauseBtn) this.pauseBtn.textContent = 'Pause';
    if (this.dialogEl) {
      const title = entity.discovery.name ?? entity.id;
      const unit = entity.discovery.unit_of_measurement;
      this.dialogEl.label = unit ? `${title} (${unit})` : title;
      if (typeof this.dialogEl.show === 'function') {
        this.dialogEl.show();
      } else {
        this.dialogEl.setAttribute('open', '');
      }
    }
    // Defer chart creation by a frame so dialog layout dimensions are ready
    requestAnimationFrame(() => {
      const current = this.currentEntity() ?? entity;
      this.destroyChart();
      this.syncChart(current);
    });
  }

  private currentEntity(): EntityModel | undefined {
    return this.entityId && this.store ? this.store.getEntity(this.entityId) : undefined;
  }

  private destroyChart(): void {
    if (this.chart) {
      this.chart.destroy();
      this.chart = null;
    }
  }

  private syncChart(entity: EntityModel): void {
    this.renderStats(entity);
    if (!this.canvasEl || !window.Chart) return;

    const styles = getComputedStyle(document.documentElement);
    const accent = styles.getPropertyValue('--happy-accent').trim() || '#38bdf8';
    const textMuted = styles.getPropertyValue('--happy-text-muted').trim() || '#94a3b8';
    const gridColor = styles.getPropertyValue('--happy-border').trim() || 'rgba(148,163,184,0.16)';

    const labels = entity.history.map((p) =>
      new Date(p.t).toLocaleTimeString([], { hour12: false }),
    );
    const values = entity.history.map((p) => p.v);

    if (!this.chart) {
      this.chart = new window.Chart(this.canvasEl, {
        type: 'line',
        data: {
          labels,
          datasets: [
            {
              label: entity.discovery.name ?? entity.id,
              data: values,
              borderColor: accent,
              backgroundColor: 'rgba(56, 189, 248, 0.16)',
              borderWidth: 2,
              fill: true,
              tension: 0.25,
              pointRadius: values.length > 60 ? 0 : 2.5,
              pointHoverRadius: 5,
            },
          ],
        },
        options: {
          responsive: true,
          maintainAspectRatio: false,
          animation: false,
          interaction: { mode: 'index', intersect: false },
          plugins: {
            legend: { display: false },
          },
          scales: {
            x: {
              ticks: { color: textMuted, maxTicksLimit: 8 },
              grid: { color: gridColor },
            },
            y: {
              ticks: { color: textMuted },
              grid: { color: gridColor },
            },
          },
        },
      });
    } else {
      this.chart.data.labels = labels;
      this.chart.data.datasets[0].data = values;
      this.chart.data.datasets[0].pointRadius = values.length > 60 ? 0 : 2.5;
      this.chart.update('none');
    }
  }

  private renderStats(entity: EntityModel): void {
    if (!this.statsEl) return;
    const stats = computeStats(entity.history);
    if (!stats) {
      this.statsEl.innerHTML = `<div class="happy-stat-box"><div class="happy-stat-label">Samples</div><div class="happy-stat-val">0</div></div>`;
      return;
    }

    const fmt = (n: number) => {
      const f = formatSensorValue(String(n), entity.discovery);
      return f.unit ? `${f.text} ${f.unit}` : f.text;
    };

    this.statsEl.innerHTML = `
      <div class="happy-stat-box"><div class="happy-stat-label">Latest</div><div class="happy-stat-val">${fmt(stats.latest)}</div></div>
      <div class="happy-stat-box"><div class="happy-stat-label">Min</div><div class="happy-stat-val">${fmt(stats.min)}</div></div>
      <div class="happy-stat-box"><div class="happy-stat-label">Max</div><div class="happy-stat-val">${fmt(stats.max)}</div></div>
      <div class="happy-stat-box"><div class="happy-stat-label">Average</div><div class="happy-stat-val">${fmt(stats.avg)}</div></div>
      <div class="happy-stat-box"><div class="happy-stat-label">Samples</div><div class="happy-stat-val">${stats.count}</div></div>
    `;
  }
}

customElements.define('happy-chart-modal', HappyChartModal);
