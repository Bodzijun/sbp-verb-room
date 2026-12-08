import { button, check, element, note, row, select } from './dom.js';
import { slider } from './slider.js';
import { DISPERSION_DEFAULTS, portalModuleOrder } from '../state/portal-modules.js';

const MAX_PORTALS = 8;
const MODULE_LABELS = { echo: 'Echo', dispersion: 'Dispersion' };
const TAGS = { echo: 'Echo', dispersion: 'Disp', geometry: 'Geometry' };
const ORDER_TIP = 'Echo + Dispersion sound the same in either order with Wind mod and Build-up off. Build-up puts Dispersion inside the Echo feedback loop in either order. Order will matter with non-linear modules (Pitch/Reverse, coming).';
const BUILD_UP_TIP = 'Enable Echo and Dispersion to use Build-up.';

export function portalsPanel({ store }) {
  const portals = store.state.document.portals ?? [];
  const modulesAvailable = store.state.capabilities?.features?.['portals.modules']?.available === true;
  const active = portals.find(portal => portal.id === store.view.portalEdit);
  const choose = id => store.setView({
    portalEdit: id, selection: [], tool: 'move', pathEditing: null, pathPoint: null
  }, false);
  const add = button('Add FX portal', async () => {
    const reply = await store.command({ op: 'portal.create' });
    const id = reply?.payload?.details?.portalId;
    if (id != null) choose(id);
  }, { disabled: portals.length >= MAX_PORTALS || !store.ready });
  const list = element('div', { className: 'stack portal-list', role: 'group', 'aria-label': 'Portals' },
    portals.map(portal => {
      const label = `#${portal.id} · ${portal.name || 'FX portal'}`;
      const enabled = { echo: portal.echo.enabled !== false, dispersion: portal.dispersion?.enabled };
      const activeModules = portalModuleOrder(portal.order).filter(id => enabled[id]);
      const tags = activeModules.length ? activeModules : ['geometry'];
      const description = [label, ...tags.map(id => MODULE_LABELS[id] ?? TAGS[id]), ...(!portal.enabled ? ['Disabled'] : [])].join(' · ');
      return element('button', {
        type: 'button', onclick: () => choose(portal.id), 'aria-label': description, title: description,
        'aria-pressed': String(portal === active), className: `portal-item${portal === active ? ' active' : ''}`,
        'data-portal-id': portal.id
      }, [element('span', { className: 'portal-item-label', text: label }),
        element('span', { className: 'portal-tags', 'aria-hidden': 'true' }, [
          ...tags.map(id => element('span', { className: `portal-tag portal-tag-${id}`, text: TAGS[id] })),
          !portal.enabled ? element('span', { className: 'portal-tag', text: 'Off' }) : null
        ])]);
    }));
  const children = [add, list];
  if (active) {
    const set = patch => store.command({ op: 'portal.set', id: active.id, ...patch });
    const echo = { enabled: true, ...active.echo };
    const dispersion = { ...DISPERSION_DEFAULTS, ...active.dispersion };
    const order = portalModuleOrder(active.order);
    const settings = { echo, dispersion };
    const cards = modulesAvailable ? order.map((id, index) => moduleCard({ store, portalId: active.id, id,
      settings, order, index, set })) : echoControls(echo, set);
    children.push(
      check('Enabled', active.enabled, enabled => set({ enabled }), { 'aria-label': 'Portal Enabled' }),
      row('Name', element('input', {
        type: 'text', value: active.name, maxLength: 64, 'aria-label': 'Portal Name',
        'data-focus-key': `portal-${active.id}-name`,
        onchange: e => set({ name: e.target.value }),
        onkeydown: e => { if (e.key === 'Enter') e.target.blur(); }
      })),
      section('Geometry', [geometryControls(active, set)]),
      section(modulesAvailable ? 'Modules' : 'Echo', cards, modulesAvailable ? ORDER_TIP : ''),
      button('Delete', () => store.command({ op: 'portal.delete', id: active.id }),
        { className: 'danger', 'aria-label': `Delete portal ${active.id}` })
    );
  }
  return {
    hint: `${portals.length} / ${MAX_PORTALS}`,
    nodes: [element('div', { className: 'portals-panel stack' }, children)]
  };
}

function section(title, children, tip = '') {
  return element('section', { className: 'portal-section stack', 'aria-label': title, ...(tip ? { 'aria-description': tip } : {}) }, [
    element('h3', { className: 'portal-group-title', text: title, ...(tip ? { title: tip } : {}) }), children
  ]);
}

function geometryControls(portal, set) {
  const common = (label, key, min, max, step, unit) =>
    slider(label, portal[key], min, max, step, value => set({ [key]: value }), unit);
  return element('div', { className: 'portal-geometry-grid' }, [
    ...['X', 'Y', 'Z'].map((axis, i) => slider(axis, portal.positionM[i], i === 2 ? 0 : -200,
      i === 2 ? 30 : 200, 0.05, value => set({ positionM: portal.positionM.map((v, j) => i === j ? value : v) }), 'm')),
    common('Facing', 'azimuthDeg', -180, 180, 1, '°'),
    common('Width', 'widthM', 0.5, 40, 0.1, 'm'),
    common('Level', 'levelDb', -36, 12, 0.1, 'dB')
  ]);
}

