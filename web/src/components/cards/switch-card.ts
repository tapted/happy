import { formatRelativeTime } from '../../formatters.ts';
import { setSlChecked } from '../../sl-helpers.ts';
import { HappyBaseCard } from './base-card.ts';

type SlSwitch = HTMLElement & { checked: boolean };

export class HappySwitchCard extends HappyBaseCard {
  private iconWrap!: HTMLElement;
  private switchEl!: SlSwitch;
  private stateLabel!: HTMLElement;
  private updatedEl!: HTMLElement;
  private syncing = false;

  protected buildDom(): void {
    const { body, iconWrap } = this.createCardChrome(`<sl-switch data-role="toggle"></sl-switch>`);
    this.iconWrap = iconWrap;
    this.switchEl = this.querySelector('[data-role="toggle"]') as SlSwitch;

    const row = document.createElement('div');
    row.className = 'happy-value-row';
    this.stateLabel = document.createElement('span');
    this.stateLabel.className = 'happy-value happy-value--text';
    this.updatedEl = document.createElement('span');
    this.updatedEl.className = 'happy-updated';
    row.append(this.stateLabel, this.updatedEl);
    body.appendChild(row);

    this.switchEl.addEventListener('sl-change', () => {
      if (this.syncing) return;
      void this.dispatchEntityCommand(this.switchEl.checked ? 'ON' : 'OFF');
    });
  }

  protected updateView(): void {
    const isOn = this.entity.rawState.trim().toUpperCase() === 'ON';
    this.syncing = true;
    setSlChecked(this.switchEl, isOn);
    this.syncing = false;
    this.iconWrap.dataset.active = String(isOn);
    this.stateLabel.textContent = isOn ? 'On' : 'Off';
    this.updatedEl.textContent = formatRelativeTime(this.entity.lastUpdated);
  }
}

customElements.define('happy-switch-card', HappySwitchCard);
