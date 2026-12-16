import { autoNumberSources } from '../viewport/t13.js';
import { applySourceBatch, canSum, planSourceFormat, planSourceSum, sumState } from './source-actions.js';
import { element, button, select, check, row, unavailable, scrollArea, accordionSection } from '../components/dom.js';
import { tabs } from '../components/tabs.js';
import { parameterToggle, outputParts, makeupControls, sourceParts, listenerParts, sceneFacts, parameterSwitch, heading } from '../components/inspector.js';
import { decayPanel } from '../components/decay.js';
import { modulationPanel } from '../components/modulation.js';
import { outputMeters, sourceMeters, stemMeters, mixerScale, sourceIsGated, outName, outColour, METER_MODES, getMeterMode, setMeterMode } from '../components/meters.js';
import { slider, numericField } from '../components/slider.js';
import { FORMATS, LAYOUTS, MICS, channels, budget, sourceInputRouting, unavailableInputRanges, positionedDryWarning, SOURCES_OUTPUT_HINT } from '../state/selectors.js';
import { targetKnob } from '../components/command-knob.js';
import { viewportState } from '../viewport/effective-scene.js';
import { computeRoomMetrics } from '../viewport/room-metrics.js';
import { isValidSourceColorHex, sourceStripColour } from '../viewport/colour.js';
import { openSourceColorPopover } from '../components/source-color-picker.js';
import { modKey } from '../state/platform.js';
import { rangeSelection, toggleSelection } from '../state/selection.js';
// The main page only edits sources and the listener; surfaces belong to Edit room.
export const mainSelectable = ref => ref && ['source', 'listener'].includes(ref.kind);
export function macroRow(ctx) {
  const { store, param } = ctx;
  const target = targetKnob(store);
  const ghost = (key, label) => element('div', { className: 'ghost-macro' }, [element('span', { className: 'rotary unavailable-dial', text: '' }), element('b', { text: 'unavailable' }), unavailable(store.state, key, label)]);
  return element('section', { className: 'macro-row panel' }, [param('size', {knob:true,label:'Size'}), param('absorption', { knob: true, label: 'Absorption' }), target, param('predelay', {knob:true,label:'Predelay'}), param('stereoWidth', {knob:true,label:'Stereo width'}), param('gain', { knob: true, label: 'Output' })]);
}
// ── Context rack: [status | selected object or scene facts] ---------------------------------
const rtText = v => Number.isFinite(v) && v > 0 ? `${v.toFixed(2)} s` : '—';
function statusCard(ctx) {
  const { store } = ctx, state = store.state, diag = store.telemetry['diagnostics.tail'];
  const card = element('div', { className: 'card status-card' }, [element('div', { className: 'card-title' }, 'Reverb time')]);
  const body = element('div', { className: 'card-body' }, [element('div', { className: 'rt-large', text: diag ? rtText(diag.rt60[3]) : '—' }), element('p', { className: 'note rt-caption', text: ctx.bridge.mode === 'mock' ? 'SYNTHETIC · mock RT60' : 'Engine model · RT60', title: ctx.bridge.mode === 'mock' ? 'Test telemetry, not an engine estimate' : 'Modelled decay estimate' }),
    ...['Low', 'Mid', 'High'].map((n, i) => element('div', { className: 'rt-band', style: `--band-colour:${['#d49b75', '#bdb585', '#a99bc8'][i]}` }, [element('span', { text: n }), element('i', {}, element('b', { style: `width:${Math.min(100, (diag?.rt60[[0, 3, 6][i]] || 0) / 8 * 100)}%` })), element('span', { text: diag ? rtText(diag.rt60[[0, 3, 6][i]]) : '—' })])),
    element('div', { className: 'listen' }, [heading('Listen · solo'), element('div', { className: 'inline' }, [parameterToggle(ctx, 'soloDirect', 'Direct'), parameterToggle(ctx, 'soloEarly', 'Early'), parameterToggle(ctx, 'soloTail', 'Tail')]),
      element('div', { className: 'inline' }, [creativeButton(ctx, 'freeze', 'Freeze')])])]);
  card.append(body);
  card.dispose = store.subscribe(({ reason }) => {
    if (reason !== 'diagnostics.tail') return;
    const d = store.telemetry['diagnostics.tail'], large = body.querySelector('.rt-large'); if (large) large.textContent = rtText(d.rt60[3]);
    const rows = body.querySelectorAll('.rt-band'); [0, 3, 6].forEach((b, i) => { rows[i].lastChild.textContent = rtText(d.rt60[b]); rows[i].querySelector('b').style.width = `${Math.min(100, d.rt60[b] / 8 * 100)}%`; });
  });
  return card;
}
function selectedCard(ctx) {
  const { store } = ctx, state = store.state, ref = store.view.selection.find(mainSelectable);
  const srcObj = ref?.kind === 'source' ? state.document.sources[ref.index] : null;
  const title = !ref ? 'Scene' : ref.kind === 'source' ? `Source ${String(ref.index + 1).padStart(2, '0')} · ${srcObj?.name || ''}` : 'Listener';
  const titleChildren = srcObj
    ? [element('i', { className: 'source-color-dot', style: `background:${sourceStripColour(srcObj, ref.index)}`, 'aria-hidden': 'true' }), title]
    : title;
  const head = element('div', { className: 'card-title' }, [element('span', {}, titleChildren)]);
  if (ref) head.append(button('×', () => store.setView({ selection: [] }), { className: 'card-close', 'aria-label': 'Clear selection', title: 'Clear selection' }));
  const body = element('div', { className: 'card-grid' });
  let disposeScene = null;
  if (ref?.kind === 'source') {
    const p = sourceParts(ctx, ref.index, { collapsible: true });
    if (p) {
      const poseSections = [
        accordionSection(store, 'main.pose', { title: 'Pose', className: 'main-acc-pose', nodes: p.pose }),
        accordionSection(store, 'main.orientation', { title: 'Orientation / Azimuth keys', nodes: p.orientation }),
        accordionSection(store, 'main.path', { title: 'Path', hint: p.pathHint, hintClass: 'path-meta', nodes: p.path })
      ].filter(Boolean);
      const settingsSections = [
        accordionSection(store, 'main.source.routing', { title: 'Source & routing', nodes: [...p.identity, ...p.routingOnly] }),
        accordionSection(store, 'main.source.directivity', { title: 'Directivity', hint: p.directivityHint, nodes: p.directivity }),
        accordionSection(store, 'main.source.level', { title: 'Level', nodes: p.level }),
        p.points.length ? accordionSection(store, 'main.source.points', { title: 'Channel points', nodes: p.points }) : null
      ].filter(Boolean);
      body.append(
        element('div', { className: 'stack pose-column' }, [scrollArea(poseSections, { rootClass: 'col-sa', className: 'col-scroll pose-scroll stack' })]),
        element('div', { className: 'stack settings-column' }, [scrollArea(settingsSections, { rootClass: 'col-sa', className: 'col-scroll settings-scroll stack' })])
      );
    }
  } else if (ref?.kind === 'listener') {
    const p = listenerParts(ctx, { collapsible: true });
    const poseSections = [
      accordionSection(store, 'main.pose', { title: 'Pose', className: 'main-acc-pose', nodes: p.pose }),
      accordionSection(store, 'main.orientation', { title: 'Orientation / Azimuth keys', nodes: p.orientation }),
      accordionSection(store, 'main.path', { title: 'Path', hint: p.pathHint, hintClass: 'path-meta', nodes: p.path })
    ].filter(Boolean);
    const settingsSections = [
      accordionSection(store, 'main.listener.output', { title: 'Output / microphones', nodes: p.output.main })
    ].filter(Boolean);
    body.append(
      element('div', { className: 'stack pose-column' }, [scrollArea(poseSections, { rootClass: 'col-sa', className: 'col-scroll pose-scroll stack' })]),
      element('div', { className: 'stack settings-column' }, [scrollArea(settingsSections, { rootClass: 'col-sa', className: 'col-scroll settings-scroll stack' })])
    );
  } else {
    const usage = budget(state.document);
    const effScene = viewportState(state, false).document.scene;
    const metrics = computeRoomMetrics(effScene);
    const dimNode = element('span', { className: 'scene-dimensions', text: metrics.dimensionsText });
    const areaNode = element('span', { className: 'scene-area', text: metrics.areaText });
    const volNode = element('span', { className: 'scene-volume', text: metrics.volumeText });
    const modeRow = row('Mode', state.parameters.effective.mode);
    body.append(element('div', { className: 'stack wide' }, [element('div', { className: 'facts-line' }, [row('Sources', `${state.document.sources.length} / ${state.limits.maxSources}`), row('Points', `${usage.points} / ${state.limits.maxPoints}`), row('Walls', `${state.document.scene.walls.length} / ${state.limits.maxWalls}`)]),
      element('div', { className: 'facts-grid' }, [
        modeRow,
        Object.assign(row('L × W × H', dimNode), { title: 'Bounding dimensions (length × width × height)' }),
        row('Output', LAYOUTS[state.document.output.layout + 1]),
        row('Floor area', areaNode),
        row('Microphones', MICS[state.document.output.micPattern]),
        row('Volume', volNode)
      ]),
      usage.overlap ? element('p', { className: 'warning', text: 'Source routes overlap.', title: 'Multiple sources read the same input channels.' }) : null,
      element('div', { className: 'pick-chips' }, [button('Listener', () => store.setView({ selection: [{ kind: 'listener', index: 0 }] }), {
        title: 'Select a source or the Listener here or in the viewport. Walls and materials are edited in Edit room.',
        'aria-description': 'Select a source or the Listener here or in the viewport. Walls and materials are edited in Edit room.'
      }), ...state.document.sources.map((src, index) => button(`${String(index + 1).padStart(2, '0')} ${src.name}`, () => store.setView({ selection: [{ kind: 'source', index }] }), { title: src.name }))])]));
    disposeScene = store.subscribe(({ reason }) => {
      if (!['parameters', 'snapshot', 'patch'].includes(reason) || !store.state) return;
      const m = computeRoomMetrics(viewportState(store.state, false).document.scene);
      dimNode.textContent = m.dimensionsText;
      areaNode.textContent = m.areaText;
      volNode.textContent = m.volumeText;
      if (modeRow.lastChild) modeRow.lastChild.textContent = store.state.parameters.effective.mode;
    });
  }
  const card = element('div', { className: `card selected-card${ref ? ' has-selection' : ''}` }, [head, scrollArea(body, { className: 'card-body' })]);
  if (disposeScene) card.dispose = disposeScene;
  return card;
}
export function mainContext(ctx) {
  const root = element('section', { className: 'context panel main-context' }, [statusCard(ctx), selectedCard(ctx)]);
  return root;
}
// ── Sources: DAW-style mixer strips -------------------------------------------------------
const sourceBatchStatus = new WeakMap();
const sumTitle = 'Sum channels to one point';
const singleChannelSumTitle = 'Sum is unavailable for a single input channel.';