function moduleCard({ store, portalId, id, settings, order, index, set }) {
  const name = MODULE_LABELS[id], enabled = settings[id].enabled;
  const key = `portal-${portalId}-${id}`;
  const open = (id !== 'echo' || enabled) && (store.view.accordion?.[key] ?? true);
  const move = (offset, glyph, label) => {
    const target = index + offset, disabled = target < 0 || target >= order.length;
    const description = `Move ${name} ${label}`;
    return button(glyph, () => {
      const next = [...order];
      [next[index], next[target]] = [next[target], next[index]];
      set({ order: next });
    }, { disabled, 'aria-label': description, title: description, ...(!disabled ? { 'data-focus-key': `${key}-move` } : {}) });
  };
  const body = open ? (id === 'echo' ? echoControls(settings.echo, set) : dispersionControls(settings, set)) : [];
  return element('section', { className: `portal-module${enabled ? '' : ' is-off'}`, 'data-module': id, 'aria-label': name }, [
    element('div', { className: 'portal-module-head' }, [
      check('Enabled', enabled, value => set({ [id]: { enabled: value } }),
        { 'aria-label': `${name} Enabled`, 'data-focus-key': `${key}-enabled` }),
      element('h4', { text: name }),
      element('div', { className: 'portal-module-actions' }, [move(-1, '▲', 'up'), move(1, '▼', 'down'),
        button(open ? '▾' : '▸', () => store.setView({ accordion: { ...store.view.accordion, [key]: !open } }, false), {
          disabled: id === 'echo' && !enabled, 'aria-label': `${open ? 'Collapse' : 'Expand'} ${name}`,
          'aria-expanded': String(open), 'aria-controls': `${key}-body`, 'data-focus-key': `${key}-fold`
        })])
    ]),
    id === 'echo' && !enabled ? note('Off — geometry only') : null,
    element('div', { className: 'portal-module-body', id: `${key}-body`, hidden: !open }, body)
  ]);
}

function echoControls(echo, set) {
  const setEcho = (key, value) => set({ echo: { [key]: value } });
  const percent = (label, key, max = 100) =>
    slider(label, echo[key] * 100, 0, max, 1, value => setEcho(key, value / 100), '%');
  return [
    row('Delay mode', select('Portal Delay mode', [['distance', 'Distance'], ['time', 'Time']],
      echo.delayMode, value => setEcho('delayMode', value))),
    slider(echo.delayMode === 'distance' ? 'Extra delay' : 'Delay', echo.delayMs,
      0, 1500, 1, value => setEcho('delayMs', value), 'ms'),
    percent('Feedback', 'feedback', 85),
    slider('Taps', echo.taps, 1, 8, 1, value => setEcho('taps', value)),
    percent('Diffusion', 'diffusion'), percent('Damping', 'damping'),
    percent('Spread', 'spread'), percent('Wind mod', 'modDepth')
  ];
}

function dispersionControls({ echo, dispersion }, set) {
  const setDisp = (key, value) => set({ dispersion: { [key]: value } });
  const { lengthMs, effectiveMs, direction } = dispersion;
  const limited = dispersion.enabled && lengthMs - effectiveMs >= Math.max(1, lengthMs * 0.1);
  const control = (label, key, min, max, step, unit, options = {}) => slider(label, dispersion[key],
    min, max, step, value => setDisp(key, value), unit, { ...options, resetValue: DISPERSION_DEFAULTS[key] });
  const segments = element('div', { className: 'path-shape-seg portal-direction-seg', role: 'group', 'aria-label': 'Dispersion direction' },
    [['down', 'Down', 'Pitch falls over time'], ['up', 'Up', 'Pitch rises over time']].map(([id, label, title]) =>
      button(label, () => { if (id !== direction) setDisp('direction', id); }, {
        className: id === direction ? 'active' : '', 'aria-pressed': String(id === direction), title
      })));
  const buildUpDisabled = !echo.enabled || !dispersion.enabled;
  return [
    control('Length', 'lengthMs', 0, 100, 0.5, 'ms'),
    limited ? element('p', { className: 'note portal-length-limit', text: `${lengthMs} ms (effective ${effectiveMs.toFixed(1)} ms) · limited by section budget` }) : null,
    control('Frequency', 'centreHz', 100, 8000, 1, 'Hz', { log: true }),
    control('Width', 'widthOct', 0.5, 6, 0.1, 'oct'),
    row('Direction', segments),
    element('div', { className: 'portal-build-up', ...(buildUpDisabled ? { title: BUILD_UP_TIP } : {}) },
      check('Build-up', dispersion.buildUp, value => setDisp('buildUp', value), {
        disabled: buildUpDisabled, ...(buildUpDisabled ? { 'aria-description': BUILD_UP_TIP } : {})
      }))
  ];
}
