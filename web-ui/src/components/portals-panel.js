import { button, check, element, note, row, select } from './dom.js';
import { slider } from './slider.js';

const MAX_PORTALS = 8;

export function portalsPanel({ store }) {
  const portals = store.state.document.portals ?? [];
  const active = portals.find(portal => portal.id === store.view.portalEdit);
  const choose = id => store.setView({
    portalEdit: id, selection: [], tool: 'move', pathEditing: null, pathPoint: null
  }, false);
  const add = button('Add Echo Portal', async () => {
    const reply = await store.command({ op: 'portal.create' });
    const id = reply?.payload?.details?.portalId;
    if (id != null) choose(id);
  }, { disabled: portals.length >= MAX_PORTALS || !store.ready });
  const list = element('div', { className: 'stack', role: 'group', 'aria-label': 'Echo portals' },
    portals.map(portal => button(
      `#${portal.id} · ${portal.name || 'Echo portal'} · ${portal.enabled ? 'Enabled' : 'Disabled'}`,
      () => choose(portal.id),
      { 'aria-pressed': String(portal === active), className: portal === active ? 'active' : '' }
    )));
  const children = [add, list];
  if (active) {
    const set = patch => store.command({ op: 'portal.set', id: active.id, ...patch });
    const setEcho = (key, value) => set({ echo: { [key]: value } });
    const common = (label, key, min, max, step, unit) =>
      slider(label, active[key], min, max, step, value => set({ [key]: value }), unit);
    const echo = active.echo;
    const percent = (label, key, max = 100) =>
      slider(label, echo[key] * 100, 0, max, 1, value => setEcho(key, value / 100), '%');
    children.push(
      check('Enabled', active.enabled, enabled => set({ enabled }), { 'aria-label': 'Portal Enabled' }),
      row('Type', select('Portal Type', [['echo', 'Echo']], active.type, type => set({ type }))),
      note('Echo portal active · future types (Dispersive, Pitch) extend this slot'),
      row('Name', element('input', {
        type: 'text', value: active.name, maxLength: 64, 'aria-label': 'Portal Name',
        'data-focus-key': `portal-${active.id}-name`,
        onchange: e => set({ name: e.target.value }),
        onkeydown: e => { if (e.key === 'Enter') e.target.blur(); }
      })),
      ...['X', 'Y', 'Z'].map((axis, i) => slider(axis, active.positionM[i], i === 2 ? 0 : -200,
        i === 2 ? 30 : 200, 0.05, value => set({ positionM: active.positionM.map((v, j) => i === j ? value : v) }), 'm')),
      common('Facing', 'azimuthDeg', -180, 180, 1, '°'),
      common('Width', 'widthM', 0.5, 40, 0.1, 'm'),
      common('Level', 'levelDb', -36, 12, 0.1, 'dB'),
      row('Delay mode', select('Portal Delay mode', [['distance', 'Distance'], ['time', 'Time']],
        echo.delayMode, value => setEcho('delayMode', value))),
      slider(echo.delayMode === 'distance' ? 'Extra delay' : 'Delay', echo.delayMs,
        0, 1500, 1, value => setEcho('delayMs', value), 'ms'),
      percent('Feedback', 'feedback', 85),
      slider('Taps', echo.taps, 1, 8, 1, value => setEcho('taps', value)),
      percent('Diffusion', 'diffusion'),
      percent('Damping', 'damping'),
      percent('Spread', 'spread'),
      percent('Wind mod', 'modDepth'),
      button('Delete', () => store.command({ op: 'portal.delete', id: active.id }),
        { className: 'danger', 'aria-label': `Delete portal ${active.id}` })
    );
  }
  return {
    hint: `${portals.length} / ${MAX_PORTALS}`,
    nodes: [element('div', { className: 'portals-panel stack' }, children)]
  };
}