function fitWarning({ skippedSources, missingChannels, excessPoints }) {
  if (!skippedSources) return '';
  const shortage = [missingChannels && `${missingChannels} inputs`, excessPoints && `${excessPoints} points`].filter(Boolean);
  return [...shortage, `${skippedSources} sources did not fit (unchanged)`].join(' / ');
}

function sourceOut(host, source, index, config) {
  const selected = source.stem ?? 0;
  const isOff = bus => !(host.stemBuses?.[bus] ?? bus === 0);
  const labels = Array.from({ length: 4 }, (_, bus) =>
    `${outName(bus)}${isOff(bus) ? ' · off → OUT 1' : ''}`);
  const title = bus => `${labels[bus]}. ${isOff(bus) ? `${outName(bus)} is disabled in the host: enable aux outputs (e.g. REAPER Pin Connector), otherwise this source plays through OUT 1.` : 'Outputs OUT 2–4 must be enabled in the host (e.g. REAPER Pin Connector); disabled ones play through OUT 1.'} Changing Out on a selected source routes all selected sources.`;
  const out = select(`Source ${index + 1} Out`, labels, selected, value => {
    out.value = selected;
    config(Number(value));
  }, { className: `dd source-out${isOff(selected) ? ' warning' : ''}`, style: outColour(selected),
    title: title(selected), 'aria-description': title(selected), reselect: true,
    'data-focus-key': `source-out-${index}` });
  return out;
}

