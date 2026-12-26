import { hexToRgb, rgbToHex } from '../../formatters.ts';
import { setSlChecked, setSlSelectValue, setSlValue } from '../../sl-helpers.ts';
import type { LightStatePayload } from '../../types.ts';
import { HappyBaseCard } from './base-card.ts';

type SlSwitch = HTMLElement & { checked: boolean };
type SlRange = HTMLElement & { value: number };
type SlColorPicker = HTMLElement & { value: string };
type SlSelect = HTMLElement & { value: string };

export class HappyLightCard extends HappyBaseCard {
  private iconWrap!: HTMLElement;
  private powerEl!: SlSwitch;
  private brightnessEl: SlRange | null = null;
  private brightnessValEl: HTMLElement | null = null;
  private colorEl: SlColorPicker | null = null;
  private effectEl: SlSelect | null = null;
  private parsedState: LightStatePayload = { state: 'OFF', brightness: 255, color: { r: 255, g: 255, b: 255 } };
  private syncing = false;
  private debounceTimer: ReturnType<typeof setTimeout> | null = null;

  protected buildDom(): void {
    const { body, iconWrap } = this.createCardChrome(`<sl-switch data-role="power"></sl-switch>`);
    this.iconWrap = iconWrap;
    this.powerEl = this.querySelector('[data-role="power"]') as SlSwitch;

    const controls = document.createElement('div');
    controls.className = 'happy-light-controls';

    const d = this.entity.discovery;
    const supportsBrightness = Boolean(d.brightness);
    const supportsRgb = Boolean(d.supported_color_modes?.includes('rgb'));
    const effects = d.effect && Array.isArray(d.effect_list) ? d.effect_list : [];

    if (supportsBrightness) {
      const wrap = document.createElement('div');
      const labelRow = document.createElement('div');
      labelRow.className = 'happy-light-color-row';
      labelRow.innerHTML = `<span class="happy-card-sub">Brightness</span><span class="happy-card-sub" data-role="bri-val">0%</span>`;
      this.brightnessValEl = labelRow.querySelector('[data-role="bri-val"]');

      const range = document.createElement('sl-range') as SlRange;
      range.setAttribute('min', '0');
      range.setAttribute('max', '255');
      range.setAttribute('step', '1');
      this.brightnessEl = range;

      range.addEventListener('sl-change', () => {
        if (this.syncing) return;
        const bri = Number(range.value);
        this.parsedState.brightness = bri;
        this.parsedState.state = bri > 0 ? 'ON' : 'OFF';
        this.sendLightState();
      });

      wrap.append(labelRow, range);
      controls.appendChild(wrap);
    }

    if (supportsRgb) {
      const row = document.createElement('div');
      row.className = 'happy-light-color-row';
      const lbl = document.createElement('span');
      lbl.className = 'happy-card-sub';
      lbl.textContent = 'Color';

      const picker = document.createElement('sl-color-picker') as SlColorPicker;
      picker.setAttribute('size', 'small');
      picker.setAttribute('hoist', '');
      picker.setAttribute('no-format-toggle', '');
      this.colorEl = picker;

      picker.addEventListener('sl-change', () => {
        if (this.syncing) return;
        const rgb = hexToRgb(picker.value);
        if (!rgb) return;
        this.parsedState.color = rgb;
        this.parsedState.state = 'ON';
        this.sendLightState(true);
      });

      row.append(lbl, picker);
      controls.appendChild(row);
    }

    if (effects.length > 0) {
      const sel = document.createElement('sl-select') as SlSelect;
      sel.setAttribute('size', 'small');
      sel.setAttribute('placeholder', 'Effect');
      sel.setAttribute('hoist', '');
      effects.forEach((eff, idx) => {
        const opt = document.createElement('sl-option');
        opt.setAttribute('value', String(idx));
        opt.textContent = eff;
        sel.appendChild(opt);
      });
      this.effectEl = sel;

      sel.addEventListener('sl-change', () => {
        if (this.syncing || sel.value === '') return;
        const chosen = effects[Number(sel.value)];
        if (chosen === undefined) return;
        this.parsedState.effect = chosen;
        this.parsedState.state = 'ON';
        this.sendLightState();
      });

      controls.appendChild(sel);
    }

    body.appendChild(controls);

    this.powerEl.addEventListener('sl-change', () => {
      if (this.syncing) return;
      this.parsedState.state = this.powerEl.checked ? 'ON' : 'OFF';
      this.sendLightState();
    });
  }

  protected updateView(): void {
    try {
      const data = JSON.parse(this.entity.rawState) as LightStatePayload;
      this.parsedState = { ...this.parsedState, ...data };
    } catch {
      this.parsedState.state = this.entity.rawState.trim().toUpperCase() === 'ON' ? 'ON' : 'OFF';
    }

    const isOn = this.parsedState.state === 'ON';
    this.syncing = true;
    setSlChecked(this.powerEl, isOn);
    this.iconWrap.dataset.active = String(isOn);

    if (this.brightnessEl && typeof this.parsedState.brightness === 'number') {
      setSlValue(this.brightnessEl, this.parsedState.brightness);
      if (this.brightnessValEl) {
        this.brightnessValEl.textContent = `${Math.round((this.parsedState.brightness / 255) * 100)}%`;
      }
    }

    if (this.colorEl && this.parsedState.color) {
      const { r, g, b } = this.parsedState.color;
      const hex = rgbToHex(r, g, b);
      setSlValue(this.colorEl, hex);
      if (isOn) {
        this.iconWrap.style.background = `rgba(${r}, ${g}, ${b}, 0.22)`;
        this.iconWrap.style.color = hex;
      } else {
        this.iconWrap.style.background = '';
        this.iconWrap.style.color = '';
      }
    }

    if (this.effectEl && this.parsedState.effect) {
      const effects = this.entity.discovery.effect_list ?? [];
      const idx = effects.indexOf(this.parsedState.effect);
      setSlSelectValue(this.effectEl, idx >= 0 ? String(idx) : '');
    }
    this.syncing = false;
  }

  private sendLightState(debounce = false): void {
    const emit = () => {
      const payload: LightStatePayload = {
        state: this.parsedState.state === 'ON' ? 'ON' : 'OFF',
      };
      if (this.entity.discovery.brightness && typeof this.parsedState.brightness === 'number') {
        payload.brightness = this.parsedState.brightness;
      }
      if (this.entity.discovery.supported_color_modes?.includes('rgb') && this.parsedState.color) {
        payload.color = this.parsedState.color;
      }
      if (this.parsedState.effect) {
        payload.effect = this.parsedState.effect;
      }
      void this.dispatchEntityCommand(JSON.stringify(payload));
    };

    if (debounce) {
      if (this.debounceTimer !== null) clearTimeout(this.debounceTimer);
      this.debounceTimer = setTimeout(emit, 120);
    } else {
      emit();
    }
  }
}

customElements.define('happy-light-card', HappyLightCard);
