import { setSlSelectValue } from '../../sl-helpers.ts';
import { HappyBaseCard } from './base-card.ts';

type SlSelect = HTMLElement & { value: string };

export class HappySelectCard extends HappyBaseCard {
  private selectEl!: SlSelect;
  private options: string[] = [];
  private syncing = false;

  protected buildDom(): void {
    const { body } = this.createCardChrome();
    this.options = Array.isArray(this.entity.discovery.options)
      ? this.entity.discovery.options.map(String)
      : [];

    const sel = document.createElement('sl-select') as SlSelect;
    sel.setAttribute('size', 'medium');
    sel.setAttribute('hoist', '');
    // Use numeric indices as <sl-option> values because Shoelace forbids spaces in option values.
    this.options.forEach((label, idx) => {
      const opt = document.createElement('sl-option');
      opt.setAttribute('value', String(idx));
      opt.textContent = label;
      sel.appendChild(opt);
    });
    this.selectEl = sel;

    sel.addEventListener('sl-change', () => {
      if (this.syncing || sel.value === '') return;
      const chosen = this.options[Number(sel.value)];
      if (chosen !== undefined) {
        void this.dispatchEntityCommand(chosen);
      }
    });

    body.appendChild(sel);
  }

  protected updateView(): void {
    const idx = this.options.indexOf(this.entity.rawState);
    this.syncing = true;
    setSlSelectValue(this.selectEl, idx >= 0 ? String(idx) : '');
    this.syncing = false;
  }
}

customElements.define('happy-select-card', HappySelectCard);
