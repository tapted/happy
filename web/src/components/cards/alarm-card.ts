import {
  computeNextTrigger,
  DAY_FULL_NAMES,
  DAY_LETTERS,
  describeDayMask,
  formatCountdown,
  formatDayMaskDays,
  formatTriggerWhen,
  parseDayMaskDays,
  parseTimeHms,
  type AlarmComposite,
} from '../../composites.ts';
import { setSlChecked, setSlSelectValue } from '../../sl-helpers.ts';
import type { DashboardStore } from '../../store.ts';

type SlSwitch = HTMLElement & { checked: boolean };
type SlSelect = HTMLElement & { value: string };
type SlButton = HTMLElement & { loading: boolean; disabled: boolean };

const ALARM_CLOCK_SVG = `
<svg class="happy-alarm-svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
  <circle cx="12" cy="13" r="8"/>
  <path d="M12 9v4l2.5 1.5"/>
  <path class="happy-alarm-bell-l" d="M5 3 2 6"/>
  <path class="happy-alarm-bell-r" d="m22 6-3-3"/>
  <path d="M6.38 18.7 4 21"/>
  <path d="M17.64 18.67 20 21"/>
</svg>`;

const TONE_SVG = `
<svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
  <path d="M9 18V5l12-2v13"/>
  <circle cx="6" cy="18" r="3"/>
  <circle cx="18" cy="16" r="3"/>
</svg>`;

const TEST_PLAY_SVG = `
<svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
  <polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"/>
  <path d="M15.54 8.46a5 5 0 0 1 0 7.07"/>
  <path d="M19.07 4.93a10 10 0 0 1 0 14.14"/>
</svg>`;

const PRESETS: Array<{ label: string; mask: string }> = [
  { label: 'Weekdays', mask: '_MTWTF_' },
  { label: 'Weekends', mask: 'S_____S' },
  { label: 'Every day', mask: 'SMTWTFS' },
];

export class HappyAlarmCard extends HTMLElement {
  private alarm!: AlarmComposite;
  private store!: DashboardStore;
  private initialized = false;
  private syncing = false;
  private timeDirty = false;
  private toneOptions: string[] = [];
  private countdownTimer: ReturnType<typeof setInterval> | null = null;

  private cardEl!: HTMLElement;
  private iconWrap!: HTMLElement;
  private titleEl!: HTMLElement;
  private scheduleEl!: HTMLElement;
  private armedSwitch!: SlSwitch;
  private countdownBadgeEl!: HTMLElement;
  private countdownMainEl!: HTMLElement;
  private countdownWhenEl!: HTMLElement;
  private timeInputEl!: HTMLInputElement;
  private timeApplyBtn!: SlButton;
  private dayButtons: HTMLButtonElement[] = [];
  private presetButtons: HTMLButtonElement[] = [];
  private toneRowEl!: HTMLElement;
  private toneSelectEl: SlSelect | null = null;
  private testBtnEl: SlButton | null = null;

  connectedCallback(): void {
    this.startCountdownTicker();
  }

  disconnectedCallback(): void {
    if (this.countdownTimer !== null) {
      clearInterval(this.countdownTimer);
      this.countdownTimer = null;
    }
  }

  setAlarm(alarm: AlarmComposite, store: DashboardStore): void {
    this.alarm = alarm;
    this.store = store;
    if (!this.initialized) {
      this.initialized = true;
      this.buildDom();
    }
    this.updateView();
    this.startCountdownTicker();
  }

  refreshFromStore(): void {
    if (!this.initialized || !this.alarm || !this.store) return;
    const latestTime = this.store.getEntity(this.alarm.time.id);
    const latestMask = this.store.getEntity(this.alarm.dayMask.id);
    const latestTone = this.alarm.tone ? this.store.getEntity(this.alarm.tone.id) : undefined;
    const latestTest = this.alarm.testBtn ? this.store.getEntity(this.alarm.testBtn.id) : undefined;
    if (latestTime) this.alarm.time = latestTime;
    if (latestMask) this.alarm.dayMask = latestMask;
    if (latestTone) this.alarm.tone = latestTone;
    if (latestTest) this.alarm.testBtn = latestTest;
    this.updateView();
  }

