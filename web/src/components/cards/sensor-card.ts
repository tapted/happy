import { formatRelativeTime, formatSensorValue } from '../../formatters.ts';
import type { HappySparkline } from '../happy-sparkline.ts';
import { HappyBaseCard } from './base-card.ts';

export class HappySensorCard extends HappyBaseCard {
  private cardEl!: HTMLElement;
  private valueEl!: HTMLElement;
  private unitEl!: HTMLElement;
  private updatedEl!: HTMLElement;
  private sparklineEl!: HappySparkline;
  private expandBtn!: HTMLElement;

  protected buildDom(): void {
    const { card, body } = this.createCardChrome(
      `<sl-tooltip content="Open live chart"><sl-icon-button name="graph-up" label="Expand chart" data-role="expand" class="happy-hidden"></sl-icon-button></sl-tooltip>`,
    );
    this.cardEl = card;
    this.expandBtn = card.querySelector('[data-role="expand"]')!;

    const valueRow = document.createElement('div');
    valueRow.className = 'happy-value-row';

    const valWrap = document.createElement('div');
    this.valueEl = document.createElement('span');
    this.valueEl.className = 'happy-value';
    this.unitEl = document.createElement('span');
    this.unitEl.className = 'happy-unit';
    valWrap.append(this.valueEl, this.unitEl);

    this.updatedEl = document.createElement('span');
    this.updatedEl.className = 'happy-updated';

    valueRow.append(valWrap, this.updatedEl);

    this.sparklineEl = document.createElement('happy-sparkline') as HappySparkline;
    this.sparklineEl.classList.add('happy-hidden');

    body.append(valueRow, this.sparklineEl);

    this.cardEl.addEventListener('click', () => {
      if (this.entity.isNumeric) {
        this.emitOpenChart();
      }
    });
  }

  protected updateView(): void {
    const formatted = formatSensorValue(this.entity.rawState, this.entity.discovery);
    this.valueEl.textContent = formatted.text;
    this.valueEl.classList.toggle('happy-value--text', formatted.isTextual);
    this.valueEl.title = formatted.tooltip ?? '';
    this.unitEl.textContent = formatted.unit;
    this.updatedEl.textContent = formatRelativeTime(this.entity.lastUpdated);

    const showChart = this.entity.isNumeric;
    this.cardEl.classList.toggle('happy-card--clickable', showChart);
    this.expandBtn.classList.toggle('happy-hidden', !showChart);
    this.sparklineEl.classList.toggle('happy-hidden', !showChart);
    if (showChart) {
      this.sparklineEl.setSamples(this.entity.history);
    }
  }
}

customElements.define('happy-sensor-card', HappySensorCard);