function mixerSegments(label, options, change, key = label.toLowerCase(), { activeClass = false, className = '' } = {}) {
  const controls = options.map(([value, text, title]) => button(text, () => change(value), {
    ...(title ? { title, 'aria-description': title } : {}), 'aria-pressed': 'false', 'data-focus-key': `${key}-${value}`
  }));
  const sync = value => controls.forEach((control, i) => {
    const on = options[i][0] === value;
    control.setAttribute('aria-pressed', String(on));
    if (activeClass) control.classList.toggle('active', on);
  });
  return { node: element('div', { className: `mixer-segments${className ? ` ${className}` : ''}`, role: 'group', 'aria-label': label }, controls), sync };
}

export function sourcesPanel(ctx) {
  const { store, param } = ctx, state = store.state, flags = state.document.editorFlags, usage = budget(state.document);
  const sources = state.document.sources;
  const available = Math.min(state.host.inputChannels, state.limits.maxInputs);
  const layout = state.preferences?.sourcesLayout ?? 'rows', strips = layout === 'strips';
  const root = element('div', { className: `sources-panel sources-${layout}` });
  const status = sourceBatchStatus.get(store) ?? { pending: false, message: '', update: null };
  sourceBatchStatus.set(store, status);
  const warning = element('span', { className: 'source-action-warning warning', role: 'status' });
  const updateWarning = () => {
    warning.hidden = !status.message;
    warning.textContent = status.message;
  };
  status.update = updateWarning;
  updateWarning();
  async function run(label, plan) {
    if (status.pending) return;
    status.pending = true;
    status.message = '';
    status.update?.();
    status.message = await applySourceBatch(store, label, plan.assignments) || fitWarning(plan);
    status.pending = false;
    status.update?.();
  }
  const sum = sumState(sources);
  const allFormats = select('All formats…', FORMATS, '', format => {
    allFormats.value = '';
    const current = store.state;
    run('All formats', planSourceFormat(current.document.sources, Number(format),
      current.host.inputChannels, current.limits.maxPoints, unavailableInputRanges(current.host)));
  }, { className: 'dd source-all-formats', disabled: !sources.length || available < 1,
    title: 'Set the format for all sources and renumber their inputs. Sources that do not fit stay unchanged.',
    placeholder: 'All formats…', 'data-focus-key': 'source-all-formats' });
  const layoutControl = mixerSegments('Source mixer layout', [
    ['rows', 'Rows', 'Show sources as compact mixer rows (UI view only).'],
    ['strips', 'Strips', 'Show sources as vertical channel strips (UI view only).']
  ], sourcesLayout => { if (sourcesLayout !== layout) store.command({ op: 'preferences.set', patch: { sourcesLayout } }); },
    'sources-layout', { activeClass: true, className: 'source-layout-switch' });
  layoutControl.sync(layout);
  const outputsHidden = store.view.sourcesOutputsHidden === true;
  const outputsHint = 'Show or hide the OUT 1–4 bus meters. Source routing (Out) stays active.';
  const outputsToggle = button('Outputs', () => store.setView({ sourcesOutputsHidden: !outputsHidden }, false), {
    className: `source-outputs-toggle${outputsHidden ? '' : ' active'}`, 'aria-pressed': String(!outputsHidden), 'data-focus-key': 'source-outputs-toggle',
    title: outputsHint, 'aria-description': outputsHint });
  const mode = button(METER_MODES[getMeterMode()].label, e => {
    const next = getMeterMode() === 'peak' ? 'smooth' : 'peak';
    setMeterMode(next);
    e.currentTarget.textContent = METER_MODES[next].label;
  }, { className: 'meter-mode', 'aria-label': 'Source meter mode', 'data-focus-key': 'source-meter-mode',
    title: 'Source meter ballistics: Peak (instant attack, fast fall) / Smooth (slow). Click to switch.' });
  const group = (cls, ...content) => element('div', { className: `source-action-group ${cls}` }, content);
  const budgetText = usage.overlap ? 'Source input routes overlap.' : 'Some source inputs exceed the host channel count.';
  root.append(element('div', { className: 'source-actions' }, [
    group('source-group-add',
      button('+ Source', () => store.command({ op: 'source.add' }), { disabled: sources.length >= state.limits.maxSources, 'data-focus-key': 'source-add' }),
      button('− Source', () => {
        const index = store.view.selection.find(r => r.kind === 'source')?.index ?? 0;
        if (window.confirm('Remove this source? Later source slots and index-based host automation shift down.')) store.command({ op: 'source.remove', index });
      }, { disabled: sources.length <= 1, 'data-focus-key': 'source-remove' })),
    group('source-group-batch',
      button('Auto-number', () => {
        const current = store.state;
        run('Auto-number channels', autoNumberSources(current.document.sources, current.host.inputChannels, unavailableInputRanges(current.host)));
      }, { 'aria-label': 'Auto-number channels', 'data-focus-key': 'source-auto-number' }),
      allFormats,
      button('Sum all', () => {
        const current = store.state.document.sources;
        const enable = sumState(current) !== 'on';
        run(enable ? 'Sum all on' : 'Sum all off', { assignments: planSourceSum(current, enable) });
      }, { className: 'source-sum-all', disabled: sum === 'none', 'aria-label': 'Sum for all sources',
        'aria-pressed': sum === 'mixed' ? 'mixed' : String(sum === 'on'), 'data-focus-key': 'source-sum-all',
        title: 'Turn Sum on or off for all sources with multiple input channels.',
        'aria-description': 'Turn Sum on or off for all sources with multiple input channels.' })),
    group('source-group-keep',
      check('Keep I/O', flags.keepRouting, keepRouting => store.flags({ keepRouting }), {
        'data-focus-key': 'source-keep-io', title: 'Full presets preserve local Sources / Output; room, poses and mix import by index.',
        'aria-description': 'Full presets preserve local Sources and Output; room, poses and mix import by index.' })),
    layoutControl.node,
    outputsToggle,
    element('div', { className: 'source-actions-break', 'aria-hidden': 'true' }),
    group('source-group-dry', dryModeControl(ctx)),
    element('span', { className: `source-budget${usage.overlap || usage.inputs > state.host.inputChannels ? ' warning' : ''}`,
      title: usage.overlap || usage.inputs > state.host.inputChannels ? budgetText : 'Sources, inputs and points used',
      'aria-description': usage.overlap || usage.inputs > state.host.inputChannels ? budgetText : '',
      text: `${sources.length}/${state.limits.maxSources} src · ${usage.inputs}/${state.host.inputChannels} inputs · ${usage.points}/${state.limits.maxPoints} pts` })
  ]), warning, positionedDryWarningNode(store, 'warning sources-dry-warning'));
  const overlap = 'Multiple sources read the same input channels.';
  if (usage.overlap) root.append(element('small', { className: 'warning source-overlap', role: 'status',
    text: 'Source routes overlap.', title: overlap, 'aria-description': overlap }));
  const hostWarning = 'With eight or more sources and several active outputs, wide layouts or third-order AmbiX may increase CPU load.';
  for (const text of state.host.stemWarnings ?? []) root.append(element('small', { className: 'warning source-host-warning',
    text, title: hostWarning, 'aria-description': hostWarning }));
  const list = element('div', { className: 'mix-list', role: 'rowgroup' });
  const order = sources.map((_, index) => ({ kind: 'source', index }));
  const meterSet = sourceMeters(store, sources.map(s => [s.firstIn, channels(s)]), strips);
  const gainDescriptor = state.parameters.descriptors.parameters.find(p => p.id === 's1g');
  const sourceNodes = sources.map((source, index) => {
    const config = patch => store.command({ op: 'source.setConfig', index, ...patch });
    const selected = store.view.selection.some(r => r.kind === 'source' && r.index === index);
    const hasCustomColor = isValidSourceColorHex(source.color);
    const stripColour = sourceStripColour(source, index);
    const swatchBtn = button('', e => {
      e.stopPropagation();
      openSourceColorPopover({
        anchor: e.currentTarget,
        source,
        index,
        onSelect: hex => config({ color: hex })
      });
    }, {
      className: 'strip-swatch',
      'aria-label': `Source ${index + 1} colour`,
      'data-focus-key': `source-color-${index}`,
      title: hasCustomColor ? `Source colour ${source.color} · click to change` : 'Source colour: Auto · click to pick',
      'data-color': hasCustomColor ? source.color.toLowerCase() : ''
    });
    const ref = order[index];
    const idCell = element('div', { className: 'c0 strip-id-cell' }, [
      swatchBtn,
      button(String(index + 1).padStart(2, '0'), e => {
        const { selection, selectionAnchor } = store.view;
        store.setView({
          selection: e.shiftKey ? rangeSelection(order, selectionAnchor?.kind === 'source' ? selectionAnchor : ref, ref)
            : modKey(e) ? toggleSelection(selection, ref) : [ref],
          ...(!e.shiftKey ? { selectionAnchor: ref } : {})
        });
      }, { className: 'strip-id', 'aria-label': `Select source ${index + 1}`, 'aria-pressed': String(selected), 'data-focus-key': `source-select-${index}` })
    ]);
    const input = sourceInputRouting(state.host, source);
    const inputTitle = input.warning ? `${input.label} · ${input.warning}` : input.label;
    const inputLabel = element('span', { className: `source-input-label${input.warning ? ' warning' : ''}`,
      title: inputTitle, 'aria-label': inputTitle }, [input.range, input.warning ? element('span', { text: ' ⚠', 'aria-hidden': 'true' }) : null]);
    const name = element('input', { type: 'text', className: 'strip-name', value: source.name, title: source.name, 'aria-label': `Source ${index + 1} name`, maxLength: state.limits.maxNameLength, 'data-focus-key': `source-table-${index}`, onchange: e => config({ name: e.target.value }) });
    const gain = element('div', { className: 'strip-gain' }, param(`s${index + 1}g`, { label: 'Gain', vertical: strips, focusKey: `source-gain-${index}`, description: SOURCES_OUTPUT_HINT }));
    const meter = meterSet.nodes[index];
    const mute = parameterSwitch(ctx, `s${index + 1}mute`, 'M', 'mute', `Source ${index + 1} mute`);
    const solo = parameterSwitch(ctx, `s${index + 1}solo`, 'S', 'solo', `Source ${index + 1} solo`);
    mute.dataset.focusKey = `source-mute-${index}`;
    solo.dataset.focusKey = `source-solo-${index}`;
    const sumButton = button('Σ', () => {
      const current = store.state.document.sources[index];
      if (current && canSum(current)) config({ sum: !current.sum });
    }, { className: 'c8 strip-sum', disabled: !canSum(source), title: canSum(source) ? sumTitle : singleChannelSumTitle,
      'aria-label': `Source ${index + 1} Sum`, 'aria-pressed': String(source.sum), 'data-focus-key': `source-sum-${index}` });
    const out = sourceOut(state.host, source, index, stem => {
      if (status.pending) return;
      const current = store.state.document.sources;
      const selection = store.view.selection.filter(ref => ref.kind === 'source' && current[ref.index]);
      if (selection.length < 2 || !selection.some(ref => ref.index === index)) {
        if (current[index]?.stem !== stem) config({ stem });
        return;
      }
      const assignments = selection.filter(ref => (current[ref.index].stem ?? 0) !== stem)
        .map(({ index }) => ({ index, stem }));
      run('Assign source outputs', { assignments });
    });
    const appearance = `${selected ? ' selected' : ''}${hasCustomColor ? ' has-custom-color' : ''}`;
    const style = `--strip:${stripColour}`;
    if (strips) {
      return element('div', { className: `source-strip${appearance}`, role: 'group', 'aria-label': `Source ${index + 1}: ${source.name}`, style }, [
        element('div', { className: 'source-strip-name' }, [idCell, name]),
        inputLabel,
        element('div', { className: 'source-strip-fader' }, [gain, mixerScale(true, gainDescriptor), meter]),
        element('div', { className: 'source-strip-switches' }, [mute, solo, sumButton]),
        out
      ]);
    }
    const firstInput = numericField(`Source ${index + 1} first input`, source.firstIn + 1, 1,
      state.limits.maxInputs, 1, n => config({ firstIn: n - 1 }));
    firstInput.title = inputTitle;
    firstInput.classList.toggle('warning', !!input.warning);
    return element('div', { className: `mix-row${appearance}`, role: 'row', style }, [
      idCell,
      element('div', { className: 'source-row-name' }, [name, inputLabel]),
      select(`Source ${index + 1} format`, FORMATS, source.format, n => config({ format: Number(n) }), { className: 'dd c2', 'data-focus-key': `source-format-${index}` }),
      firstInput,
      element('span', { className: 'c4 strip-ch', text: `${channels(source)}`, title: input.label }),
      element('div', { className: 'c5 mix-level' }, [gain, meter]),
      mute, solo, sumButton, out
    ]);
  });
  root.dispose = () => {
    meterSet.dispose();
    if (status.update === updateWarning) status.update = null;
  };
  function syncGates() {
    sourceNodes.forEach((node, index) => {
      const gated = sourceIsGated(store.state.parameters.values, sources.length, index);
      node.classList.toggle('source-gated', gated);
      node.setAttribute('aria-description', gated ? 'Muted by Mute or Solo.' : '');
    });
  }
  syncGates();
  const offGates = store.subscribe(({ reason }) => {
    if (['parameters', 'snapshot', 'patch'].includes(reason)) syncGates();
  });
  const dispose = root.dispose;
  root.dispose = () => { dispose(); offGates(); };
  if (strips) {
    const rail = element('div', { className: 'source-strips-scroll scroll', tabIndex: 0, role: 'group', 'aria-label': 'Source channel strips', 'data-focus-key': 'source-strips-scroll' }, sourceNodes);
    root.append(element('div', { className: 'strip-mixer-head' }, [
      element('span', { text: 'Gain / Peak dBFS' }), mode
    ]), element('div', { className: 'strip-mixer' }, outputsHidden ? [rail] : [rail, stemMeters(store, true)]));
  } else {
    const columns = ['', 'Source', 'Format', 'In', 'Ch', 'Gain / Lvl', 'M', 'S', 'Σ', 'Out'];
    const head = element('div', { className: 'mix-row mix-head', role: 'row' }, columns.map((text, i) => {
      const hint = i === 8 ? sumTitle : [5, 6, 7].includes(i) ? SOURCES_OUTPUT_HINT : '';
      if (i === 5) {
        return element('div', { className: 'c5 mix-level-head', ...(hint ? { title: hint } : {}) }, [
          element('div', { className: 'mix-level-head-top' }, [element('span', { text }), mode]),
          mixerScale(false, gainDescriptor, 'Gain / Peak scale in dB / dBFS'),
          element('span', { className: 'mix-level-head-val', text: 'dB / Pk', title: 'Gain (dB) above; Peak hold (dBFS) and Clip reset below.' })
        ]);
      }
      return element('div', { className: `c${i}`, ...(hint ? { title: hint } : {}) }, text);
    }));
    list.append(...sourceNodes);
    root.append(element('div', { className: 'mixer', role: 'table', 'aria-label': 'Source mixer rows' }, [head, scrollArea(list, { className: 'mix-scroll' })]), ...(outputsHidden ? [] : [stemMeters(store)]));
  }
  return root;
}
function positionedDryWarningNode(store, className = 'warning mix-dry-warning') {
  const el = element('p', { className, role: 'status', 'aria-live': 'polite' });
  const sync = () => {
    const msg = positionedDryWarning(store.state);
    el.textContent = msg ? 'Dry pass-through uses numbered outputs.' : '';
    el.title = msg;
    el.setAttribute('aria-description', msg);
    el.hidden = !msg;
  };
  el.dispose = store.subscribe(({ reason }) => {
    if (['parameters', 'patch', 'snapshot', 'resync'].includes(reason)) sync();
  });
  sync();
  return el;
}
const pendingDry = new WeakSet();
function dryModeControl({ store, bridge }) {
  const isPositioned = () => Number(store.state.parameters.values.spatialDry ?? 1) >= 0.5;
  const control = mixerSegments('Dry', [
    ['positioned', 'Positioned', 'Direct sound follows source and listener positions.'],
    ['fold', 'Fold down', 'Mix each source into the output layout.'],
    ['pass', 'Pass-through', 'Copy inputs to the same-numbered outputs.']
  ], async mode => {
    if (!store.ready || pendingDry.has(store)) return;
    pendingDry.add(store);
    try {
      const positioned = mode === 'positioned';
      const fold = mode === 'fold';
      // Select the destination before disabling Positioned, avoiding an audible
      // step through the previously stored fallback.
      if (!positioned && fold !== !!store.state.document.output.dryFoldDown) {
        const reply = await store.command({ op: 'output.set', dryFoldDown: fold });
        if (reply?.kind !== 'ack') return;
      }
      if (isPositioned() !== positioned) {
        bridge.parameters.begin('spatialDry');
        try { bridge.parameters.change('spatialDry', Number(positioned)); }
        finally { bridge.parameters.end('spatialDry'); }
      }
    } finally { pendingDry.delete(store); }
  });
  const field = element('div', { className: 'dry-routing' }, [element('span', { text: 'Dry', 'aria-hidden': 'true' }), control.node]);
  const sync = () => control.sync(isPositioned() ? 'positioned' : store.state.document.output.dryFoldDown ? 'fold' : 'pass');
  field.dispose = store.subscribe(({ reason }) => {
    if (['parameters', 'patch', 'snapshot', 'resync'].includes(reason)) sync();
  });
  sync();
  return field;
}
export function mixPanel(ctx) {
  const { param, store } = ctx;
  const block = (title, cls, children) => element('div', { className: `mix-block ${cls}` }, [heading(title), element('div', { className: 'mix-block-body' }, children)]);
  // Scrolls vertically when the window is too low to show every control (small screens).
  return scrollArea(element('div', { className: 'mix-panel' }, [
    element('div', { className: 'mix-columns' }, [
      block('Early', 'mix-early', [param('early', { knob: true, label: 'Early level' }), param('diffusion', { knob: true, label: 'Early diffusion' })]),
      block('Tail & motion', 'mix-tail', [param('tail', { knob: true, label: 'Tail level' }), param('doppler', { knob: true, label: 'Doppler' })]),
      block('Output', 'mix-output', [
        element('div', { className: 'mix-output-knobs' }, [param('mix', { knob: true, label: 'Mix' }), makeupControls(ctx)]),
        dryModeControl(ctx), positionedDryWarningNode(store)
      ]),
      block('Duck', 'mix-duck', [
        element('div', { className: 'duck-head' }, [creativeButton(ctx, 'duck', 'Duck'), duckMeter(ctx)]),
        param('duck', { knob: true, label: 'Amount' }),
        param('duckRelease', { knob: true, label: 'Release' })
      ])
    ])
  ]), { className: 'mix-scroll-view' });
}
const CPU_MODE_HINT = 'Eco lowers CPU use by dropping the weakest early reflections (Eco 1: ≈15–20 % less CPU, Eco 2: slightly more); sound change is very small. Use on slower computers.';
export function outputPanel(ctx) {
  const { store } = ctx, state = store.state, tail = state.document.tail, o = outputParts(ctx);
  const ecoMode = ['full', 'eco1', 'eco2'].includes(state.document.editorFlags?.ecoMode) ? state.document.editorFlags.ecoMode : 'full';
  const colOutput = element('div', { className: 'stack' }, [heading('Output / microphones'), ...o.main]);
  const colTail = element('div', { className: 'stack' }, [heading('Tail · convolution'),
    row('Quality', select('Tail quality', [[12000, 'Preview · 12,000'], [48000, 'Mix · 48,000'], [192000, 'Render · 192,000'], ...([12000,48000,192000].includes(tail.baseRays)?[]:[[tail.baseRays,'Custom']])], tail.baseRays, n => store.command({ op: 'tail.setQuality', baseRays: Number(n) }))),
    row('CPU Mode', select('CPU Mode', [['full', 'Full'], ['eco1', 'Eco 1'], ['eco2', 'Eco 2']], ecoMode, ecoMode => store.command({ op: 'editor.setFlags', flags: { ecoMode } }), { id: 'cpu-mode', title: CPU_MODE_HINT, 'aria-description': CPU_MODE_HINT })),
    slider('Tail rays', tail.baseRays, 8000, 384000, 1, baseRays => store.command({ op: 'tail.setQuality', baseRays })),
    check('Adaptive', tail.adaptive, adaptive => store.command({ op: 'tail.setQuality', adaptive })),
    heading('Physics'), check('Edge diffraction', state.document.scene.diffraction, enabled => store.command({ op: 'room.setDiffraction', enabled })),
    ...[['lfRoomModes', 'LF room modes'], ['velvetTransition', 'Velvet transition']].map(([key, label]) => unavailable(state, key, label))]);
  const colArray = element('div', { className: 'stack' }, [heading('Array / host'), ...o.extra, state.capabilities.features['output.meters']?.available ? outputMeters(store) : unavailable(state, 'output.meters', 'Output meters')]);
  return scrollArea([positionedDryWarningNode(store, 'warning output-dry-warning'), colOutput, colTail, colArray], { className: 'output-panel' });
}
export function mainBottom(ctx) {
  const { store } = ctx, root = element('section', { className: `bottom panel bottom-${store.view.tab}` });
  root.append(tabs([['decay', 'Decay'], ['sources', 'Sources'], ['mix', 'Mix'], ['modulation', 'Modulation'], ['output', 'Settings']], store.view.tab, tab => store.setView({ tab })));
  const content = element('div', { className: 'bottom-content', role: 'tabpanel', 'aria-labelledby': `tab-${store.view.tab}` });
  content.append(({ decay: decayPanel, sources: sourcesPanel, mix: mixPanel, modulation: modulationPanel, output: outputPanel })[store.view.tab](ctx)); root.append(content); return root;
}

