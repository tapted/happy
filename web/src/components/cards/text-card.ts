import { setSlValue } from '../../sl-helpers.ts';
import { HappyBaseCard } from './base-card.ts';

type SlInput = HTMLElement & { value: string };
type SlButton = HTMLElement & { disabled: boolean };

export class HappyTextCard extends HappyBaseCard {
  private inputEl!: SlInput;
  private saveBtn!: SlButton;
  private dirty = false;

  protected buildDom(): void {
    const { body } = this.createCardChrome();

    const row = document.createElement('div');
    row.className = 'happy-control-row';

    const input = document.createElement('sl-input') as SlInput;
    input.setAttribute('size', 'small');
    this.inputEl = input;

    const btn = document.createElement('sl-button') as SlButton;
    btn.setAttribute('size', 'small');
    btn.setAttribute('variant', 'primary');
    btn.textContent = 'Save';
    btn.disabled = true;
    this.saveBtn = btn;

    const commit = () => {
      this.dirty = false;
      btn.disabled = true;
      void this.dispatchEntityCommand(input.value, `Saved ${this.displayName}`);
    };

    input.addEventListener('sl-input', () => {
      this.dirty = input.value !== this.entity.rawState;
      btn.disabled = !this.dirty;
    });

    input.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') commit();
    });

    btn.addEventListener('click', commit);

    row.append(input, btn);
    body.appendChild(row);
  }

  protected updateView(): void {
    if (!this.dirty) {
      setSlValue(this.inputEl, this.entity.rawState);
      this.saveBtn.disabled = true;
    }
  }
}

customElements.define('happy-text-card', HappyTextCard);
