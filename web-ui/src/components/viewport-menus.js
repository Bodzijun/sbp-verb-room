// R070-D4: grouped drop-down menus for the preview toolbar (Navigation / Helpers / Objects).
//
// Design rules (owner: "no jumping UI"):
//  - the trigger buttons have a constant width: the number of hidden layers is a small badge drawn over the trigger corner,
//    never part of the layout; the full "Objects · 2 hidden" caption lives in the list header, title and aria-label;
//  - the list is an absolutely positioned overlay on top of the preview: opening, closing or changing it moves nothing;
//  - open / close touch only the menu's own DOM (no app re-render); a switch inside the list goes through the same
//    preferences / view commands as the old toolbar buttons and the list is rebuilt open by the next render.
import { element, button } from './dom.js';
import { VIS_GROUPS, VIS_LAYERS, hiddenCount, groupCaption, layerShown, layerContentCount } from '../viewport/visibility.js';

const registry = new Map();   // group id -> { wrapper, trigger, build }
let boundStore = null, globalHandlersInstalled = false;

const PERSPECTIVE_TOOLS = ['room', 'wall', 'floorZone', 'ceilingZone', 'plate', 'zoneBox', 'zonePoly'];
const RAY_ORDERS = [[0, 'Direct', 'Direct only'], [1, '+1st', 'Direct + first order'], [2, '+2nd', 'Direct + first + second order']];

function closeAll({ restoreFocus = false } = {}) {
  if (boundStore) boundStore.view.menuOpen = null;
  let focusTrigger = null;
  for (const [id, entry] of registry) {
    const popup = entry.wrapper.querySelector(':scope > .vis-popup');
    if (popup) { if (popup.contains(document.activeElement)) focusTrigger = entry.trigger; popup.remove(); }
    entry.trigger.setAttribute('aria-expanded', 'false');
    entry.trigger.classList.remove('active');
    entry.wrapper.classList.remove('is-open');
  }
  if (restoreFocus && focusTrigger) focusTrigger.focus({ preventScroll: true });
}

function placePopup(entry) {
  const popup = entry.wrapper.querySelector(':scope > .vis-popup');
  if (!popup) return;
  popup.style.left = ''; popup.style.right = '0';
  const bound = entry.wrapper.closest('.viewport-section')?.getBoundingClientRect() || { left: 0, right: innerWidth };
  let r = popup.getBoundingClientRect();
  if (r.left < bound.left + 2) { popup.style.right = 'auto'; popup.style.left = '0'; r = popup.getBoundingClientRect(); }
  if (r.right > bound.right - 2) popup.style.left = `${(parseFloat(popup.style.left) || 0) - (r.right - (bound.right - 2))}px`;
}

function openMenu(id, { focusFirst = false } = {}) {
  const entry = registry.get(id);
  if (!entry) return;
  closeAll();
  if (boundStore) boundStore.view.menuOpen = id;
  entry.wrapper.append(entry.build());
  entry.trigger.setAttribute('aria-expanded', 'true');
  entry.trigger.classList.add('active');
  entry.wrapper.classList.add('is-open');
  placePopup(entry);
  if (focusFirst) entry.wrapper.querySelector('.vis-popup button:not(:disabled)')?.focus({ preventScroll: true });
}

function installGlobalHandlers() {
  if (globalHandlersInstalled || typeof document === 'undefined') return;
  globalHandlersInstalled = true;
  // A click anywhere outside the open list (canvas, other panels, another toolbar control) closes it.
  document.addEventListener('pointerdown', e => {
    if (!boundStore?.view.menuOpen) return;
    if (e.target instanceof Element && (e.target.closest('.vis-menu') || e.target.closest('.dd-popup'))) return;
    closeAll();
  }, true);
  window.addEventListener('blur', () => { if (boundStore?.view.menuOpen) closeAll(); });
}

export function closeViewportMenus(options) { closeAll(options); }
export function openViewportMenuId() { return boundStore?.view.menuOpen ?? null; }

function lamp(on) { return element('i', { className: 'led', 'aria-hidden': 'true' }); }

function toggleItem({ focusKey, label, on, onToggle, title = '', note = '', idle = false, attrs = {} }) {
  return element('button', {
    type: 'button', className: `vis-item${on ? ' is-on' : ' is-off'}${idle ? ' idle' : ''}`,
    'aria-pressed': String(!!on), 'data-focus-key': focusKey, ...(title ? { title, 'aria-description': title } : {}), ...attrs,
    onclick: () => onToggle(!on)
  }, [lamp(on), element('span', { className: 'vis-label', text: label }), element('span', { className: 'vis-note', text: note })]);
}

