/**
 * Helpers for synchronizing Shoelace WebComponent properties safely before and after
 * `shoelace-autoloader.js` lazily defines and upgrades custom elements.
 *
 * Setting `.value` / `.checked` on an un-upgraded element creates an own JS property and can
 * also race with `<sl-select>` scanning its `<sl-option>` slot children. Writing the attribute
 * first and re-applying the property once both elements are defined fixes initial-load rendering.
 */

type ValEl = HTMLElement & { value: string | number };
type CheckedEl = HTMLElement & { checked: boolean };

type SlSelectEl = HTMLElement & { value: string; updateComplete?: Promise<unknown> };

export function setSlSelectValue(el: SlSelectEl, value: string): void {
  if (value === '') {
    el.removeAttribute('value');
  } else {
    el.setAttribute('value', value);
  }

  const applyLatest = () => {
    el.value = el.getAttribute('value') ?? '';
  };

  if (customElements.get('sl-select') && customElements.get('sl-option')) {
    applyLatest();
    const waitReady = el.updateComplete ?? Promise.resolve();
    void waitReady.then(() => requestAnimationFrame(applyLatest));
    return;
  }

  void Promise.all([
    customElements.whenDefined('sl-select'),
    customElements.whenDefined('sl-option'),
  ]).then(() => {
    const waitReady = el.updateComplete ?? Promise.resolve();
    void waitReady.then(() => requestAnimationFrame(applyLatest));
  });
}

export function setSlChecked(el: CheckedEl, checked: boolean): void {
  el.toggleAttribute('checked', checked);
  const tag = el.tagName.toLowerCase();
  if (customElements.get(tag)) {
    el.checked = checked;
    return;
  }
  void customElements.whenDefined(tag).then(() => {
    el.checked = el.hasAttribute('checked');
  });
}

export function setSlValue(el: ValEl, value: string | number): void {
  const strVal = String(value);
  el.setAttribute('value', strVal);
  const tag = el.tagName.toLowerCase();
  if (customElements.get(tag)) {
    el.value = value;
    return;
  }
  void customElements.whenDefined(tag).then(() => {
    const latest = el.getAttribute('value') ?? '';
    el.value = typeof value === 'number' ? Number(latest) : latest;
  });
}
