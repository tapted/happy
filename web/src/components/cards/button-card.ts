import { formatRelativeTime } from '../../formatters.ts';
import { HappyBaseCard } from './base-card.ts';

type SlButton = HTMLElement & { loading: boolean };

export class HappyButtonCard extends HappyBaseCard {
  private lastPressedEl!: HTMLElement;

  protected buildDom(): void {
    const { body } = this.createCardChrome();

    const row = document.createElement('div');
    row.className = 'happy-control-row';

    const btn = document.createElement('sl-button') as SlButton;
    btn.setAttribute('variant', 'primary');
    btn.setAttribute('outline', '');
    btn.setAttribute('size', 'small');
    btn.textContent = 'Press';

    this.lastPressedEl = document.createElement('span');
    this.lastPressedEl.className = 'happy-updated';
    this.lastPressedEl.style.marginLeft = 'auto';

    btn.addEventListener('click', async () => {
      btn.loading = true;
      try {
        await this.dispatchEntityCommand('PRESS', `Triggered ${this.displayName}`);
      } finally {
        btn.loading = false;
      }
    });

    row.append(btn, this.lastPressedEl);
    body.appendChild(row);
  }

  protected updateView(): void {
    const ts = Date.parse(this.entity.rawState);
    if (!Number.isNaN(ts) && ts > 86_400_000) {
      this.lastPressedEl.textContent = `Last: ${formatRelativeTime(ts)}`;
      this.lastPressedEl.title = new Date(ts).toLocaleString();
    } else {
      this.lastPressedEl.textContent = 'Never pressed';
      this.lastPressedEl.title = '';
    }
  }
}

customElements.define('happy-button-card', HappyButtonCard);
