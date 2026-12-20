import { defaultIconFor } from '../../formatters.ts';
import type { DashboardStore } from '../../store.ts';
import type { EntityModel } from '../../types.ts';

export abstract class HappyBaseCard extends HTMLElement {
  protected entity!: EntityModel;
  protected store!: DashboardStore;
  private initialized = false;

  setContext(entity: EntityModel, store: DashboardStore): void {
    this.entity = entity;
    this.store = store;
    if (!this.initialized) {
      this.initialized = true;
      this.buildDom();
    }
    this.updateView();
  }

  updateEntity(entity: EntityModel): void {
    this.entity = entity;
    if (this.initialized) {
      this.updateView();
    }
  }

  protected get iconName(): string {
    return (
      this.entity.discovery.icon ||
      defaultIconFor(this.entity.domain, this.entity.discovery.device_class)
    );
  }

  protected get displayName(): string {
    return this.entity.discovery.name || this.entity.id;
  }

  protected get subtitle(): string {
    const parts = [this.entity.domain];
    if (this.entity.discovery.device_class) {
      parts.push(this.entity.discovery.device_class.replace(/_/g, ' '));
    }
    return parts.join(' · ');
  }

  protected createCardChrome(rightHtml = ''): { card: HTMLElement; body: HTMLElement; iconWrap: HTMLElement } {
    this.innerHTML = '';
    const card = document.createElement('div');
    card.className = 'happy-card';

    const head = document.createElement('div');
    head.className = 'happy-card-head';

    const ident = document.createElement('div');
    ident.className = 'happy-card-identity';

    const iconWrap = document.createElement('div');
    iconWrap.className = 'happy-card-icon';
    const icon = document.createElement('iconify-icon');
    icon.setAttribute('icon', this.iconName);
    iconWrap.appendChild(icon);

    const textCol = document.createElement('div');
    textCol.style.minWidth = '0';

    const nameEl = document.createElement('div');
    nameEl.className = 'happy-card-name';
    nameEl.textContent = this.displayName;
    nameEl.title = this.displayName;

    const subEl = document.createElement('div');
    subEl.className = 'happy-card-sub';
    subEl.textContent = this.subtitle;

    textCol.append(nameEl, subEl);
    ident.append(iconWrap, textCol);
    head.appendChild(ident);

    if (rightHtml) {
      const right = document.createElement('div');
      right.innerHTML = rightHtml;
      head.appendChild(right);
    }

    const body = document.createElement('div');
    body.className = 'happy-card-body';

    card.append(head, body);
    this.appendChild(card);
    return { card, body, iconWrap };
  }

  protected async dispatchEntityCommand(payload: string, successToast?: string): Promise<void> {
    const topic = this.entity.commandTopic;
    if (!topic) return;
    try {
      await this.store.sendCommand(topic, payload);
      if (successToast) {
        this.emitToast(successToast, 'success');
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      this.emitToast(`Failed to update ${this.displayName}: ${msg}`, 'danger');
    }
  }

  protected emitToast(message: string, variant: 'info' | 'success' | 'danger' = 'info'): void {
    this.dispatchEvent(
      new CustomEvent('happy-toast', {
        bubbles: true,
        detail: { message, variant },
      }),
    );
  }

  protected emitOpenChart(): void {
    this.dispatchEvent(
      new CustomEvent('happy-open-chart', {
        bubbles: true,
        detail: this.entity,
      }),
    );
  }

  protected abstract buildDom(): void;
  protected abstract updateView(): void;
}