function actionItem({ focusKey, label, onRun, title = '', note = '' }) {
  return element('button', {
    type: 'button', className: 'vis-item vis-action', 'data-focus-key': focusKey, ...(title ? { title } : {}),
    onclick: () => { closeAll(); onRun(); }
  }, [element('i', { className: 'vis-arrow', 'aria-hidden': 'true' }), element('span', { className: 'vis-label', text: label }), element('span', { className: 'vis-note', text: note })]);
}

export function viewportMenus({ store, viewport }) {
  boundStore = store;
  installGlobalHandlers();
  registry.clear();
  const state = store.state, prefs = state.preferences || {}, page = store.view.page;
  const setPrefs = patch => store.command({ op: 'preferences.set', patch });

  const layerItem = key => {
    const def = VIS_LAYERS[key], on = layerShown(prefs, key), count = layerContentCount(state, key);
    const idle = count === 0;
    const legacy = { paths: 'data-paths-toggle', zones: 'data-zones-toggle', clutter: 'data-clutter-toggle' }[key];
    const note = idle ? 'none' : (count && key !== 'sources' ? String(count) : '');
    return toggleItem({
      focusKey: `vis-${key}`, label: def.label, on, idle, note,
      title: `${on ? 'Hide' : 'Show'} ${def.label.toLowerCase()}. ${def.hint}`,
      attrs: { 'data-vis-layer': key, 'data-vis-state': on ? 'on' : 'off', ...(legacy ? { [legacy]: on ? 'on' : 'off' } : {}) },
      onToggle: next => setPrefs({ [def.pref]: next })
    });
  };

  const menus = {
    navigation: () => {
      const locked = !!state.document.editorFlags?.navLocked, mainLocked = !!prefs.mainViewportLocked;
      const items = [
        actionItem({ focusKey: 'vis-frame-all', label: 'Frame all', note: 'F', title: 'Fit the whole room in view (F)', onRun: () => viewport.frameAll() }),
        actionItem({ focusKey: 'vis-frame-sel', label: 'Frame selection', note: '⇧F', title: 'Fit the selected objects in view (Shift+F)', onRun: () => viewport.frameSelection() }),
        toggleItem({ focusKey: 'vis-lock-pan', label: 'Lock pan', on: locked, title: 'Keep the camera from panning while you work', attrs: { 'data-vis-nav': 'lock-pan' }, onToggle: navLocked => store.flags({ navLocked }) })
      ];
      if (page === 'main') items.push(toggleItem({ focusKey: 'vis-lock-main', label: 'Lock Main viewport', on: mainLocked, title: 'Main preview: selecting and camera only, no dragging of objects', attrs: { 'data-vis-nav': 'lock-main', 'aria-label': 'Lock Main viewport' }, onToggle: mainViewportLocked => setPrefs({ mainViewportLocked }) }));
      return { items, active: Number(locked) + Number(page === 'main' && mainLocked), hidden: 0 };
    },
    helpers: () => {
      const items = ['grid', 'scale', 'info', 'names', 'orientation', 'heightLines'].map(layerItem);
      const order = store.view.rayOrder ?? 2;
      items.push(element('div', { className: 'vis-rule', role: 'presentation' }));
      items.push(element('div', { className: 'vis-segment', role: 'group', 'aria-label': 'Ray preview order', title: 'Which reflection orders the Rays overlay draws' }, [
        element('span', { className: 'vis-label', text: 'Ray order' }),
        ...RAY_ORDERS.map(([value, text, long]) => element('button', {
          type: 'button', className: `vis-seg${order === value ? ' active' : ''}`, 'aria-pressed': String(order === value), 'aria-label': long, title: long,
          'data-focus-key': `vis-ray-order-${value}`, 'data-ray-order': String(value), onclick: () => store.setView({ rayOrder: value })
        }, [text]))
      ]));
      if (page === 'edit') {
        const follows = PERSPECTIVE_TOOLS.includes(store.view.tool), inset = store.view.perspectivePreview ?? follows;
        items.push(toggleItem({
          focusKey: 'vis-inset', label: 'Perspective inset', on: !!inset, title: '3D inset · default follows drawing tool',
          attrs: { 'data-vis-nav': 'inset', 'aria-label': 'Perspective preview' }, onToggle: () => store.setView({ perspectivePreview: !inset })
        }));
      }
      return { items, active: 0, hidden: hiddenCount(prefs, 'helpers') };
    },
    objects: () => {
      const items = ['sources', 'listener', 'paths', 'zones', 'clutter', 'portals', 'stateLabels', 'stateTint'].map(layerItem);
      items.push(toggleItem({
        focusKey: 'vis-receivers', label: 'Receivers', on: !!store.view.showMic, note: 'to scale', title: 'Show the microphone array to scale (off by default). Same switch as Edit room → Output.',
        attrs: { 'data-vis-layer': 'receivers', 'data-vis-state': store.view.showMic ? 'on' : 'off' }, onToggle: showMic => store.setView({ showMic })
      }));
      return { items, active: 0, hidden: hiddenCount(prefs, 'objects') };
    }
  };

  return VIS_GROUPS.map(group => {
    const model = menus[group.id]();
    const open = store.view.menuOpen === group.id;
    const caption = group.id === 'navigation' ? (model.active ? `${group.label} · ${model.active} locked` : group.label) : groupCaption(group.id, model.hidden);
    const badge = group.id === 'navigation' ? model.active : model.hidden;
    const popupId = `vis-popup-${group.id}`;
    const trigger = element('button', {
      type: 'button', className: `vis-trigger${open ? ' active' : ''}`, 'data-focus-key': `vis-trigger-${group.id}`, 'data-vis-trigger': group.id,
      'aria-haspopup': 'true', 'aria-expanded': String(open), 'aria-controls': popupId, 'aria-label': caption,
      title: `${group.title}${badge ? ` · ${caption}` : ''}`, 'data-vis-badge': String(badge)
    }, [element('span', { className: 'vis-trigger-text', text: group.label }), element('i', { className: 'dd-caret', 'aria-hidden': 'true' }),
      element('span', { className: `vis-badge${badge ? '' : ' empty'}${group.id === 'navigation' ? ' dot' : ''}`, 'aria-hidden': 'true', text: group.id === 'navigation' ? '' : String(badge || '') })]);
    const wrapper = element('div', { className: `vis-menu${open ? ' is-open' : ''}`, 'data-vis-menu': group.id });
    const build = () => {
      const header = element('div', { className: 'vis-head' }, [
        element('span', { className: 'vis-head-title', 'data-vis-caption': group.id, text: caption }),
        group.id === 'navigation' ? element('span', { className: 'vis-head-spacer' })
          : button('Show all', () => setPrefs(Object.fromEntries(Object.keys(VIS_LAYERS).filter(k => VIS_LAYERS[k].group === group.id).map(k => [VIS_LAYERS[k].pref, true]))), {
            className: 'vis-showall', disabled: model.hidden === 0, 'data-focus-key': `vis-showall-${group.id}`, 'aria-label': `Show all ${group.label.toLowerCase()}`, title: 'Switch every layer in this list back on'
          })
      ]);
      const popup = element('div', { id: popupId, className: 'vis-popup panel', role: 'group', 'aria-label': `${group.label} visibility`, 'data-vis-popup': group.id },
        [header, element('div', { className: 'vis-list' }, model.items),
          element('p', { className: 'vis-foot', text: group.id === 'navigation' ? 'Navigation never changes the sound.' : 'Display only · selected items stay' })]);
      popup.addEventListener('keydown', e => onPopupKeys(e, group.id));
      return popup;
    };
    trigger.addEventListener('click', () => { if (store.view.menuOpen === group.id) closeAll(); else openMenu(group.id); });
    trigger.addEventListener('keydown', e => {
      if (e.key === 'ArrowDown') { e.preventDefault(); if (store.view.menuOpen !== group.id) openMenu(group.id, { focusFirst: true }); else wrapper.querySelector('.vis-popup button:not(:disabled)')?.focus({ preventScroll: true }); }
      else if (e.key === 'Escape' && store.view.menuOpen === group.id) { e.preventDefault(); e.stopPropagation(); closeAll({ restoreFocus: true }); }
    });
    wrapper.append(trigger);
    if (open) wrapper.append(build());
    registry.set(group.id, { wrapper, trigger, build });
    if (open) queueMicrotask(() => placePopup(registry.get(group.id)));
    return wrapper;
  });
}

function onPopupKeys(e, id) {
  const entry = registry.get(id);
  if (!entry) return;
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); closeAll({ restoreFocus: true }); return; }
  if (e.key === 'Tab') { closeAll(); return; }   // focus then moves on naturally; the list never traps it
  const buttons = [...entry.wrapper.querySelectorAll('.vis-popup button:not(:disabled)')];
  const i = buttons.indexOf(document.activeElement);
  if (e.key === 'ArrowDown') { e.preventDefault(); buttons[Math.min(buttons.length - 1, i + 1)]?.focus({ preventScroll: true }); }
  else if (e.key === 'ArrowUp') { e.preventDefault(); if (i <= 0) entry.trigger.focus({ preventScroll: true }); else buttons[i - 1].focus({ preventScroll: true }); }
  else if (e.key === 'Home') { e.preventDefault(); buttons[0]?.focus({ preventScroll: true }); }
  else if (e.key === 'End') { e.preventDefault(); buttons.at(-1)?.focus({ preventScroll: true }); }
}
