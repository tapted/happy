import './button-card.ts';
import './generic-card.ts';
import './light-card.ts';
import './select-card.ts';
import './sensor-card.ts';
import './switch-card.ts';
import './text-card.ts';
import './time-card.ts';
import type { HappyBaseCard } from './base-card.ts';

const DOMAIN_TO_TAG: Record<string, string> = {
  sensor: 'happy-sensor-card',
  light: 'happy-light-card',
  switch: 'happy-switch-card',
  select: 'happy-select-card',
  button: 'happy-button-card',
  text: 'happy-text-card',
  time: 'happy-time-card',
};

export function createCardForDomain(domain: string): HappyBaseCard {
  const tag = DOMAIN_TO_TAG[domain] ?? 'happy-generic-card';
  return document.createElement(tag) as HappyBaseCard;
}