  private startCountdownTicker(): void {
    if (this.countdownTimer !== null || !this.isConnected) return;
    this.countdownTimer = setInterval(() => {
      if (this.initialized) this.updateCountdown();
    }, 1000);
  }

  private prevMaskStorageKey(): string {
    return `happy-alarm-prev-${this.alarm.key}`;
  }

  private rememberActiveMask(mask: string): void {
    if (parseDayMaskDays(mask).some(Boolean)) {
      try {
        localStorage.setItem(this.prevMaskStorageKey(), mask);
      } catch {
        // Ignore storage errors
      }
    }
  }

  private loadRememberedMask(): string {
    try {
      const saved = localStorage.getItem(this.prevMaskStorageKey());
      if (saved && parseDayMaskDays(saved).some(Boolean)) return saved;
    } catch {
      // Ignore storage errors
    }
    return '_MTWTF_';
  }

  private buildDom(): void {
    this.innerHTML = '';

    const card = document.createElement('div');
    card.className = 'happy-card happy-alarm-card';
    this.cardEl = card;

    // --- Header ---
    const head = document.createElement('div');
    head.className = 'happy-card-head';

    const ident = document.createElement('div');
    ident.className = 'happy-card-identity';

    const iconWrap = document.createElement('div');
    iconWrap.className = 'happy-card-icon happy-alarm-icon';
    iconWrap.innerHTML = ALARM_CLOCK_SVG;
    this.iconWrap = iconWrap;

    const textCol = document.createElement('div');
    textCol.style.minWidth = '0';

    this.titleEl = document.createElement('div');
    this.titleEl.className = 'happy-card-name';

    this.scheduleEl = document.createElement('div');
    this.scheduleEl.className = 'happy-card-sub';

    textCol.append(this.titleEl, this.scheduleEl);
    ident.append(iconWrap, textCol);

    const toggle = document.createElement('sl-switch') as SlSwitch;
    toggle.setAttribute('aria-label', 'Enable alarm');
    this.armedSwitch = toggle;

    toggle.addEventListener('sl-change', () => {
      if (this.syncing) return;
      if (toggle.checked) {
        const restored = this.loadRememberedMask();
        void this.sendMask(restored);
      } else {
        this.rememberActiveMask(this.alarm.dayMask.rawState);
        void this.sendMask('_______');
      }
    });

    head.append(ident, toggle);

    // --- Hero Time + Countdown Row ---
    const hero = document.createElement('div');
    hero.className = 'happy-alarm-hero';

    const timeEditor = document.createElement('div');
    timeEditor.className = 'happy-alarm-time-editor';

    const timeInput = document.createElement('input');
    timeInput.type = 'time';
    timeInput.className = 'happy-alarm-time-input';
    timeInput.setAttribute('aria-label', `${this.alarm.title} time`);
    this.timeInputEl = timeInput;

    const applyBtn = document.createElement('sl-button') as SlButton;
    applyBtn.setAttribute('size', 'small');
    applyBtn.setAttribute('variant', 'primary');
    applyBtn.textContent = 'Set';
    applyBtn.classList.add('happy-hidden');
    this.timeApplyBtn = applyBtn;

    const commitTime = () => {
      if (!timeInput.value) return;
      const normalized = timeInput.value.length === 5 ? `${timeInput.value}:00` : timeInput.value;
      this.timeDirty = false;
      applyBtn.classList.add('happy-hidden');
      void this.dispatchCommand(this.alarm.time.commandTopic, normalized, `${this.alarm.title} set to ${timeInput.value}`);
    };

    timeInput.addEventListener('input', () => {
      this.timeDirty = true;
      applyBtn.classList.remove('happy-hidden');
      this.updateCountdown();
    });
    timeInput.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') commitTime();
    });
    applyBtn.addEventListener('click', commitTime);

    timeEditor.append(timeInput, applyBtn);

    const countdownBadge = document.createElement('div');
    countdownBadge.className = 'happy-alarm-countdown';
    this.countdownBadgeEl = countdownBadge;

    this.countdownMainEl = document.createElement('div');
    this.countdownMainEl.className = 'happy-alarm-countdown-main';
    this.countdownWhenEl = document.createElement('div');
    this.countdownWhenEl.className = 'happy-alarm-countdown-when';
    countdownBadge.append(this.countdownMainEl, this.countdownWhenEl);

    hero.append(timeEditor, countdownBadge);

    // --- 7-Day Pill Strip ---
    const daysBlock = document.createElement('div');
    daysBlock.className = 'happy-alarm-days-block';

    const pillsRow = document.createElement('div');
    pillsRow.className = 'happy-alarm-days';
    this.dayButtons = [];

    for (let i = 0; i < 7; i++) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'happy-day-pill';
      btn.textContent = DAY_LETTERS[i];
      btn.title = DAY_FULL_NAMES[i];
      btn.setAttribute('aria-label', DAY_FULL_NAMES[i]);
      btn.setAttribute('aria-pressed', 'false');

      btn.addEventListener('click', () => {
        const days = parseDayMaskDays(this.alarm.dayMask.rawState);
        days[i] = !days[i];
        const nextMask = formatDayMaskDays(days);
        this.rememberActiveMask(nextMask);
        void this.sendMask(nextMask);
      });

      this.dayButtons.push(btn);
      pillsRow.appendChild(btn);
    }

    const presetsRow = document.createElement('div');
    presetsRow.className = 'happy-alarm-presets';
    this.presetButtons = [];

    for (const preset of PRESETS) {
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'happy-preset-chip';
      chip.textContent = preset.label;
      chip.dataset.mask = preset.mask;
      chip.addEventListener('click', () => {
        this.rememberActiveMask(preset.mask);
        void this.sendMask(preset.mask);
      });
      this.presetButtons.push(chip);
      presetsRow.appendChild(chip);
    }

    daysBlock.append(pillsRow, presetsRow);

    // --- Tone + Test Footer Row ---
    const footerRow = document.createElement('div');
    footerRow.className = 'happy-alarm-footer';
    this.toneRowEl = footerRow;

    if (this.alarm.tone) {
      const toneWrap = document.createElement('div');
      toneWrap.className = 'happy-alarm-tone-wrap';

      const toneIcon = document.createElement('span');
      toneIcon.className = 'happy-alarm-tone-icon';
      toneIcon.innerHTML = TONE_SVG;

      this.toneOptions = Array.isArray(this.alarm.tone.discovery.options)
        ? this.alarm.tone.discovery.options.map(String)
        : [];

      const sel = document.createElement('sl-select') as SlSelect;
      sel.setAttribute('size', 'small');
      sel.setAttribute('hoist', '');
      sel.setAttribute('placeholder', 'Alarm tone');
      this.toneOptions.forEach((optLabel, idx) => {
        const opt = document.createElement('sl-option');
        opt.setAttribute('value', String(idx));
        opt.textContent = optLabel;
        sel.appendChild(opt);
      });
      this.toneSelectEl = sel;

      sel.addEventListener('sl-change', () => {
        if (this.syncing || sel.value === '') return;
        const chosen = this.toneOptions[Number(sel.value)];
        if (chosen !== undefined && this.alarm.tone) {
          void this.dispatchCommand(this.alarm.tone.commandTopic, chosen);
        }
      });

      toneWrap.append(toneIcon, sel);
      footerRow.appendChild(toneWrap);
    }

    if (this.alarm.testBtn) {
      const testBtn = document.createElement('sl-button') as SlButton;
      testBtn.setAttribute('size', 'small');
      testBtn.setAttribute('variant', 'default');
      testBtn.innerHTML = `<span slot="prefix" style="display:inline-flex;align-items:center;">${TEST_PLAY_SVG}</span>Test`;
      this.testBtnEl = testBtn;

      testBtn.addEventListener('click', async () => {
        if (!this.alarm.testBtn) return;
        testBtn.loading = true;
        this.iconWrap.classList.add('happy-alarm-ringing');
        const toneName = this.alarm.tone?.rawState;
        const label = toneName
          ? `Testing ${this.alarm.title} (${toneName})`
          : `Testing ${this.alarm.title}`;
        try {
          await this.dispatchCommand(this.alarm.testBtn.commandTopic, 'PRESS', label);
        } finally {
          testBtn.loading = false;
          setTimeout(() => this.iconWrap.classList.remove('happy-alarm-ringing'), 900);
        }
      });

      footerRow.appendChild(testBtn);
    }

    card.append(head, hero, daysBlock);
    if (footerRow.childElementCount > 0) {
      card.appendChild(footerRow);
    }
    this.appendChild(card);
  }

  private updateView(): void {
    const days = parseDayMaskDays(this.alarm.dayMask.rawState);
    const isArmed = days.some(Boolean);
    const canonicalMask = formatDayMaskDays(days);
    if (isArmed) {
      this.rememberActiveMask(canonicalMask);
    }

    this.cardEl.dataset.armed = String(isArmed);
    this.iconWrap.dataset.active = String(isArmed);
    this.titleEl.textContent = this.alarm.title;
    this.scheduleEl.textContent = describeDayMask(days);

    this.syncing = true;
    setSlChecked(this.armedSwitch, isArmed);

    if (!this.timeDirty) {
      const hms = parseTimeHms(this.alarm.time.rawState);
      if (hms) {
        const hh = String(hms.hour).padStart(2, '0');
        const mm = String(hms.minute).padStart(2, '0');
        const ss = String(hms.second).padStart(2, '0');
        // Include seconds only if non-zero so the picker stays crisp (HH:MM) for normal alarms
        if (hms.second > 0) {
          this.timeInputEl.step = '1';
          this.timeInputEl.value = `${hh}:${mm}:${ss}`;
        } else {
          this.timeInputEl.step = '60';
          this.timeInputEl.value = `${hh}:${mm}`;
        }
      }
      this.timeApplyBtn.classList.add('happy-hidden');
    }

    for (let i = 0; i < 7; i++) {
      const btn = this.dayButtons[i];
      if (!btn) continue;
      btn.classList.toggle('is-active', days[i]);
      btn.setAttribute('aria-pressed', String(days[i]));
    }

    for (const chip of this.presetButtons) {
      chip.classList.toggle('is-active', chip.dataset.mask === canonicalMask);
    }

    if (this.toneSelectEl && this.alarm.tone) {
      const idx = this.toneOptions.indexOf(this.alarm.tone.rawState);
      setSlSelectValue(this.toneSelectEl, idx >= 0 ? String(idx) : '');
    }

    this.toneRowEl.classList.toggle('happy-hidden', !this.toneSelectEl && !this.testBtnEl);
    this.syncing = false;

    this.updateCountdown();
  }

  private updateCountdown(): void {
    const timeStr = this.timeDirty && this.timeInputEl.value ? this.timeInputEl.value : this.alarm.time.rawState;
    const next = computeNextTrigger(timeStr, this.alarm.dayMask.rawState);
    if (!next) {
      this.countdownBadgeEl.dataset.armed = 'false';
      this.countdownMainEl.textContent = 'Disabled';
      this.countdownWhenEl.textContent = 'Toggle days to arm';
      return;
    }

    this.countdownBadgeEl.dataset.armed = 'true';
    this.countdownMainEl.textContent = formatCountdown(next);
    this.countdownWhenEl.textContent = formatTriggerWhen(next);
  }

  private async sendMask(mask: string): Promise<void> {
    await this.dispatchCommand(this.alarm.dayMask.commandTopic, mask);
  }

  private async dispatchCommand(
    topic: string | undefined,
    payload: string,
    successToast?: string,
  ): Promise<void> {
    if (!topic) return;
    try {
      await this.store.sendCommand(topic, payload);
      if (successToast) {
        this.emitToast(successToast, 'success');
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      this.emitToast(`Failed to update ${this.alarm.title}: ${msg}`, 'danger');
    }
  }

  private emitToast(message: string, variant: 'info' | 'success' | 'danger' = 'info'): void {
    this.dispatchEvent(
      new CustomEvent('happy-toast', {
        bubbles: true,
        detail: { message, variant },
      }),
    );
  }
}

customElements.define('happy-alarm-card', HappyAlarmCard);
