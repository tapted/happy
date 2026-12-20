import { HappyBaseCard } from './base-card.ts';

type SlButton = HTMLElement & { disabled: boolean };

export class HappyTimeCard extends HappyBaseCard {
  private inputEl!: HTMLInputElement;
  private saveBtn!: SlButton;
  private dirty = false;

  protected buildDom(): void {
    const { body } = this.createCardChrome();

    const row = document.createElement('div');
    row.className = 'happy-control-row';

    const input = document.createElement('input');
    input.type = 'time';
    input.step = '1';
    input.className = 'happy-time-input';
    this.inputEl = input;

    const btn = document.createElement('sl-button') as SlButton;
    btn.setAttribute('size', 'small');
    btn.setAttribute('variant', 'primary');
    btn.textContent = 'Set';
    btn.disabled = true;
    this.saveBtn = btn;

    const commit = () => {
      if (!input.value) return;
      const normalized = input.value.length === 5 ? `${input.value}:00` : input.value;
      this.dirty = false;
      btn.disabled = true;
      void this.dispatchEntityCommand(normalized, `Updated ${this.displayName}`);
    };

    input.addEventListener('input', () => {
      this.dirty = true;
      btn.disabled = false;
    });

    btn.addEventListener('click', commit);

    row.append(input, btn);
    body.appendChild(row);
  }

  protected updateView(): void {
    if (!this.dirty) {
      const m = this.entity.rawState.match(/^(\d{2}:\d{2}(?::\d{2})?)/);
      this.inputEl.value = m ? m[1] : '';
      this.saveBtn.disabled = true;
    }
  }
}

customElements.define('happy-time-card', HappyTimeCard);
