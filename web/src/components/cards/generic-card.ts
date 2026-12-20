import { formatRelativeTime } from '../../formatters.ts';
import { HappyBaseCard } from './base-card.ts';

export class HappyGenericCard extends HappyBaseCard {
  private stateEl!: HTMLElement;
  private updatedEl!: HTMLElement;

  protected buildDom(): void {
    const { body } = this.createCardChrome();
    const row = document.createElement('div');
    row.className = 'happy-value-row';

    this.stateEl = document.createElement('span');
    this.stateEl.className = 'happy-value happy-value--text';
    this.updatedEl = document.createElement('span');
    this.updatedEl.className = 'happy-updated';

    row.append(this.stateEl, this.updatedEl);
    body.appendChild(row);
  }

  protected updateView(): void {
    this.stateEl.textContent = this.entity.rawState || '—';
    this.updatedEl.textContent = formatRelativeTime(this.entity.lastUpdated);
  }
}

customElements.define('happy-generic-card', HappyGenericCard);