// Both actions use the same begin/change/end protocol as every host-bound control.
const rememberedDucks=new WeakMap();
function creativeButton({store,bridge},id,label){
  let remembered=rememberedDucks.get(store)??6;
  const root=button(label,()=>{
    const value=store.state.parameters.values[id];if(id==='duck'&&value>0){remembered=value;rememberedDucks.set(store,value);}
    bridge.parameters.begin(id);bridge.parameters.change(id,value>0?0:id==='duck'?remembered:1);bridge.parameters.end(id);
  },{'data-parameter-button':id,'aria-label':label});
  function update(){const v=store.state.parameters.values[id],locked=store.state.parameters.values.mode===0;
    root.disabled=locked;root.classList.toggle('locked',locked);root.classList.toggle('on',v>0&&!locked);root.setAttribute('aria-pressed',String(v>0&&!locked));
    root.title=locked?'Locked in Physical: switch to Creative; stored value is preserved':id==='duck'?'Attenuate wet while dry input is present. Amount / release in Mix.':'Hold the current tail; new input does not enter the held layer';
  }
  root.dispose=store.subscribe(update);update();return root;
}
function duckMeter({store}){
  const root=element('small',{className:'duck-meter','aria-label':'Duck gain reduction'});
  const update=()=>{root.textContent=`−${(store.state.parameters.effective.duckReductionDb??0).toFixed(1)} dB`;};
  root.dispose=store.subscribe(update);update();return root;
}
