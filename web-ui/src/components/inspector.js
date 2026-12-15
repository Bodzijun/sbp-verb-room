import { compilePath, pathId, pathGroupDriver, pathGroupMembers, MIN_WINDOW_GAP, isPointKey, clampPointTime, orientationMode, resolveFollowPath } from '../viewport/movement-path.js';
import { PATH_SHAPE_OPTIONS, PATH_SHAPE_META, defaultShapeParamsForObject, centreShapeOnListener, generatePathShapeForRoom, roomPolygonsForScene } from '../viewport/path-shapes.js';
import { LFO_SHAPES, normalizeLfo, computePathLfoSwing, normalizeWander, isDefaultWander } from './modulation-model.js';
import { txSlider, txNumericField, createTxGesture, tryCapture } from './tx-gesture.js';
import { orientationModeChange, lookTargetChange, lookAtPending } from './orientation-reset.js';
import { bakeSourceText, pathBakeView } from './path-bake.js';
import { directivityShape } from '../viewport/marker.js';
import { element, button, select, check, row, note, unavailable, accordionSection } from './dom.js';
import { linkButton, linkPicker, followedNote, followerPathControls, isFollower } from './path-link.js';
import { slider, numericField } from './slider.js';
import { sourceInputRouting, SOURCES_OUTPUT_HINT, FORMATS, LAYOUTS, MICS, channels, budget, surface, motionEnabled } from '../state/selectors.js';
import { bandEditor } from './band-editor.js';
import { materialPicker, materialCatalogue, MATERIAL_CLASSES } from './material-picker.js';
import { materialColour, surfaceRole } from '../viewport/colour.js';
import { wallSelectionSummary, computeRoomMetrics } from '../viewport/room-metrics.js';
import { viewportState } from '../viewport/effective-scene.js';
import { sceneAutomationRange, isDefaultAutomationRange, computeFitRange } from '../bridge/mock-model.js';
import {
  BAKE_PAUSED_REASON,
  BAKE_PAUSED_STATUS,
  OVERRIDE_TARGET_HINT,
  findStateKey,
  findSurfaceOverrideInKey,
  hasBakedTable,
  isSceneStatesBakePaused,
  materialDisplayName,
  resolveSurfaceOverrideTargets,
  sceneHasStateOverrides,
  sceneStateAxis,
  stateKeyColour
} from '../state/scene-states.js';
export const heading = text => element('h3', { text });
export function parameterToggle(ctx, id, label) {
  const { store, bridge } = ctx, value = store.state.parameters.values[id];
  const root = check(label, value >= 0.5, enabled => { bridge.parameters.begin(id); bridge.parameters.change(id, enabled ? 1 : 0); bridge.parameters.end(id); });
  const update = () => { root.setChecked(store.state.parameters.values[id] >= 0.5); root.title = store.state.parameters.texts?.[id] ?? label; };
  const off = store.subscribe(({reason}) => { if (['parameters','snapshot','patch'].includes(reason)) update(); }); update(); root.dispose = off; return root;
}
// DAW-style square M / S button bound to a host parameter.
export function parameterSwitch(ctx, id, label, kind, name) {
  const { store, bridge } = ctx, on = () => store.state.parameters.values[id] >= 0.5;
  const hint = /^s\d+(mute|solo)$/.test(id) ? SOURCES_OUTPUT_HINT : '';
  const root = element('button', { type: 'button', className: `ms ${kind}${on() ? ' on' : ''}`, 'aria-pressed': String(on()), 'aria-label': name, 'aria-description': hint, title: name, text: label, onclick: () => { const next = on() ? 0 : 1; bridge.parameters.begin(id); bridge.parameters.change(id, next); bridge.parameters.end(id); } });
  const update = () => { const v = on(); root.classList.toggle('on', v); root.setAttribute('aria-pressed', String(v)); root.title = `${name} · ${store.state.parameters.texts?.[id] ?? (v ? 'On' : 'Off')}${hint ? ` · ${hint}` : ''}`; };
  root.dispose = store.subscribe(({reason}) => { if (['parameters','snapshot','patch'].includes(reason)) update(); }); update();
  return root;
}
const group = (...children) => element('div', { className: 'stack' }, children);
// ── Output / listener -------------------------------------------------------
export function makeupControls(ctx) {
  return element('div', { className: 'inline makeup-controls' }, [
    ctx.param('makeup', { knob: true, label: 'Makeup' }),
    button('Auto', () => ctx.store.command({ op: 'output.autoMakeup' }), { title: 'Set Makeup from the last complete model; stop moving before pressing', 'aria-label': 'Auto makeup' })
  ]);
}
export function outputParts(ctx) {
  const { store } = ctx, state = store.state, o = state.document.output, command = patch => store.command({ op: 'output.set', ...patch });
  const effLayout = o.layout >= 0 ? o.layout : state.host.effectiveLayout;
  const ambiOrder = effLayout >= 9 && effLayout <= 11 ? effLayout - 8 : 0;  // AmbiX 1st..3rd order: fixed coincident capsules
  const isDecca = effLayout === 12, isSpacedAB = effLayout === 13, isHumanEars = o.micPattern === 7;
  const radiusReason = effLayout === 0 ? 'Mono: single point' : ambiOrder ? 'AmbiX: coincident'  : o.micPattern !== 7 && effLayout === 1 ? 'ORTF: fixed 17 cm' : o.micPattern !== 7 && effLayout === 2 ? 'XY: coincident pair' : '';
  const micControl = ambiOrder
    ? select('Microphone pattern', [[o.micPattern, ambiOrder === 1 ? 'Fixed by layout (W omni, Y/Z/X figure-8)' : 'Fixed by layout (spherical harmonics)']], o.micPattern, () => {}, { disabled: true, title: 'Fixed by layout for AmbiX (' + ['1st', '2nd', '3rd'][ambiOrder - 1] + ' order)' })
    : select('Microphone pattern', MICS, o.micPattern, n => command({ micPattern: Number(n) }), {
      title: 'Human ears models the microphone array; binaural rendering is unavailable.',
      'aria-description': 'Human ears models the microphone array; binaural rendering is unavailable.'
    });
  return {
    main: [row('Layout', select('Output layout', LAYOUTS.map((v, i) => [i - 1, v]), o.layout, n => command({ layout: Number(n) }))),
      ...(ambiOrder ? [
        row('Ambisonics normalization', select('Ambisonics normalization', ['SN3D', 'N3D', 'FuMa'], o.ambisonicsNormalization ?? 0,
          value => command({ ambisonicsNormalization: Number(value) }), { title: 'SN3D (AmbiX) and N3D use ACN channel order. N3D raises the higher orders. FuMa uses Furse-Malham channel order and MaxN weighting.' })),
        row('Ambisonics level', select('Ambisonics level', [[0, '0 dB'], [-3, '−3 dB'], [-6, '−6 dB']], o.ambisonicsLevelDb ?? 0,
          value => command({ ambisonicsLevelDb: Number(value) }), { title: 'Attenuates all Ambisonic channels equally after normalization. AmbiX uses SN3D at 0 dB.' }))
      ] : []),
      row('Microphones', micControl),
      check('Show microphone array to scale', !!store.view.showMic, value => store.setView({ showMic: value })),
      ...(isDecca ? [
        slider('L–R spacing', o.deccaSpacingM ?? 2.0, 0.5, 4.0, 0.05, deccaSpacingM => command({ deccaSpacingM }), 'm'),
        slider('Center forward', o.deccaCenterForwardM ?? 1.5, 0.0, 3.0, 0.05, deccaCenterForwardM => command({ deccaCenterForwardM }), 'm'),
        slider('Center trim', o.deccaCenterTrimDb ?? 0.0, -18, 6, 0.5, deccaCenterTrimDb => command({ deccaCenterTrimDb }), 'dB')
      ] : []),
      ...(isSpacedAB ? [
        slider('L–R spacing', o.abSpacingM ?? 1.0, 0.2, 3.0, 0.05, abSpacingM => command({ abSpacingM }), 'm')
      ] : []),
      ...(!(isDecca || (isSpacedAB && !isHumanEars))
        ? [slider('Radius', o.radiusM, 0, 1, 0.001, radiusM => command({ radiusM }), 'm', { locked: !!radiusReason, reason: radiusReason })]
        : []),
      ...(ambiOrder && o.ambisonicsNormalization === 2 && state.host.outputChannels < (ambiOrder + 1) ** 2
        ? [element('small', { className: 'warning', text: 'FuMa output is incomplete.',
          title: `FuMa needs ${(ambiOrder + 1) ** 2} host channels. Missing components are silent.`,
          'aria-description': `FuMa needs ${(ambiOrder + 1) ** 2} host channels. Missing components are silent.` })] : []),
      row('Rendered / host', `${state.host.renderedChannels} / ${state.host.outputChannels} ch`),
      row('Ring channels', `${Math.min(state.host.outputChannels, 16)} · follows host`)],
    extra: [element('div', { className: 'inline' }, [unavailable(state, 'binaural', 'Binaural')]),
      check('Keep processing during silence', !!state.document.editorFlags?.keepProcessing, keepProcessing => store.flags({ keepProcessing }), { title: KEEP_PROCESSING_HINT, 'aria-description': KEEP_PROCESSING_HINT })]
  };
}
const KEEP_PROCESSING_HINT = 'Position automation also works before the first sound. Uses more CPU. REAPER: or enable Compatibility settings > Ignore plug-in reported tail size.';
export function outputControls(ctx) { const p = outputParts(ctx); return element('div', { className: 'stack' }, [...p.main, ...p.extra]); }
const BUILTIN_DIRECTIVITIES = [
  { id: 'th_koeln_voice_sentence', name: 'Human Voice · Sentence (TH Köln)', category: 'Voice', license: 'CC BY 4.0', attribution: 'Pörschmann & Arend (2023), TH Köln, DOI 10.5281/zenodo.7834211', isModel: false },
  { id: 'th_koeln_voice_phonemes', name: 'Human Voice · Phonemes (TH Köln)', category: 'Voice', license: 'CC BY 4.0', attribution: 'Pörschmann & Arend (2021), TH Köln, DOI 10.5281/zenodo.4739183', isModel: false },
  { id: 'voice_mouth_sphere_model', name: 'Human Voice · Mouth on Sphere (model)', category: 'Voice (model)', license: 'First-principles model', attribution: 'Morse & Ingard (1968) §7.2 piston on rigid sphere (a=0.09 m, θ0=12°)', isModel: true },
  { id: 'brass_trumpet_bell_model', name: 'Trumpet · Bell (model)', category: 'Brass (model)', license: 'First-principles model', attribution: 'Morse & Ingard (1968) §7.2 piston on rigid sphere (a=0.062 m, θ0=45°)', isModel: true },
  { id: 'brass_trombone_bell_model', name: 'Trombone · Bell (model)', category: 'Brass (model)', license: 'First-principles model', attribution: 'Morse & Ingard (1968) §7.2 piston on rigid sphere (a=0.108 m, θ0=45°)', isModel: true },
  { id: 'brass_horn_bell_model', name: 'French Horn · Bell (model)', category: 'Brass (model)', license: 'First-principles model', attribution: 'Morse & Ingard (1968) §7.2 piston on rigid sphere (a=0.155 m, θ0=50°)', isModel: true },
  { id: 'brass_tuba_bell_model', name: 'Tuba · Bell (model)', category: 'Brass (model)', license: 'First-principles model', attribution: 'Morse & Ingard (1968) §7.2 piston on rigid sphere (a=0.220 m, θ0=50°)', isModel: true },
  { id: 'genelec_8030c', name: 'Genelec 8030C · Studio Monitor (Jade HS)', category: 'Loudspeaker', license: 'CC BY 4.0', attribution: 'Stärz, Budnik & Blau (2026), Jade HS Oldenburg, DOI 10.5281/zenodo.21486919', isModel: false }
];
function analyticPolarSlices(pattern) {
  const p = Math.max(0, Math.min(1, Number(pattern) || 0));
  const slice = Array.from({ length: 72 }, (_, k) => Math.abs((1 - p) + p * Math.cos(k * 2 * Math.PI / 72)));
  return [slice, slice, slice];
}
function polarPreview(slices, activeProfile) {
  const svgNS = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(svgNS, 'svg');
  svg.setAttribute('viewBox', '-40 -40 80 80');
  svg.setAttribute('class', 'polar-svg');
  svg.setAttribute('aria-label', 'Horizontal directivity polar plot (125 Hz, 1 kHz, 8 kHz)');
  for (const r of [12, 24, 34]) {
    const circle = document.createElementNS(svgNS, 'circle');
    circle.setAttribute('cx', '0'); circle.setAttribute('cy', '0'); circle.setAttribute('r', String(r));
    circle.setAttribute('class', 'polar-grid');
    svg.append(circle);
  }
  const axis = document.createElementNS(svgNS, 'line');
  axis.setAttribute('x1', '0'); axis.setAttribute('y1', '36'); axis.setAttribute('x2', '0'); axis.setAttribute('y2', '-36');
  axis.setAttribute('class', 'polar-axis');
  svg.append(axis);
  const colours = ['#d49b75', '#6bc4a6', '#a99bc8'];
  // Redrawn in place while the Directivity slider moves, so the shape follows the hand.
  const draw = current => {
  svg.querySelectorAll('polygon').forEach(p => p.remove());
  const maxVal = Math.max(1, ...current.flat().map(v => Number(v) || 0));
  const scale = 28 / maxVal;
  current.forEach((bandSlice, b) => {
    if (!Array.isArray(bandSlice) || !bandSlice.length) return;
    const pts = bandSlice.map((g, k) => {
      const phi = k * 2 * Math.PI / bandSlice.length;
      const r = Math.max(0, Math.min(36, (Number(g) || 0) * scale));
      const x = -Math.sin(phi) * r, y = -Math.cos(phi) * r;
      return `${x.toFixed(2)},${y.toFixed(2)}`;
    }).join(' ');
    const poly = document.createElementNS(svgNS, 'polygon');
    poly.setAttribute('points', pts);
    poly.setAttribute('stroke', colours[b] || '#6bc4a6');
    poly.setAttribute('fill', b === 1 ? 'rgba(107,196,166,0.10)' : 'none');
    poly.setAttribute('stroke-width', b === 1 ? '0.7' : '0.55');
    svg.append(poly);
  });
  };
  draw(slices);
  const legend = element('div', { className: 'polar-legend' }, [
    element('span', { className: 'polar-tag', text: activeProfile ? '3D SH · 0° ↑' : 'Analytic · 0° ↑' }),
    ...[['125 Hz', '#d49b75'], ['1 kHz', '#6bc4a6'], ['8 kHz', '#a99bc8']].map(([label, col]) =>
      element('span', { className: 'polar-band', style: `--polar-col:${col}`, text: label }))
  ]);
  const root = element('div', { className: 'polar-preview' }, [svg, legend]);
  root.redraw = draw;
  return root;
}
// ── Source ------------------------------------------------------------------
// Shown next to Pose while the automation range is still the ±200 m default: movement of a few metres is then
// <1 % of the normalized host parameter and looks flat on the DAW lane. Two-step click because refitting rescales
// existing host envelopes (same rule as Edit room → Scene → Automation range → Fit to scene).
export function fitRangeControl(ctx) {
  const { store } = ctx;
  if (!isDefaultAutomationRange(sceneAutomationRange(store.state.document.scene))) return null;
  const idle = 'Automation range is ±200 m, so movement of a few metres looks flat in the host. Fit it to the scene.';
  const armedTitle = 'Click again to fit. This rescales normalized host automation envelopes already drawn for this instance.';
  let armed = false, timer = 0;
  const disarm = () => {
    armed = false; clearTimeout(timer);
    btn.textContent = 'Fit range'; btn.title = idle; btn.setAttribute('aria-description', idle); btn.classList.remove('armed');
  };
  const btn = button('Fit range', () => {
    if (!armed) {
      armed = true;
      btn.textContent = 'Confirm fit'; btn.title = armedTitle; btn.setAttribute('aria-description', armedTitle); btn.classList.add('armed');
      timer = setTimeout(disarm, 5000);
      return;
    }
    armed = false; clearTimeout(timer);
    // Success re-renders without this button (range no longer default); a rejected command returns it to idle.
    Promise.resolve(store.command({ op: 'room.fitAutomationRange' })).then(reply => { if (reply?.kind !== 'ack') disarm(); }, disarm);
  }, { className: 'fit-range-btn', title: idle, 'aria-description': idle, 'data-fit-range': '1', 'data-focus-key': 'fit-range' });
  // In the plugin, host-keys.js blurs a mouse-clicked button in the click CAPTURE phase (so Space reaches the DAW), i.e.
  // before this button's own click handler. Disarming synchronously on that blur made the confirming click re-arm forever.
  // Decide after the click has been dispatched: only a real focus move (Tab away) while still armed disarms.
  btn.addEventListener('blur', () => {
    if (!armed) return;
    setTimeout(() => { if (armed && document.activeElement !== btn) disarm(); }, 0);
  });
  return element('div', { className: 'fit-range-row' }, [btn]);
}
export function sourceParts(ctx, index, opts = {}) {
  const { store, param } = ctx, state = store.state, source = state.document.sources[index];
  if (!source) return null;
  const collapsible = !!opts.collapsible;
  const p = store.state.document.paths?.[index];
  const pathHint = isFollower(p) ? (p.follow.target === 32 ? 'Following: Listener' : `Linked to ${state.document.sources?.[p.follow.target]?.name || `Source ${p.follow.target + 1}`}`) : (p?.points?.length ?? 0) >= 2 ? `Length ${compilePath(p).length.toFixed(2)} m · ${p.points.length} pts` : '';
  const config = patch => store.command({ op: 'source.setConfig', index, ...patch }), prefix = `s${index + 1}`;
  const name = element('input', { type: 'text', value: source.name, maxLength: state.limits.maxNameLength, 'aria-label': 'Source name', 'data-focus-key': 'source-name', onchange: e => config({ name: e.target.value }) });
  const ms = element('div', { className: 'ms-row', title: 'Mute beats Solo' }, [parameterSwitch(ctx, `${prefix}mute`, 'M', 'mute', `Source ${index + 1} mute`), parameterSwitch(ctx, `${prefix}solo`, 'S', 'solo', `Source ${index + 1} solo`)]);
  const points = [];
  if (source.freePoints && !source.sum) {
    for (let channel = 0; channel < channels(source); channel++) {
      if ([5, 6].includes(source.format) && channel === 3) { points.push(note(`Channel ${channel + 1} · LFE, no spatial point`)); continue; }
      const offsets = source.offsetsM[channel] || [0, 0, 0]; points.push(heading(`Point ${channel + 1} · local`));
      ['X', 'Y', 'Z'].forEach((axis, i) => points.push(slider(`Point ${channel + 1} ${axis}`, offsets[i], -100, 100, 0.001, n => { const offsetM = offsets.slice(); offsetM[i] = n; store.command({ op: 'source.setPointOffset', index, channel, offsetM }); }, 'm')));
    }
  }
  const catalogProfiles = store.telemetry['catalogs.list']?.directivityProfiles || BUILTIN_DIRECTIVITIES;
  const instId = source.instrument || 'none';
  const instAmount = source.instrumentAmount ?? 1;
  const aimAz = source.aimAzDeg ?? 0, aimEl = source.aimElDeg ?? 0, aimRoll = source.aimRollDeg ?? 0;
  const instOptions = [
    ['none', 'None (analytic)'],
    ...catalogProfiles.map(p => [p.id, p.name]),
    ...(instId === 'custom' || source.customDirectivityName ? [['custom', `Custom · ${source.customDirectivityName || 'user .verbdir'}`]] : []),
    ['__load_file__', 'Load .verbdir file…']
  ];
  const instSelect = select('Instrument directivity', instOptions, instId, chosen => {
    if (chosen === '__load_file__') {
      instSelect.value = instId;
      store.command({ op: 'source.loadDirectivityFile', index });
    } else {
      store.command({ op: 'source.setDirectivity', index, instrument: chosen, amount: instAmount });
    }
  }, { reselect: true });
  const selectedProfile = catalogProfiles.find(p => p.id === instId);
  if (selectedProfile) instSelect.title = `${selectedProfile.name} · ${selectedProfile.license} · ${selectedProfile.attribution}`;
  const instRow = row('Instrument', instSelect);
  const directivityControls = [instRow];
  let analyticPreview = null, resetAimBtn = null;
  if (instId === 'none') {
    const directivity = slider('Directivity', source.pattern, 0, 1, .001, pattern => { analyticPreview?.redraw(analyticPolarSlices(pattern)); store.command({ op: 'source.setPattern', index, pattern }); }, '', { live: true });
    directivity.title = '0 omni · 0.5 cardioid · 1 figure-8; direction set with right-drag';
    const shape = directivityShape(source.pattern);
    if (shape) directivity.querySelector(':scope > span').append(element('small', { className: 'directivity-shape', text: ` · ${shape}` }));
    directivityControls.push(directivity);
  } else {
    const amountSlider = slider('Profile amount', Math.round(instAmount * 100), 0, 100, 1, pct => store.command({ op: 'source.setDirectivity', index, instrument: instId, amount: pct / 100 }), '%', { live: true });
    amountSlider.title = '0% omnidirectional · 100% full 3D spherical-harmonic directivity profile';
    directivityControls.push(amountSlider);
    const sendAim = patch => store.command({ op: 'source.setDirectivity', index, ...patch });
    directivityControls.push(
      slider('Aim azimuth', aimAz, -180, 180, 1, aimAzDeg => sendAim({ aimAzDeg }), '°', { live: true }),
      slider('Aim elevation', aimEl, -90, 90, 1, aimElDeg => sendAim({ aimElDeg }), '°', { live: true }),
      slider('Aim roll', aimRoll, -180, 180, 1, aimRollDeg => sendAim({ aimRollDeg }), '°', { live: true })
    );
    const flipBtn = button('Flip front/back', () => {
      const cur = store.state.document.sources[index]?.aimAzDeg ?? 0;
      let next = ((cur + 180) % 360 + 360) % 360;
      if (next > 180) next -= 360;
      sendAim({ aimAzDeg: next });
    }, { title: 'Rotate profile 180° around vertical axis (flip front/back)' });
    resetAimBtn = button('Reset', () => sendAim({ aimAzDeg: 0, aimElDeg: 0, aimRollDeg: 0 }), {
      disabled: aimAz === 0 && aimEl === 0 && aimRoll === 0,
      title: 'Reset profile aim offsets to 0°'
    });
    directivityControls.push(element('div', { className: 'inline directivity-aim-actions' }, [flipBtn, resetAimBtn]));
  }
  const activeSlices = instId !== 'none' && Array.isArray(source.polarSlices) && source.polarSlices.length === 3
    ? source.polarSlices
    : instId !== 'none' && Array.isArray(selectedProfile?.polarSlices) && selectedProfile.polarSlices.length === 3
      ? selectedProfile.polarSlices.map(band => band.map(g => (1 - instAmount) + instAmount * g))
      : analyticPolarSlices(source.pattern);
  const preview = polarPreview(activeSlices, instId !== 'none');
  if (instId === 'none') analyticPreview = preview;
  else {
    preview.dispose = store.subscribe(({ reason }) => {
      if (reason !== 'snapshot' && reason !== 'patch') return;
      const nextSrc = store.state.document.sources[index];
      if (!nextSrc || (nextSrc.instrument || 'none') === 'none') return;
      if (Array.isArray(nextSrc.polarSlices) && nextSrc.polarSlices.length === 3) preview.redraw(nextSrc.polarSlices);
      if (resetAimBtn) {
        const az = nextSrc.aimAzDeg ?? 0, el = nextSrc.aimElDeg ?? 0, roll = nextSrc.aimRollDeg ?? 0;
        resetAimBtn.disabled = az === 0 && el === 0 && roll === 0;
      }
    });
  }
  directivityControls.push(preview);
  if (selectedProfile) {
    const attribution = `${selectedProfile.license} · ${selectedProfile.attribution}`;
    preview.title = attribution;
    preview.setAttribute('aria-description', attribution);
    preview.tabIndex = 0;
  }
  if (source.directivityWarning) {
    directivityControls.push(element('p', { className: 'note warning directivity-warning', text: source.directivityWarning }));
  }
  const pose = [param(`${prefix}x`, { label: 'X' }), param(`${prefix}y`, { label: 'Y' }), param(`${prefix}z`, { label: 'Z' }), param(`${prefix}az`, azimuthControlLabel(store, index, 'Azimuth'))]
  const fitRange = fitRangeControl(ctx);
  if (fitRange) pose.push(fitRange);
  const orientation = orientationControls(ctx, index);
  const path = pathControls(ctx, index, { collapsible });
  const input = sourceInputRouting(state.host, source);
  const routingOnly = [element('div', { className: 'check-pair' }, [check('Sum', source.sum, sum => config({ sum }), { title: 'Sum channels to one point' }), check('Free pts', source.freePoints, freePoints => config({ freePoints }), { disabled: source.sum, title: 'Free channel points' })]),
    slider('Spread', source.spreadM, 0, 20, 0.001, spreadM => store.command({ op: 'source.setSpread', index, spreadM }), 'm')];
  return {
    source,
    identity: [row('Name', name), row('Format', select('Source format', FORMATS, source.format, n => config({ format: Number(n) }))),
      slider('First input', source.firstIn + 1, 1, state.limits.maxInputs, 1, n => config({ firstIn: n - 1 })),
      row('Input bus', input.label),
      ...(input.warning && (store.view.page === 'edit' || store.view.tab !== 'sources') ? [element('p', { className: 'warning', text: 'Input bus is off in the host.', title: input.warning, 'aria-description': input.warning })] : []),
      source.format === 7 ? slider('Channels', source.channels, 2, state.limits.maxSourceChannels, 1, n => config({ channels: n })) : row('Channels', String(channels(source)))],
    routingOnly,
    directivity: directivityControls,
    directivityHint: instId === 'none' ? 'Analytic' : (selectedProfile?.name || 'Custom'),
    routing: [...routingOnly, ...directivityControls],
    pose,
    orientation,
    path,
    pathHint,
    position: [...pose, ...orientation, ...path],
    level: [
      element('div', { className: 'gain-ms-row' }, [param(`${prefix}g`, { label: 'Gain', description: SOURCES_OUTPUT_HINT }), ms])
    ],
    points, ms
  };
}
export function listenerParts(ctx, opts = {}) {
  const { param } = ctx, collapsible = !!opts.collapsible;
  const p = ctx.store.state.document.paths?.[32];
  const pathHint = (p?.points?.length ?? 0) >= 2 ? `Length ${compilePath(p).length.toFixed(2)} m · ${p.points.length} pts` : '';
  const pose = ['lx', 'ly', 'lz', 'laz'].map((id, i) => param(id, i === 3 ? azimuthControlLabel(ctx.store, 32, 'Yaw') : { label: ['X', 'Y', 'Z', 'Yaw'][i] }));
  const fitRange = fitRangeControl(ctx);
  if (fitRange) pose.push(fitRange);
  const orientation = orientationControls(ctx, 32);
  const path = pathControls(ctx, 32, { collapsible });
  return { pose, orientation, path, pathHint, position: [...pose, ...orientation, ...path], output: outputParts(ctx) };
}
// ── Scene / room -----------------------------------------------------------
export function scenePartsRoom(ctx) {
  const { store } = ctx, s = store.state.document.scene;
  const materials = materialCatalogue(store).map(m => [m.name, materialDisplayName(m.name)]);
  const apply = (kind, preset) => store.command({ op: 'surface.applyPreset', refs: [{ kind, index: 0 }], preset });
  const factorRow = slider('Scale factor', 1, .05, 20, .01, () => {}, '×'), factor = factorRow.querySelector('.readout'), include = check('Also move sources, listener and height', false, () => {});
  factor.setAttribute('aria-label', 'Scale factor');
  factorRow.querySelector('.track').setAttribute('aria-label', 'Scale factor slider');
  const setSeed = seed => store.command({ op: 'room.setClutter', seed });
  const seedRow = slider('Seed', s.clutter.seed, 1, 9999, 1, setSeed);
  seedRow.classList.add('clutter-seed');
  seedRow.querySelector('.numeric').append(button('Randomize', () => {
    const current = store.state.document.scene.clutter.seed;
    const pick = 1 + Math.floor(Math.random() * 9998);
    setSeed(pick < current ? pick : pick + 1);
  }, { 'aria-label': 'Randomize clutter seed' }));
  const ar = sceneAutomationRange(s), isDefRange = isDefaultAutomationRange(ar);
  const autoRangeDraft = { xM: [...ar.xM], yM: [...ar.yM], zM: [...ar.zM] };
  const countOutsideRange = box => {
    const vals = store.state.parameters.values;
    let outside = 0;
    const checkPos = (px, py, pz) => {
      if (px < box.xM[0] - 1e-5 || px > box.xM[1] + 1e-5 || py < box.yM[0] - 1e-5 || py > box.yM[1] + 1e-5 || pz < box.zM[0] - 1e-5 || pz > box.zM[1] + 1e-5) outside++;
    };
    const count = (store.state.document.sources || []).length;
    for (let i = 0; i < count; i++) checkPos(vals[`s${i + 1}x`] ?? 0, vals[`s${i + 1}y`] ?? 0, vals[`s${i + 1}z`] ?? 1.5);
    checkPos(vals.lx ?? 0, vals.ly ?? 0, vals.lz ?? 1.5);
    return outside;
  };
  const clampNote = element('small', { className: 'note auto-range-clamp', hidden: true });
  const confirmMsg = element('small', { className: 'note' });
  const confirmBox = element('div', { className: 'auto-range-confirm stack', hidden: true });
  const confirmActions = element('div', { className: 'auto-range-actions' }, [
    button('Confirm fit', () => { confirmBox.hidden = true; store.command({ op: 'room.fitAutomationRange' }); }, { className: 'primary' }),
    button('Cancel', () => { confirmBox.hidden = true; })
  ]);
  confirmBox.append(confirmMsg, confirmActions);
  const fitBtn = button('Fit to scene', () => {
    if (isDefRange) {
      const fitted = computeFitRange(store.state);
      const nOut = countOutsideRange(fitted);
      confirmMsg.textContent = `Changing from ±200 m rescales normalized DAW automation envelopes for this instance.${nOut > 0 ? ` ${nOut} object(s) outside the new range will be clamped.` : ''}`;
      confirmBox.hidden = false;
    } else {
      store.command({ op: 'room.fitAutomationRange' });
    }
  });
  const resetRangeBtn = button('Reset (±200 m)', () => {
    confirmBox.hidden = true;
    store.command({ op: 'room.setAutomationRange', reset: true });
  }, { disabled: isDefRange });
  const rangeInputs = {};
  const previewDraftBox = () => {
    const parseInput = key => Number(rangeInputs[key].value);
    const x0 = parseInput('xMin'), x1 = parseInput('xMax'), y0 = parseInput('yMin'), y1 = parseInput('yMax'), z0 = parseInput('zMin'), z1 = parseInput('zMax');
    if (![x0, x1, y0, y1, z0, z1].every(Number.isFinite)) { clampNote.hidden = true; return; }
    if (x0 < -200 || x1 > 200 || x1 - x0 < 1 || y0 < -200 || y1 > 200 || y1 - y0 < 1 || z0 < 0 || z1 > 30 || z1 - z0 < 0.5) {
      clampNote.textContent = 'Minimum span is 1.0 m for X/Y and 0.5 m for Z within global bounds.';
      clampNote.hidden = false;
      return;
    }
    const nOut = countOutsideRange({ xM: [x0, x1], yM: [y0, y1], zM: [z0, z1] });
    if (nOut > 0) {
      clampNote.textContent = `${nOut} object(s) outside the new range will be clamped.`;
      clampNote.hidden = false;
    } else {
      clampNote.textContent = '';
      clampNote.hidden = true;
    }
  };
  const makeBoundField = (key, label, val, gLo, gHi, minSpan, axisKey, endIdx) => {
    const field = numericField(label, val, gLo, gHi, 0.5, v => {
      const next = { ...autoRangeDraft, [axisKey]: [...autoRangeDraft[axisKey]] };
      next[axisKey][endIdx] = v;
      if (next[axisKey][1] - next[axisKey][0] < minSpan - 1e-9) {
        field.setCustomValidity(`Min span ${minSpan} m`);
        field.reportValidity();
        field.value = String(Number(ar[axisKey][endIdx].toFixed(3)));
        return;
      }
      field.setCustomValidity('');
      autoRangeDraft[axisKey] = next[axisKey];
      confirmBox.hidden = true;
      store.command({ op: 'room.setAutomationRange', xM: next.xM, yM: next.yM, zM: next.zM });
    });
    field.addEventListener('input', previewDraftBox);
    rangeInputs[key] = field;
    return field;
  };
  const axisRow = (axisLabel, axisKey, minKey, maxKey, gLo, gHi, minSpan) => element('div', { className: 'auto-range-axis' }, [
    element('span', { className: 'auto-range-label', text: axisLabel }),
    makeBoundField(minKey, `Automation ${axisLabel[0]} min, m`, ar[axisKey][0], gLo, gHi, minSpan, axisKey, 0),
    makeBoundField(maxKey, `Automation ${axisLabel[0]} max, m`, ar[axisKey][1], gLo, gHi, minSpan, axisKey, 1)
  ]);

  const clutterMat = s.clutter.material || 'Furniture_clutter';
  const clutterMats = [['Furniture_clutter', 'Furniture clutter (default)']];
  const seenClutterMats = new Set(['Furniture_clutter']);
  if (!seenClutterMats.has('Tree_bark')) { clutterMats.push(['Tree_bark', 'Tree bark']); seenClutterMats.add('Tree_bark'); }
  for (const [key, label] of materials) {
    if (!seenClutterMats.has(key)) { clutterMats.push([key, label]); seenClutterMats.add(key); }
  }
  if (!seenClutterMats.has(clutterMat)) clutterMats.push([clutterMat, materialDisplayName(clutterMat)]);

  return {
    room: [slider('Ceiling height', s.heightM, 1, 30, 0.001, heightM => store.command({ op: 'room.setHeight', heightM }), 'm'),
      row('Floor', select('Floor material', materials, s.materials[s.floorMaterial]?.name, n => apply('floor', n))),
      row('Ceiling extent', select('Ceiling extent', [['walls','Within walls'],['infinite','Everywhere']], s.ceilingExtent ?? 'walls', ceilingExtent => store.command({op:'room.setHeight',ceilingExtent}))),
      row('Ceiling', select('Ceiling material', materials, s.materials[s.ceilingMaterial]?.name, n => apply('ceiling', n))),
      check('Open sky (no ceiling)', s.ceilingMaterial === null, open => store.command({ op: 'room.setOpening', ref: { kind: 'ceiling', index: 0 }, open })),
      check('Edge diffraction', s.diffraction, enabled => store.command({ op: 'room.setDiffraction', enabled }))],
    air: [slider('Temperature', s.tempC, -20, 45, 0.1, tempC => store.command({ op: 'room.setAir', tempC }), '°C'), slider('Humidity', s.humidityPct, 5, 100, 0.1, humidityPct => store.command({ op: 'room.setAir', humidityPct }), '%')],
    clutter: [
      row('Material', select('Clutter material', clutterMats, clutterMat, material => store.command({ op: 'room.setClutter', material }))),
      ...[['Count', 'count', 0, store.state.limits?.maxClutterUi ?? 100, 1], ['Min length', 'minLenM', 0.1, 3, 0.1], ['Max length', 'maxLenM', 0.2, 5, 0.1], ['Min height', 'minHeightM', 0.1, 20, 0.1], ['Max height', 'maxHeightM', 0.2, 25, 0.1], ['Min TL', 'tlMinDb', 0, 30, 0.1], ['Max TL', 'tlMaxDb', 0, 40, 0.1]]
      .map(([label, key, min, max, step]) => slider(label, s.clutter[key], min, max, step, n => store.command({ op: 'room.setClutter', [key]: n }), key.endsWith('M') ? 'm' : key.endsWith('Db') ? 'dB' : '')), seedRow, slider('Source clearance', s.clutter.minDistM, 0, 10, .01, minDistM => store.command({op:'room.setClutter',minDistM}), 'm')],
    roughness: [slider('Roughness', s.roughness, 0, 1, 0.001, roughness => store.command({ op: 'room.setRoughness', roughness }))],
    autoRangeHint: isDefRange ? '±200 m default' : `X ${Number(ar.xM[0].toFixed(1))}..${Number(ar.xM[1].toFixed(1))} m`,
    automationRange: [
      element('small', { className: 'note auto-range-note', text: 'Position automation bounds for s1x..s32z and lx..lz. Changing range rescales normalized DAW envelopes.' }),
      element('div', { className: 'auto-range-actions' }, [fitBtn, resetRangeBtn]),
      confirmBox,
      element('div', { className: 'auto-range-head' }, [element('span'), element('small', { text: 'Min, m' }), element('small', { text: 'Max, m' })]),
      axisRow('X, m', 'xM', 'xMin', 'xMax', -200, 200, 1),
      axisRow('Y, m', 'yM', 'yMin', 'yMax', -200, 200, 1),
      axisRow('Z, m', 'zM', 'zMin', 'zMax', 0, 30, 0.5),
      clampNote
    ],
    scale: [note('Scale geometry once; this is not an automated Size parameter.'), factorRow, include, button('Apply scale', () => {
      const n = Number(factor.value); if (Number.isFinite(n) && n >= 0.05 && n <= 20) store.command({ op: 'room.scale', factor: n, includeObjects: include.checked });
      else { factor.setCustomValidity('Enter 0.05…20'); factor.reportValidity(); }
    })]
  };
}
// ── Surface ------------------------------------------------------------------
export function surfaceParts(ctx, refs) {
  const { store } = ctx, state = store.state, s = state.document.scene, ref = refs[0], obj = surface(s, ref);
  if (!obj) return null;
  const mat = s.materials[obj.material], cleanRefs = refs.map(({ kind, index }) => ({ kind, index })), command = (op, patch) => store.command({ op, refs: cleanRefs, ...patch });
  const out = { ref, obj, mat, dimensions: [], surface: [], material: [], scatter: [], heights: [] };
  const wallSummary = wallSelectionSummary(s, refs);
  if (wallSummary) {
    out.dimensions.push(
      row(wallSummary.lengthLabel, element('span', { className: 'wall-length-readout', 'data-wall-length': wallSummary.lengthM.toFixed(4), 'data-wall-count': String(wallSummary.count), text: wallSummary.lengthText })),
      row('Height', element('span', { className: 'wall-height-readout', 'data-wall-height': wallSummary.heightSpanM.toFixed(4), text: wallSummary.heightText }))
    );
  }

  out.surface.push(
    row('Name', element('input', { type: 'text', value: obj.editor.name, maxLength: 128, 'aria-label': 'Surface name', 'data-focus-key': 'surface-name', onchange: e => command('surface.setMetadata', { name: e.target.value }) })),
    element('div', { className: 'inline' }, [check('Hidden', obj.editor.hidden, hidden => command('surface.setMetadata', { hidden })), check('Locked', obj.editor.locked, locked => command('surface.setMetadata', { locked }))]),
    row('Material class', mat ? `${MATERIAL_CLASSES[mat.classId]} · read only` : 'Opening'));
  if (mat) {
    const stateAxis = store.view.page === 'edit' ? sceneStateAxis(s) : null;
    const editKeyIndex = stateAxis && store.view.stateKeyEdit ? store.view.stateKeyEdit : null;
    const editKey = editKeyIndex ? findStateKey(stateAxis, editKeyIndex) : null;
    if (editKey) {
      const targets = resolveSurfaceOverrideTargets(s, refs);
      const ov = findSurfaceOverrideInKey(s, ref, editKey);
      const baseLabel = materialDisplayName(mat.name);
      const ovLabel = ov?.material ? materialDisplayName(ov.material.name) : null;
      const keyCol = stateKeyColour(editKey.index);
      const scopeDesc = targets.length === 1
        ? (targets[0].scope === 'group'
          ? `Target: Group "${targets[0].label}"`
          : `Target: Material "${targets[0].label}"`)
        : `Targets: ${targets.map(t => t.scope === 'group' ? `Group "${t.label}"` : `Material "${t.label}"`).slice(0, 2).join(', ')}${targets.length > 2 ? ` +${targets.length - 2}` : ''}`;
      out.materialHint = ovLabel ? `${editKey.name}: ${ovLabel}` : `${baseLabel} (inherited)`;

      const applyOverrideTargets = async preset => {
        if (!targets.length) return;
        if (targets.length === 1) {
          await store.command({ op: 'sceneStates.setOverride', key: editKey.index, target: targets[0].target, material: preset });
          return;
        }
        const tx = `state-ov-${Date.now()}`;
        await store.command({ op: 'transaction.begin', label: 'Edit scene state overrides' }, tx);
        for (const t of targets) {
          await store.command({ op: 'sceneStates.setOverride', key: editKey.index, target: t.target, material: preset }, tx);
        }
        await store.command({ op: 'transaction.commit' }, tx);
      };

      let pendingPreset = null;
      const bakeConfirmBox = element('div', { className: 'state-confirm-box stack', hidden: true, 'data-state-override-bake-confirm': 'true' }, [
        element('small', { className: 'note', text: 'Adding a Scene State override pauses Bake while overrides exist (the saved table is kept).' }),
        element('div', { className: 'state-confirm-actions' }, [
          button('Apply & pause Bake', async () => {
            const p = pendingPreset;
            pendingPreset = null;
            bakeConfirmBox.hidden = true;
            store.view.stateBakeWarnAck = true;
            if (p !== null) await applyOverrideTargets(p);
          }, { className: 'primary', 'data-state-override-bake-ok': 'true' }),
          button('Cancel', () => { pendingPreset = null; bakeConfirmBox.hidden = true; })
        ])
      ]);

      // Always keep the clear button slot reserved so banner height never jumps when toggling an override.
      const clearBtn = button('×', () => {
        if (ov) store.command({ op: 'sceneStates.setOverride', key: editKey.index, target: ov.target, material: null });
      }, {
        className: `state-override-clear${ov ? '' : ' is-empty'}`,
        disabled: !ov,
        'aria-label': ov ? `Remove ${editKey.name} override` : `No ${editKey.name} override to clear`,
        'data-clear-state-override': ov ? 'true' : 'false',
        title: ov ? `Remove override for ${editKey.name} (revert to Base)` : 'No override active on this target'
      });

      const summaryLine = ovLabel
        ? `Base: ${baseLabel} → ${editKey.name}: ${ovLabel}`
        : `Base: ${baseLabel} → ${editKey.name}: (inherited)`;

      const banner = element('div', {
        className: 'state-override-banner stack',
        style: `--state-key-col:${keyCol}`,
        'data-state-override-banner': String(editKey.index)
      }, [
        element('div', { className: 'state-override-head' }, [
          element('i', { className: 'state-key-dot', style: `background:${keyCol}`, 'aria-hidden': 'true' }),
          element('span', { className: 'state-override-summary', 'data-state-override-summary': 'true', text: summaryLine, title: summaryLine }),
          clearBtn
        ]),
        element('small', {
          className: 'note state-override-scope',
          'data-state-override-scope': 'true',
          text: scopeDesc,
          title: OVERRIDE_TARGET_HINT,
          'aria-description': OVERRIDE_TARGET_HINT
        }),
        bakeConfirmBox
      ]);

      const onPickOverride = preset => {
        if (!sceneHasStateOverrides(s) && hasBakedTable(store.state, store.telemetry) && !store.view.stateBakeWarnAck) {
          pendingPreset = preset;
          bakeConfirmBox.hidden = false;
          return;
        }
        applyOverrideTargets(preset);
      };
      out.material.push(
        banner,
        materialPicker(ctx, ov?.material?.name || mat.name, onPickOverride),
        note(`${OVERRIDE_TARGET_HINT} Base absorption bands stay unchanged in key edit mode.`)
      );
    } else {
      out.material.push(materialPicker(ctx, mat.name, preset => command('surface.applyPreset', { preset })), bandEditor(store, refs, mat));
    }
    const key = `${mat.name}:${mat.classId}`;
    const chosen = state.preferences?.materialColours?.[key], setColours = materialColours => store.command({ op: 'preferences.set', patch: { materialColours } });
    out.material.push(row('Display colour', element('div', { className: 'inline' }, [
      element('input', { type: 'color', className: 'swatch', value: materialColour(state.preferences || {}, mat, undefined, surfaceRole(ref, obj)), 'aria-label': 'Material display colour', title: 'Your colour always wins over the viewport theme', onchange: e => setColours({ ...state.preferences?.materialColours, [key]: e.target.value }) }),
      button('Auto', () => { const { [key]: _drop, ...rest } = state.preferences?.materialColours || {}; setColours(rest); }, { disabled: !chosen, title: 'Back to the theme / class colour' })])));
    out.scatter.push(element('div', { className: 'surface-pair' }, [slider('Scatter LF', mat.scatterLF, 0, 1, 0.001, scatterLF => command('surface.setScatter', { scatterLF })), slider('HF', mat.scatterHF ?? mat.scatterLF, 0, 1, 0.001, scatterHF => command('surface.setScatter', { scatterHF }))]),
      check('Inherit LF scatter', mat.scatterHF === null, inherit => command('surface.setScatter', { scatterHF: inherit ? null : mat.scatterLF })));
    [[0, 1], [2, 3], [4, 5, 6]].forEach((bands, g) => {
      const tau = bands.reduce((n, i) => n + mat.tau[i], 0) / bands.length, tl = tau > 0 ? -10 * Math.log10(tau) : 60;
      out.scatter.push(slider(['TL 125–250', 'TL 500–1k', 'TL 2k–8k'][g], Math.min(60, tl), 0, 60, 0.1, n => command('surface.setTransmission', { bands: bands.map(band => ({ band, tau: n >= 60 ? 0 : Math.pow(10, -n / 10) })) }), 'dB'));
    });
    out.scatter.push(note('60 dB = opaque (wire tau=0). α + τ never exceeds 1.'));
  }
  if (refs.length===1 && ref.kind === 'wall') out.heights.push(slider('Bottom', obj.zBottomM, 0, 30, 0.001, zBottomM => command('surface.setHeights', { zBottomM }), 'm'),
    slider('Top', obj.zTopM ?? s.heightM, 0, 30, 0.001, zTopM => command('surface.setHeights', { zTopM }), 'm'), check('Full room height', obj.zTopM === null, full => command('surface.setHeights', { zTopM: full ? null : s.heightM })));
  if (refs.length===1 && obj.vertices) out.heights.push(slider('Plate height', obj.heightM ?? 0, 0, 30, 0.001, heightM => command('surface.setHeights', { heightM: heightM === 0 ? null : heightM }), 'm'));
  if (refs.length===1 && ref.kind.startsWith('ceiling')) out.heights.push(check('Opening', obj.material === null, open => store.command({ op: 'room.setOpening', ref: { kind: ref.kind, index: ref.index }, open })));
  if(refs.length>1){
    const objects=refs.map(r=>surface(s,r)),materials=objects.map(o=>s.materials[o.material]);
    const mixed=values=>values.some(v=>JSON.stringify(v)!==JSON.stringify(values[0]));
    const mark=(node)=>{if(!node)return;node.value='';node.placeholder='Mixed';node.setAttribute('aria-description','Mixed values in selection');};
    const nameRow = out.surface.find(r => r.querySelector?.('[data-focus-key="surface-name"]'));
    const switchRow = out.surface.find(r => r.querySelector?.('[role=switch]'));
    if(mixed(objects.map(o=>o.editor.name)))mark(nameRow?.querySelector('input'));
    for(const [i,key] of ['hidden','locked'].entries())if(mixed(objects.map(o=>o.editor[key])))switchRow?.querySelectorAll('[role=switch]')[i]?.setAttribute('aria-checked','mixed');
    const mixedMaterials=mixed(materials);
    if(mixedMaterials)out.material.unshift(note('Mixed materials · assigning a preset applies to every selected surface.'));
    const allMat=materials.every(Boolean);
    if(allMat){
      for(let b=0;b<7;b++)if(mixed(materials.map(m=>m.alpha[b]))){for(const node of out.material)mark(node.querySelector(`[data-focus-key="alpha-${b}"]`));}
      if(mixed(materials.map(m=>m.scatterLF)))mark(out.scatter[0]?.querySelector('.readout'));
      if(mixed(materials.map(m=>m.scatterHF)))mark(out.scatter[0]?.querySelectorAll('.readout')[1]);
    }
    out.heights.push(note('Heights: '+(mixed(objects.map(o=>[o.zBottomM,o.zTopM,o.heightM]))?'Mixed':'Common')+' · edit a single surface to change height.'));
    out.surface.push(element('div',{className:'inline'},[button('Link',()=>store.command({op:'surface.link',refs:cleanRefs.filter(r=>!['floor','ceiling'].includes(r.kind)),groupName:'Construction'})),button('Unlink',()=>command('surface.unlink',{}))]));
  }
  return out;
}
export const sceneFacts = ctx => {
  const { store } = ctx, state = store.state, usage = budget(state.document);
  const effScene = viewportState(state, false).document.scene, metrics = computeRoomMetrics(effScene);
  return [row('Sources', `${state.document.sources.length} / ${state.limits.maxSources}`), row('Points', `${usage.points} / ${state.limits.maxPoints}`), row('Walls', `${state.document.scene.walls.length} / ${state.limits.maxWalls}`),
    row('Output', LAYOUTS[state.document.output.layout + 1]), row('Microphones', MICS[state.document.output.micPattern]), row('Mode', state.parameters.effective.mode),
    row('L × W × H', metrics.dimensionsText), row('Floor area', metrics.areaText), row('Volume', metrics.volumeText)];
};
export { group };

// E19: one Orientation setting per object (replaces the boolean "Follow direction"). Manual = azimuth by hand / automation;
// Along path = path heading; Look at = face another object or a fixed point.
// R061: the host Azimuth / Yaw control is the one offset the UI shows. Entering Along path or Look at (or choosing a
// Look at target) zeroes it in the same user step, so the object faces the path / target at once; it stays a free offset.
export const AZIMUTH_OFFSET_HINT = {
  along: 'Offset added to the path heading. 0 = faces along the path. Entering Along path sets it to 0; automatable.',
  lookAt: 'Offset added to the Look at direction. 0 = faces the target. Choosing a target sets it to 0; automatable.'
};
export function azimuthControlLabel(store, object, base) {
  const p = store.state.document.paths?.[object];
  const mode = lookAtPending(store, object) ? 'lookAt' : orientationMode(p);
  const short = base === 'Yaw' ? 'Yaw offset' : 'Az offset';
  return mode === 'along' ? { label: short, description: `${base} · ${AZIMUTH_OFFSET_HINT.along}` }
    : mode === 'lookAt' ? { label: short, description: `${base} · ${AZIMUTH_OFFSET_HINT.lookAt}` }
    : { label: base };
}
export function orientationControls(ctx, object) {
  const { store } = ctx;
  const p = store.state.document.paths?.[object] || {};
  const pending = lookAtPending(store, object) && orientationMode(p) !== 'lookAt';
  const mode = pending ? 'lookAt' : orientationMode(p);
  const sources = store.state.document.sources;
  const objLabel = o => o === 32 ? 'Listener' : (sources[o]?.name || `Source ${o + 1}`);
  const send = patch => store.command({ op: 'path.setFlags', object, ...patch });
  const base = object === 32 ? 'Yaw' : 'Azimuth';
  const rows = [row('Orientation', select('Orientation', [['manual', 'Manual'], ['along', 'Along path'], ['lookAt', 'Look at']], mode, v => orientationModeChange(ctx, object, v),
    { 'data-orientation-mode': String(object), title: `Manual: the ${base} control sets the direction and can be automated. Baked tails use the angles captured when baked. · Along path: turn with the path direction · Look at: face another object or a point · Entering Along path or choosing a Look at target sets ${base} to 0; ${base} is then a free offset` }))];
  if (mode === 'lookAt') {
    const targets = [['', 'Choose target…'], ...sources.map((_, s) => s).filter(s => s !== object).map(s => [s, objLabel(s)]), ...(object !== 32 ? [[32, 'Listener']] : []), ['point', 'Point…']];
    const current = pending ? '' : Array.isArray(p.lookPos) ? 'point' : Number.isInteger(p.lookTarget) ? p.lookTarget : '';
    const prefix = object === 32 ? 'l' : `s${object + 1}`, v = store.state.parameters.values;
    const targetSel = select('Look at target', targets, current, val => {
      if (val === 'point') lookTargetChange(ctx, object, { lookPos: (!pending && p.lookPos) || [Number(((v[prefix + 'x'] ?? 0) + 1).toFixed(2)), v[prefix + 'y'] ?? 0, v[prefix + 'z'] ?? 1.5] });
      else if (val !== '') lookTargetChange(ctx, object, { lookTarget: Number(val) });
    }, { 'data-orientation-target': String(object), title: `Object or point to face · choosing it sets ${base} to 0 (then ${base} is a free offset)` });
    rows.push(element('div', { className: 'orient-row' }, [targetSel]));
    if (pending) rows.push(element('small', { className: 'note orient-pending-note', text: 'Choose a target to switch to Look at.' }));
    if (!pending && Array.isArray(p.lookPos)) {
      const ar = sceneAutomationRange(store.state.document.scene);
      const axis = (i, l) => {
        const b = [ar.xM, ar.yM, ar.zM][i];
        return numericField(`Look at ${l}`, p.lookPos[i], Math.min(b[0], p.lookPos[i]), Math.max(b[1], p.lookPos[i]), 0.1, n => { const next = p.lookPos.slice(); next[i] = n; send({ lookPos: next }); });
      };
      rows.push(element('div', { className: 'orient-xyz' }, ['X', 'Y', 'Z'].map((l, i) => element('label', {}, [element('span', { text: l }), axis(i, l)]))));
    }
  }
  // A legacy extra offset (orientOffset, written by projects before R061) is still shown and editable while it is not 0,
  // so an old project keeps its sound and the user can see why the angle differs. New mode changes clear it.
  if (mode !== 'manual' && !pending && Number(p.orientOffset || 0) !== 0) {
    const offset = numericField('Extra azimuth offset', p.orientOffset ?? 0, -360, 360, 1, orientOffset => send({ orientOffset }));
    offset.dataset.focusKey = `along-azimuth-offset-${object}`;
    offset.title = `Extra offset kept from an older project, added to the ${base} offset. Set 0 to use ${base} alone.`;
    rows.push(Object.assign(row('Extra offset °', offset), { title: offset.title }));
  }
  if (mode !== 'manual' && !pending) {
    rows.push(element('small', { className: 'note orient-offset-note', text: `${base} in Pose is the offset: 0 = ${mode === 'along' ? 'along the path' : 'faces the target'}.`,
      title: mode === 'along' ? AZIMUTH_OFFSET_HINT.along : AZIMUTH_OFFSET_HINT.lookAt }));
  }
  if (mode === 'along') {
    const motionPath = isFollower(p) ? resolveFollowPath(store.state.document.paths, object) : p;
    if (!motionPath?.enabled || (motionPath.points?.length ?? 0) < 2)
      rows.push(element('small', { className: 'note', text: 'Needs an enabled path to take effect' }));
  }
  if ((p.points?.length ?? 0) >= 2) {
    const azCount = Array.isArray(p.azKeys) ? p.azKeys.length : 0;
    const focusStrip = button('Timeline', () => store.setView({
      selection: [object === 32 ? { kind: 'listener', index: 0 } : { kind: 'source', index: object }],
      timelineOpen: true,
      timelineMin: false,
      timelineFocusAz: object
    }, false), {
      className: 'az-keys-focus',
      'data-az-focus': String(object),
      'aria-label': 'Focus azimuth strip in timeline',
      title: 'Open Path timeline and focus this Azimuth strip'
    });
    rows.push(element('div', { className: `az-keys-row${mode !== 'manual' ? ' dim' : ''}`, 'data-az-keys-info': String(object) }, [
      element('span', { className: 'az-keys-label', text: `Azimuth keys: ${azCount}` }),
      focusStrip
    ]));
    if (mode !== 'manual') {
      rows.push(element('small', {
        className: 'note az-keys-dim-hint',
        text: 'Keys paused.',
        title: mode === 'along' ? 'Along path drives the angle. Azimuth keys are preserved.' : 'Look at drives the angle. Azimuth keys are preserved.',
        'aria-description': 'Azimuth keys are preserved while another mode drives the angle.'
      }));
    }
  }
  return rows;
}
export function pathControls(ctx, object, { collapsible = false } = {}) {
  const { store, param } = ctx;
  const p = store.state.document.paths?.[object];
  if (isFollower(p)) return followerPathControls(ctx, object, { collapsible });  // V04d: linked to another source's path
  const hasPath = (p?.points?.length ?? 0) >= 2;
  const drawing = store.view.pathDrawing === object;
  const editing = store.view.pathEditing === object;
  const selectedPt = store.view.pathPoint?.object === object ? store.view.pathPoint.index : -1;
  const header = collapsible ? null : element('div', { className: 'path-head' }, [
    heading('Path'),
    ...(hasPath ? [element('small', { className: 'path-meta', text: `Length ${compilePath(p).length.toFixed(2)} m · ${p.points.length} pts` })] : [])
  ]);
  const drawBtn = button(drawing ? 'Drawing… (Finish)' : (hasPath ? 'Redraw' : 'Draw path'), () => {
    if (drawing) {
      const pts = store.view.pathDraft;
      if (pts?.length >= 2) store.command({ op: 'path.set', object, points: pts, enabled: true });
      store.setView({ pathDrawing: null, pathDraft: null, pathRedo: null });
    } else {
      store.setView({
        pathDrawing: object,
        pathDraft: null,
        pathRedo: null,
        pathEditing: null,
        pathShapePreview: store.view.pathShapePreview?.object === object ? null : store.view.pathShapePreview,
        pathOldGhost: store.view.pathOldGhost?.object === object ? null : store.view.pathOldGhost
      });
    }
  }, {
    className: `path-draw-btn${drawing ? ' active is-drawing' : ''}`,
    'aria-label': 'Draw path',
    'aria-pressed': String(drawing),
    title: 'Click viewport points to trace a path · Drag node to move · Ctrl+Z/Y point · Enter, double-click or button finishes · Esc cancels'
  });
  const actions = [drawBtn];
  if (object !== 32) actions.push(linkButton(ctx, object));  // V04d: Link to path… (rig)
  if (hasPath) {
    actions.push(button(editing ? 'Editing' : 'Edit', () => store.setView({
      pathEditing: editing ? null : object,
      pathDrawing: null,
      pathDraft: null,
      pathRedo: null
    }), {
      className: editing ? 'active' : '',
      'aria-label': 'Edit path',
      'aria-pressed': String(editing),
      title: 'Drag points · drag curve to insert · click empty space to append · right-click or Del removes a point'
    }));
    actions.push(button('', () => store.setView({ timelineOpen: !store.view.timelineOpen }, false), {
      className: `path-timeline-btn${store.view.timelineOpen ? ' active' : ''}`, 'aria-label': 'Path timeline', 'aria-pressed': String(!!store.view.timelineOpen),
      title: 'Open the timeline: Start / End, key times and easing of every moving object on one Position axis'
    }));
    actions.push(button('Clear', () => {
      store.setView({
        pathDrawing: store.view.pathDrawing === object ? null : store.view.pathDrawing,
        pathDraft: store.view.pathDrawing === object ? null : store.view.pathDraft,
        pathRedo: store.view.pathDrawing === object ? null : store.view.pathRedo,
        pathEditing: store.view.pathEditing === object ? null : store.view.pathEditing,
        pathPoint: store.view.pathPoint?.object === object ? null : store.view.pathPoint,
        pathShapePreview: store.view.pathShapePreview?.object === object ? null : store.view.pathShapePreview,
        pathOldGhost: store.view.pathOldGhost?.object === object ? null : store.view.pathOldGhost
      });
      store.command({ op: 'path.clear', object });
    }, { 'aria-label': 'Clear path', title: 'Remove the movement path and restore static XYZ' }));
  }
  const block = element('div', { className: 'path-section', 'data-path-object': String(object) }, [
    ...(header ? [header] : []),
    element('div', { className: 'path-actions' }, actions),
    ...[linkPicker(ctx, object), followedNote(ctx, object)].filter(Boolean)
  ]);

  // V04a / V04a-2: Closed path shape generator with live parameters and old-shape ghost overlay
  const rememberedShapes = store.view.pathShapeLast || {};
  const activePreview = store.view.pathShapePreview?.object === object ? store.view.pathShapePreview.params : null;
  let shapeParams = activePreview ? { ...activePreview } : null;
  let shapeDisposers = [];
  const disposeShapeFields = () => {
    shapeDisposers.forEach(fn => fn?.());
    shapeDisposers = [];
  };
  const shapePanelWrap = element('div', { className: 'path-shape-wrap', 'data-shape-object': String(object) });
  shapePanelWrap.dispose = disposeShapeFields;
  const setPreview = nextParams => {
    shapeParams = nextParams ? { ...nextParams } : null;
    if (shapeParams) {
      store.view.pathShapeLast = { ...(store.view.pathShapeLast || {}), [object]: { ...shapeParams } };
      store.setView({ pathShapePreview: { object, params: { ...shapeParams } } }, false);
    } else if (store.view.pathShapePreview?.object === object) {
      store.setView({ pathShapePreview: null }, false);
    }
  };
  const captureOldGhostIfPresent = () => {
    const curPath = store.state.document.paths?.[object];
    if (curPath?.points?.length >= 2) {
      store.view.pathOldGhost = {
        object,
        points: curPath.points.map(q => q.slice()),
        closed: !!curPath.closed,
        smooth: !!curPath.smooth
      };
    }
  };
  const buildShapePathSetCmd = paramsToApply => {
    const applied = generatePathShapeForRoom(paramsToApply, store.state.document.scene, true);
    const curPath = store.state.document.paths?.[object];
    const pts = applied.path.points.map(q => q.map(v => Number(v.toFixed(4))));
    return {
      applied,
      cmd: {
        op: 'path.set',
        object,
        points: pts,
        enabled: true,
        closed: true,
        smooth: applied.path.smooth,
        ...(curPath?.endless ? { endless: true, endlessPeriodS: curPath.endlessPeriodS ?? 8 } : {}),
        ...(curPath?.wander && !isDefaultWander(curPath.wander) ? { wander: curPath.wander } : {})
      }
    };
  };
  const renderShapeEditor = () => {
    disposeShapeFields();
    shapePanelWrap.replaceChildren();
    const curKind = shapeParams?.kind || '';
    const shapeSelect = select('Path shape', PATH_SHAPE_OPTIONS, curKind, chosen => {
      if (!chosen) {
        setPreview(null);
        renderShapeEditor();
        return;
      }
      captureOldGhostIfPresent();
      const prev = shapeParams || rememberedShapes[object] || null;
      const next = defaultShapeParamsForObject(store.state, object, chosen, prev);
      setPreview(next);
      renderShapeEditor();
    }, {
      className: 'dd path-shape-select',
      'data-path-shape': String(object),
      title: 'Generate a ready-made closed trajectory shape (Circle, Ellipse, Figure-8, Square, Rectangle, Triangle, Star, Spiral)'
    });
    shapeDisposers.push(() => shapeSelect.dispose?.());
    const headControls = [shapeSelect];
    if (store.view.pathOldGhost?.object === object && store.view.pathOldGhost?.points?.length >= 2) {
      headControls.push(button('Ghost ×', () => {
        store.setView({ pathOldGhost: null }, false);
        renderShapeEditor();
      }, {
        className: 'path-ghost-dismiss',
        'data-dismiss-ghost': String(object),
        'aria-label': 'Dismiss previous shape ghost',
        title: 'Dismiss previous shape ghost overlay'
      }));
    }
    if (curKind) {
      headControls.push(button('×', () => {
        setPreview(null);
        renderShapeEditor();
      }, {
        className: 'path-shape-close',
        'aria-label': 'Close shape generator',
        title: 'Close shape preview'
      }));
    }
    // R061: one head row "Shape [select] [Ghost ×] [×]"; the label hides when the block is narrow (container query).
    const shapeHeadRow = element('div', { className: 'row path-shape-row', title: 'Generate a ready-made closed trajectory shape' }, [
      element('span', { className: 'path-shape-head-label', text: 'Shape' }),
      element('div', { className: 'path-shape-head-ctrl' }, headControls)
    ]);
    shapePanelWrap.append(shapeHeadRow);
    if (!curKind || !shapeParams) return;

    const meta = PATH_SHAPE_META[curKind] || PATH_SHAPE_META.circle;
    const warningEl = element('small', { className: 'note warning path-shape-warning', role: 'status', hidden: true });
    let fitRoomBtn = null;
    const syncRoomFitUi = () => {
      const fit = generatePathShapeForRoom(shapeParams, store.state.document.scene, false);
      if (fit.outsideRoom) {
        warningEl.hidden = false;
        const zOnly = fit.appliedZScale < 1 && fit.appliedScale >= 1;
        warningEl.textContent = zOnly
          ? `Outside room height — Fit to room limits Start Z to ${Number(fit.fittedParams.z.toFixed(2))} m and End Z to ${Number(fit.fittedParams.zEnd.toFixed(2))} m (Apply clamps automatically).`
          : `Outside room bounds — Fit to room scales to ${Number(fit.fittedParams.radiusX.toFixed(2))} m (Apply clamps automatically).`;
        if (fitRoomBtn) fitRoomBtn.hidden = false;
      } else {
        warningEl.hidden = true;
        warningEl.textContent = '';
        if (fitRoomBtn) fitRoomBtn.hidden = true;
      }
      return fit;
    };
    const updateParamAndApplyLive = patch => {
      shapeParams = { ...shapeParams, ...patch };
      setPreview(shapeParams);
      syncRoomFitUi();
      store.command(buildShapePathSetCmd(shapeParams).cmd);
    };
    const makeShapeField = (label, key, val, min, max, step, patchFn, extraOpts = {}) => {
      let snapshotBeforeTx = null;
      const field = txNumericField({
        store,
        label,
        txLabel: `Edit ${label.toLowerCase()}`,
        value: val,
        min,
        max,
        step,
        liveInput: true,
        throttleMs: 0,
        ...extraOpts,
        onPreview: raw => {
          if (!snapshotBeforeTx) snapshotBeforeTx = { ...shapeParams };
          const patch = patchFn(raw);
          shapeParams = { ...shapeParams, ...patch };
          setPreview(shapeParams);
          syncRoomFitUi();
        },
        getCommitCmd: raw => {
          const patch = patchFn(raw);
          const nextParams = { ...shapeParams, ...patch };
          shapeParams = nextParams;
          setPreview(shapeParams);
          syncRoomFitUi();
          return buildShapePathSetCmd(nextParams).cmd;
        },
        onCancel: () => {
          if (snapshotBeforeTx) {
            shapeParams = { ...snapshotBeforeTx };
            snapshotBeforeTx = null;
            setPreview(shapeParams);
            syncRoomFitUi();
          }
        }
      });
      field.dataset.shapeField = key;
      shapeDisposers.push(() => field.dispose?.());
      return field;
    };

    // R061: grouped two-column grid. Continuous values get a slider track next to the same live / undo / Esc text
    // field; the track range follows the room (typing still accepts the full command range).
    const scene = store.state.document.scene;
    const roomPts = roomPolygonsForScene(scene).flat().filter(q => Array.isArray(q) && Number.isFinite(q[0]) && Number.isFinite(q[1]));
    const roomSpan = roomPts.length
      ? Math.max(Math.max(...roomPts.map(q => q[0])) - Math.min(...roomPts.map(q => q[0])), Math.max(...roomPts.map(q => q[1])) - Math.min(...roomPts.map(q => q[1])))
      : 10;
    const roomHeight = Math.max(0.5, Math.min(30, Number(scene?.heightM) || 3));
    const sizeTrackMax = Math.max(1, Number((roomSpan / 2).toFixed(1)));
    const refocus = key => requestAnimationFrame(() => shapePanelWrap.querySelector(`[data-shape-track="${key}"]`)?.focus({ preventScroll: true }));
    const shapeSlider = (label, key, val, min, max, step, patchFn, { trackMin = min, trackMax = max, fieldOpts } = {}) => {
      const field = makeShapeField(label, key, val, min, max, step, patchFn, fieldOpts);
      const lo = Math.min(trackMin, val), hi = Math.max(trackMax, val);
      const fmt = n => String(Number(n.toFixed(3)));
      let current = val;
      const clampV = v => Math.max(min, Math.min(max, v));
      const snapV = v => Number(clampV(Math.round(v / step) * step).toFixed(4));
      const track = element('div', {
        className: 'track path-shape-track', role: 'slider', tabIndex: 0,
        'aria-label': `${label} slider`, 'aria-valuemin': lo, 'aria-valuemax': hi, 'aria-valuenow': val,
        'data-shape-track': key,
        title: `${label} · drag · Shift fine · Esc cancels · double-click to type`
      }, element('i'));
      const paint = v => {
        current = v;
        track.style.setProperty('--normal', hi > lo ? Math.max(0, Math.min(1, (v - lo) / (hi - lo))) : 0);
        track.setAttribute('aria-valuenow', v);
        if (document.activeElement !== field || field.readOnly) field.value = fmt(v);
      };
      paint(val);
      const fromX = x => { const r = track.getBoundingClientRect(); return lo + Math.max(0, Math.min(1, (x - r.left) / Math.max(1, r.width))) * (hi - lo); };
      track.addEventListener('pointerdown', e => {
        if (e.button !== 0 || !store.ready) return;
        e.preventDefault();
        if (!tryCapture(track, e)) return;
        track.focus({ preventScroll: true });
        track.setAttribute('data-gesture-active', 'true');
        const snapshot = { ...shapeParams }, initial = current;
        const g = createTxGesture(store, `Edit ${label.toLowerCase()}`);
        let raw = e.shiftKey ? current : fromX(e.clientX), lastX = e.clientX, active = true;
        const apply = v => {
          const s = snapV(v);
          paint(s);
          shapeParams = { ...shapeParams, ...patchFn(s) };
          setPreview(shapeParams);
          syncRoomFitUi();
          g.send(buildShapePathSetCmd(shapeParams).cmd);
        };
        apply(raw);
        const move = ev => {
          if (!active || ev.pointerId !== e.pointerId) return;
          const r = track.getBoundingClientRect();
          raw = ev.shiftKey ? raw + (ev.clientX - lastX) / Math.max(1, r.width) * (hi - lo) * 0.1 : fromX(ev.clientX);
          raw = Math.max(lo, Math.min(hi, raw));
          lastX = ev.clientX;
          apply(raw);
        };
        const finish = async cancelled => {
          if (!active) return;
          active = false;
          track.removeEventListener('pointermove', move);
          track.removeEventListener('pointerup', up);
          track.removeEventListener('pointercancel', cancel);
          track.removeEventListener('lostpointercapture', cancel);
          window.removeEventListener('keydown', esc, true);
          window.removeEventListener('verb-gestures-reset', cancel);
          window.removeEventListener('verb-ui-error', cancel);
          track.removeAttribute('data-gesture-active');
          if (cancelled) {
            g.cancel();
            shapeParams = snapshot;
            setPreview(shapeParams);
            syncRoomFitUi();
            paint(initial);
          } else await g.end();
          window.dispatchEvent(new Event('verb-control-end'));
          renderShapeEditor();
          refocus(key);
        };
        const up = () => finish(false), cancel = () => finish(true);
        const esc = ev => { if (ev.key === 'Escape') { ev.preventDefault(); ev.stopPropagation(); finish(true); } };
        track.addEventListener('pointermove', move);
        track.addEventListener('pointerup', up);
        track.addEventListener('pointercancel', cancel);
        track.addEventListener('lostpointercapture', cancel);
        window.addEventListener('keydown', esc, true);
        window.addEventListener('verb-gestures-reset', cancel);
        window.addEventListener('verb-ui-error', cancel);
      });
      track.addEventListener('dblclick', () => field.dispatchEvent(new MouseEvent('dblclick', { bubbles: true })));
      track.addEventListener('keydown', e => {
        const dir = ['ArrowRight', 'ArrowUp'].includes(e.key) ? 1 : ['ArrowLeft', 'ArrowDown'].includes(e.key) ? -1 : 0;
        if (!dir || !store.ready) return;
        e.preventDefault();
        const next = snapV(current + dir * step * (e.shiftKey ? 1 : 10));
        if (Math.abs(next - current) < 1e-9) return;
        updateParamAndApplyLive(patchFn(next));
        renderShapeEditor();
        refocus(key);
      });
      const wrap = element('div', { className: 'path-shape-slider' }, [track, field]);
      wrap.field = field;
      return wrap;
    };
    const cell = (text, title, control, key) => element('div', { className: 'path-shape-field', 'data-shape-cell': key, title }, [
      element('span', { className: 'path-shape-flabel', text, title }),
      element('div', { className: 'path-shape-fctrl' }, [control])
    ]);
    const group = (name, key, cols, cells, aside = null) => {
      if (cells.length % 2 === 1) cells[cells.length - 1].classList.add('span');
      return element('div', { className: 'path-shape-group', 'data-shape-group': key }, [
        element('div', { className: 'path-shape-ghead' }, [element('span', { className: 'path-shape-gtitle', text: name, title: name }), ...(aside ? [aside] : [])]),
        element('div', { className: 'path-shape-grid', 'data-cols': cols }, cells)
      ]);
    };
    const stepper = (label, key, field, value, delta, patchFn) => {
      const nudge = d => {
        const patch = patchFn(value + d);
        if (Object.entries(patch).every(([k, v]) => shapeParams[k] === v)) return;
        updateParamAndApplyLive(patch);
        renderShapeEditor();
      };
      return element('div', { className: 'path-shape-stepper' }, [
        button('−', () => nudge(-delta), { className: 'path-shape-step', 'aria-label': `Fewer ${label.toLowerCase()}`, title: `Fewer ${label.toLowerCase()}`, 'data-shape-step': `${key}-` }),
        field,
        button('+', () => nudge(delta), { className: 'path-shape-step', 'aria-label': `More ${label.toLowerCase()}`, title: `More ${label.toLowerCase()}`, 'data-shape-step': `${key}+` })
      ]);
    };
    const segmented = (label, key, options, value, pick) => {
      const root = element('div', { className: 'path-shape-seg', role: 'radiogroup', 'aria-label': label, 'data-shape-field': key },
        options.map(([v, text, title]) => button(text, () => { if (v !== value) { pick(v); renderShapeEditor(); } }, {
          className: v === value ? 'active' : '', role: 'radio', 'aria-checked': String(v === value), 'aria-label': title, title
        })));
      return root;
    };

    // Position: centre stays a numeric field (±200 m command range, often placed from the listener / room) — drag it vertically or type.
    const cxField = makeShapeField('Shape centre X, m', 'cx', shapeParams.cx, -200, 200, 0.1, cx => ({ cx: Number(cx.toFixed(4)) }));
    const cyField = makeShapeField('Shape centre Y, m', 'cy', shapeParams.cy, -200, 200, 0.1, cy => ({ cy: Number(cy.toFixed(4)) }));
    const centreLisBtn = button('On listener', () => {
      const next = centreShapeOnListener(store.state, shapeParams);
      updateParamAndApplyLive({ cx: next.cx, cy: next.cy });
      renderShapeEditor();
    }, {
      className: 'path-shape-centre-lis',
      'aria-label': 'Centre shape on listener',
      title: 'Set shape centre (X, Y) to the Listener position'
    });
    const positionGroup = group('Position', 'position', 'pair', [
      cell('Centre X, m', 'Shape centre X (m) in plan view', cxField, 'cx'),
      cell('Centre Y, m', 'Shape centre Y (m) in plan view', cyField, 'cy')
    ], centreLisBtn);

    const rxSlider = shapeSlider('Shape radius, m', 'radiusX', shapeParams.radiusX, 0.05, 200, 0.05, rx => {
      const nextRx = Number(Math.max(0.05, rx).toFixed(4));
      return !meta.hasRadiusY && curKind === 'square' ? { radiusX: nextRx, radiusY: nextRx } : { radiusX: nextRx };
    }, { trackMin: 0.05, trackMax: sizeTrackMax });
    const rxField = rxSlider.field;
    let ryField = null;
    const sizeCells = [cell(`${meta.radiusXLabel}, m`, `${meta.radiusXLabel} (m)`, rxSlider, 'radiusX')];
    if (meta.hasRadiusY) {
      const rySlider = shapeSlider('Shape secondary radius, m', 'radiusY', shapeParams.radiusY, 0.02, 200, 0.05, ry => ({
        radiusY: Number(Math.max(0.02, ry).toFixed(4))
      }), { trackMin: 0.02, trackMax: sizeTrackMax });
      ryField = rySlider.field;
      sizeCells.push(cell(`${meta.radiusYLabel}, m`, `${meta.radiusYLabel} (m)`, rySlider, 'radiusY'));
    }
    const sizeGroup = group('Size', 'size', 'slider', sizeCells);

    const zSlider = meta.isSpiral
      ? shapeSlider('Spiral start height Z, m', 'z', shapeParams.z, 0, 30, 0.05, z => ({ z: Number(z.toFixed(4)) }), { trackMax: roomHeight })
      : shapeSlider('Shape height Z, m', 'z', shapeParams.z, 0, 30, 0.05, z => ({ z: Number(z.toFixed(4)), zEnd: Number(z.toFixed(4)) }), { trackMax: roomHeight });
    const zField = zSlider.field;
    let zEndField = null;
    const heightCells = [];
    if (meta.isSpiral) {
      const initZEnd = Number.isFinite(shapeParams.zEnd) ? shapeParams.zEnd : shapeParams.z;
      const zEndSlider = shapeSlider('Spiral end height Z, m', 'zEnd', initZEnd, 0, 30, 0.05, zEnd => ({ zEnd: Number(zEnd.toFixed(4)) }), { trackMax: roomHeight });
      zEndField = zEndSlider.field;
      heightCells.push(cell('Start Z, m', 'Spiral start height Z of the first point (m)', zSlider, 'z'), cell('End Z, m', 'Spiral end height Z of the last point (m)', zEndSlider, 'zEnd'));
    } else heightCells.push(cell('Height Z, m', 'Height Z (m)', zSlider, 'z'));
    const heightGroup = group('Height', 'height', 'slider', heightCells);

    const rotSlider = shapeSlider('Shape rotation, deg', 'rotationDeg', shapeParams.rotationDeg, -180, 180, 1, rotationDeg => ({ rotationDeg: Number(rotationDeg.toFixed(2)) }));
    const phaseSlider = shapeSlider('Shape start phase, deg', 'startPhaseDeg', shapeParams.startPhaseDeg, 0, 360, 1, startPhaseDeg => ({ startPhaseDeg: Number(startPhaseDeg.toFixed(2)) }));
    const poseGroup = group('Orientation & phase', 'orientation', 'slider', [
      cell('Rotation, °', 'Rotation angle in plan view (−180…180°)', rotSlider, 'rotationDeg'),
      cell('Start phase, °', 'Starting phase along the loop (0–360°)', phaseSlider, 'startPhaseDeg')
    ]);

    const dirSeg = segmented('Shape direction', 'clockwise', [['ccw', '↺ CCW', 'Counter-clockwise (CCW)'], ['cw', '↻ CW', 'Clockwise (CW)']],
      shapeParams.clockwise ? 'cw' : 'ccw', dir => updateParamAndApplyLive({ clockwise: dir === 'cw' }));
    const dirCell = cell('Direction', 'Traversal direction: counter-clockwise (CCW) or clockwise (CW)', dirSeg, 'clockwise');
    const countCells = [];
    let loopCell = null;
    if (meta.hasNodes) {
      const nodesPatch = rawNodes => {
        let n = Math.round(Math.max(meta.minNodes, Math.min(meta.maxNodes, rawNodes)));
        if (meta.evenNodes && n % 2 !== 0) n = n < meta.maxNodes ? n + 1 : meta.maxNodes;
        return { nodes: n };
      };
      const nodesField = makeShapeField('Shape node count', 'nodes', shapeParams.nodes, meta.minNodes, meta.maxNodes, meta.evenNodes ? 2 : 1, nodesPatch,
        { display: n => String(Math.round(n)), edit: n => String(Math.round(n)) });
      countCells.push(cell('Nodes', `Control nodes (${meta.minNodes}–${meta.maxNodes})`, stepper('Nodes', 'nodes', nodesField, shapeParams.nodes, meta.evenNodes ? 2 : 1, nodesPatch), 'nodes'));
    }
    if (meta.isSpiral) {
      const turnsPatch = t => ({ spiralTurns: Math.round(Math.max(1, Math.min(6, t))) });
      const turnsField = makeShapeField('Spiral turns', 'spiralTurns', shapeParams.spiralTurns ?? 2, 1, 6, 1, turnsPatch,
        { display: n => String(Math.round(n)), edit: n => String(Math.round(n)) });
      const loopSeg = segmented('Spiral direction', 'spiralOutIn', [['outIn', 'Inner', 'In → Out → In'], ['inOut', 'Outer', 'Out → In → Out']],
        shapeParams.spiralOutIn !== false ? 'outIn' : 'inOut', v => updateParamAndApplyLive({ spiralOutIn: v === 'outIn' }));
      loopCell = cell('Loop start', 'Closed spiral loop starts at the inner radius (In → Out → In) or the outer radius (Out → In → Out)', loopSeg, 'spiralOutIn');
      countCells.push(cell('Turns', 'Number of spiral turns (1–6)', stepper('Turns', 'spiralTurns', turnsField, shapeParams.spiralTurns ?? 2, 1, turnsPatch), 'spiralTurns'));
    }
    // Spiral: Direction | Loop, then Nodes | Turns; other shapes: Direction | Nodes.
    const traversalCells = loopCell ? [dirCell, loopCell, ...countCells] : [dirCell, ...countCells];
    const traversalGroup = group('Traversal', 'traversal', 'seg', traversalCells);

    fitRoomBtn = button('Fit to room', () => {
      const fit = generatePathShapeForRoom(shapeParams, store.state.document.scene, false);
      const fp = fit.fittedParams;
      updateParamAndApplyLive({
        cx: fp.cx,
        cy: fp.cy,
        z: fp.z,
        ...(Number.isFinite(fp.zEnd) ? { zEnd: fp.zEnd } : {}),
        radiusX: fp.radiusX,
        radiusY: fp.radiusY
      });
      renderShapeEditor();
    }, {
      className: 'path-shape-fit-btn',
      'aria-label': 'Fit shape to room',
      title: 'Scale and clamp shape parameters so the trajectory fits inside the room walls and height',
      hidden: true
    });

    const applyBtn = button('Apply', async () => {
      const { applied, cmd } = buildShapePathSetCmd(shapeParams);
      if (applied.outsideRoom) {
        const fp = applied.fittedParams;
        cxField.value = String(fp.cx);
        cyField.value = String(fp.cy);
        zField.value = String(fp.z);
        if (zEndField && Number.isFinite(fp.zEnd)) zEndField.value = String(fp.zEnd);
        rxField.value = String(fp.radiusX);
        if (ryField) ryField.value = String(fp.radiusY);
        shapeParams = {
          ...shapeParams,
          cx: fp.cx,
          cy: fp.cy,
          z: fp.z,
          ...(Number.isFinite(fp.zEnd) ? { zEnd: fp.zEnd } : {}),
          radiusX: fp.radiusX,
          radiusY: fp.radiusY
        };
        setPreview(shapeParams);
      }
      await store.command(cmd);
    }, {
      className: 'primary path-shape-apply-btn',
      'aria-label': 'Apply path shape',
      'data-apply-shape': String(object),
      title: 'Create or replace the path with this closed shape (1 undo step)'
    });

    const footerActions = element('div', { className: 'path-shape-actions' }, [fitRoomBtn, applyBtn]);
    const panel = element('div', { className: 'path-shape-panel stack', 'data-shape-kind': curKind }, [
      positionGroup,
      sizeGroup,
      heightGroup,
      poseGroup,
      traversalGroup,
      warningEl,
      footerActions
    ]);
    shapePanelWrap.append(panel);
    syncRoomFitUi();
  };
  renderShapeEditor();
  block.append(shapePanelWrap);
  const bakeStatus = element('small', { className: 'path-bake-status', 'aria-live': 'polite' });
  const bakeSource = element('small', { className: 'path-bake-source', 'aria-live': 'polite' });
  const recordingNote = element('small', { className: 'path-recording-note' });
  const afterStop = 'Recorded - now press Bake path to compute the tail';
  const bakeHelp = 'Pre-compute the late tail so it follows the movement before objects stop. Large rooms can take 1–2 minutes. Bake again after changing the room, paths, or materials.';
  const drawnFlow = 'For drawn paths in one group, press Bake path only.';
  const automationFlow = 'For movement driven by host automation, press Capture DAW pass for Bake, play the movement once, press Stop, then press Bake path.';
  const recordHelp = `This only records the pass that Bake path uses; it does not write automation to the DAW track. ${automationFlow} Capture again if the automation changes. ${drawnFlow}`;
  const bakeTarget = hasPath && p.enabled ? object : 'all';
  const bakeStatusObject = bakeTarget === 'all' ? -1 : object;
  const bakeButton = button('Bake path', () => {
    const v = pathBakeView(store.telemetry['status.load']?.pathBake, bakeStatusObject);
    store.command({ op: v.running ? 'path.bakeCancel' : 'path.bake', object: bakeTarget });
  }, { 'data-bake-path': String(object) });
  const recordButton = button('Capture DAW pass for Bake', () => {
    const s = store.telemetry['status.load']?.pathBake;
    store.command({ op: [1, 2].includes(s?.passState) ? 'path.recordStop' : 'path.recordPass' });
  }, { 'data-record-pass': String(object) });
  const clearRecording = button('Discard', () => store.command({ op: 'path.recordClear' }), {
    'data-clear-recording': String(object), 'aria-label': 'Discard captured DAW pass', title: 'Stop and discard the captured DAW pass and any bake made from it. Drawn paths and their bakes stay.'
  });
  const clearButton = button('Clear bake', () => store.command({ op: 'path.bakeClear' }), {
    'data-clear-bake': String(object), title: 'Discard all baked tables. Drawn paths and the recording stay.'
  });
  const updateAuto = () => {
    const pass = store.telemetry['status.load']?.pathBake;
    const samples = pass?.passSamples ?? 0;
    const recorded = [3, 4].includes(pass?.passState) && samples >= 2;
    const usesRecording = pass?.bakeSource === 'recorded';
    const readyToBake = recorded && usesRecording && !['baking', 'baked', 'approximate'].includes(pass.state);
    const [recordLabel, recordTitle] = pass?.passState === 1
      ? ['Armed - Stop', 'Recording starts when the host plays, and you can press Stop to cancel.']
      : pass?.passState === 2
        ? [`Recording ${samples} - Stop`, 'The movement is being recorded as the project plays, so press Stop when the movement ends.']
        : recorded
          ? [`Recorded ${samples} - Capture again`, readyToBake
            ? `${samples} samples ready: press Bake path to compute the tail or Capture again to replace this capture.`
            : `${samples} samples kept. Bake source shows what Bake path will use.`]
          : ['Capture DAW pass for Bake', recordHelp];
    const statesBlock = isSceneStatesBakePaused(store.state, store.telemetry);
    const motionBlocks = motionEnabled(store.state) && ![1, 2].includes(pass?.passState);
    const recordBlocked = motionBlocks || (statesBlock && ![1, 2].includes(pass?.passState));
    recordButton.textContent = recordLabel;
    recordButton.disabled = recordBlocked;
    recordButton.title = statesBlock && ![1, 2].includes(pass?.passState)
      ? BAKE_PAUSED_REASON
      : motionBlocks ? 'Turn off Motion to capture a DAW pass for Bake. Motion follows the movement live and bypasses baked tables.' : recordTitle;
    clearRecording.disabled = !recorded && ![1, 2].includes(pass?.passState);
    recordingNote.textContent = pass?.recordingNote || '';
    recordingNote.hidden = !pass?.recordingNote;
  };
  const statesBakeNote = element('small', { className: 'note path-states-bake-note', hidden: true, text: `${BAKE_PAUSED_STATUS} · ${BAKE_PAUSED_REASON}.` });
  const updateBakeStatus = () => {
    const pass = store.telemetry['status.load']?.pathBake;
    const statesBlock = isSceneStatesBakePaused(store.state, store.telemetry);
    const samples = pass?.passSamples ?? 0;
    const recorded = [3, 4].includes(pass?.passState) && samples >= 2;
    const usesRecording = pass?.bakeSource === 'recorded';
    const readyToBake = !statesBlock && recorded && usesRecording && !['baking', 'baked', 'approximate'].includes(pass.state);
    const v = pathBakeView(pass, bakeStatusObject, { bakePaused: statesBlock });
    bakeStatus.textContent = readyToBake ? `${v.text} · ${afterStop}` : v.text;
    bakeStatus.classList.toggle('warn', v.warn || readyToBake);
    bakeStatus.title = statesBlock ? BAKE_PAUSED_REASON : '';
    statesBakeNote.hidden = !statesBlock;
    bakeSource.textContent = `Bake source: ${bakeSourceText(pass)}`;
    const creativeNow = (store.state.parameters?.values?.mode ?? 0) >= 0.5;
    const endlessBypass = hasPath && p.enabled && p.closed && p.endless;
    const wanderBypass = creativeNow && hasPath && p.enabled && !!p.wander?.enabled;
    bakeButton.classList.toggle('warn', !!v.warn && !statesBlock);
    bakeButton.textContent = v.label;
    bakeButton.disabled = (statesBlock || motionEnabled(store.state) || endlessBypass || wanderBypass) && !v.running;
    bakeButton.title = bakeButton.disabled
      ? (statesBlock ? BAKE_PAUSED_REASON
        : motionEnabled(store.state) ? 'Turn off Motion to bake the path.'
        : endlessBypass && wanderBypass ? 'Turn off Endless and Path wander to bake the path.'
        : endlessBypass ? 'Turn off Endless to bake the path.'
        : 'Turn off Path wander (or switch to Physical) to bake the path.')
      : v.running ? 'Stop the current bake.' : `${bakeHelp} ${drawnFlow} ${automationFlow}`;
  };
  updateAuto();
  updateBakeStatus();
  const bakeRow = (caption, controls) => element('div', { className: 'path-bake-row' }, [
    caption ? element('small', { className: 'path-bake-caption' }, [caption]) : null,
    element('div', { className: 'path-bake-buttons' }, controls)
  ]);
  let bakeNodes = [];
  const motionBakeNote = () => {
    const creativeNow = (store.state.parameters?.values?.mode ?? 0) >= 0.5;
    const endlessBypass = hasPath && p.enabled && p.closed && p.endless;
    const wanderBypass = creativeNow && hasPath && p.enabled && !!p.wander?.enabled;
    if (motionEnabled(store.state)) return element('small', { className: 'note', text: 'Motion bypasses baked tables.' });
    if (endlessBypass && wanderBypass) return element('small', { className: 'note path-endless-bake-note', text: 'Endless and Path wander bypass baked tables.' });
    if (endlessBypass) return element('small', { className: 'note path-endless-bake-note', text: 'Endless bypasses baked tables.' });
    if (wanderBypass) return element('small', { className: 'note path-wander-bake-note', text: 'Path wander bypasses baked tables.' });
    return null;
  };
  if (collapsible) {
    const bakeWrap = element('div', { className: 'path-bake-actions path-bake-sub' }, [
      bakeRow(null, [recordButton, clearRecording]),
      recordingNote,
      bakeRow(null, [bakeButton, clearButton]),
      statesBakeNote, motionBakeNote(), bakeSource, bakeStatus
    ]);
    bakeWrap.dispose = store.subscribe(({ reason }) => { if (['status.load', 'snapshot', 'patch'].includes(reason)) { updateAuto(); updateBakeStatus(); } });
    bakeNodes = [
      accordionSection(store, 'main.path.bake', {
        title: element('span', { className: 'path-bake-caption', text: 'Bake late tail' }),
        defaultOpen: true,
        nested: true,
        nodes: [bakeWrap]
      })
    ].filter(Boolean);
  } else {
    const bakeActions = element('div', { className: 'path-bake-actions' }, [
      bakeRow('Bake late tail', [recordButton, clearRecording]),
      bakeRow(null, [bakeButton, clearButton]),
      statesBakeNote, motionBakeNote(), bakeSource, recordingNote, bakeStatus
    ]);
    bakeActions.dispose = store.subscribe(({ reason }) => {
      if (['status.load', 'snapshot', 'patch'].includes(reason)) { updateAuto(); updateBakeStatus(); }
    });
    bakeNodes = [bakeActions];
  }
  if (!hasPath) { block.append(...bakeNodes); return [block]; }
  const flags = element('div', { className: 'path-flags' }, [
    ['enabled', 'Enabled', 'Follow this path during playback'],
    ['closed', 'Closed', 'Loop back from the last point to the first'],
    ['smooth', 'Smooth', 'Smooth centripetal curve through the points']
  ].map(([key, label, title]) => check(label, !!p[key], value => store.command({ op: 'path.setFlags', object, [key]: value }), { title })));
  const curGroup = Number.isInteger(p.group) && p.group >= 0 ? p.group : -1;
  const groupOpts = [[-1, 'Independent'], ...Array.from({ length: 8 }, (_, g) => [g, `Group ${g + 1}`])];
  if (curGroup >= 8) groupOpts.push([curGroup, `Group ${curGroup + 1}`]);
  const allPaths = store.state.document.paths || [];
  const driver = pathGroupDriver(allPaths, object);
  const members = curGroup >= 0 ? pathGroupMembers(allPaths, curGroup) : [];
  const objLabel = o => o === 32 ? 'Listener' : (store.state.document.sources[o]?.name || `Source ${o + 1}`);
  const groupRow = row('Coupling', select('Coupling group', groupOpts, curGroup, val => store.command({ op: 'path.setFlags', object, group: Number(val) }), { 'data-path-group': String(object) }));
  let groupNote = null;
  if (curGroup >= 0) {
    const text = !p.enabled ? `Group ${curGroup + 1} · enable path to couple`
      : members.length <= 1 ? `Group ${curGroup + 1} · assign another path to couple`
      : driver === object ? `Drives Group ${curGroup + 1}: ${members.map(objLabel).join(', ')}`
      : `Driven by ${objLabel(driver)} (Group ${curGroup + 1})`;
    groupNote = element('small', { className: 'note path-group-note', text });
  }
  const posLabel = driver !== object ? `${objLabel(driver)} Position` : (members.length > 1 ? `Position (Group ${curGroup + 1})` : 'Position');

  const creativeMode = (store.state.parameters?.values?.mode ?? 0) >= 0.5;
  const lfo = normalizeLfo(p.lfo);
  const wrapTooltip = 'Modulates path Position around its base value. Closed paths wrap around [0, 100%); open paths clamp at 0% and 100%. Active in Creative mode only.';
  const lfoCmd = patch => ({ op: 'path.setLfo', object, lfo: normalizeLfo({ ...lfo, ...patch }) });
  const lfoEnableChk = check('Path LFO', lfo.enabled, enabled => store.command(lfoCmd({ enabled })), {
    disabled: !creativeMode,
    'aria-label': 'Enable path LFO',
    title: driver === object ? wrapTooltip : `${wrapTooltip} The group follows ${objLabel(driver)}'s LFO.`,
    'aria-description': driver === object ? wrapTooltip : `${wrapTooltip} The group follows ${objLabel(driver)}'s LFO.`
  });
  const lfoShapeSel = select('LFO shape', LFO_SHAPES.map(s => [s.id, s.label]), lfo.shape, shape => store.command(lfoCmd({ shape })), {
    disabled: !creativeMode,
    title: 'Oscillator waveform'
  });
  const lfoDisposers = [() => lfoShapeSel.dispose?.()];
  const rateSlider = txSlider({
    store,
    label: 'LFO rate',
    txLabel: 'Edit path LFO rate',
    value: Math.max(0.05, Math.min(8, lfo.rateHz || 0.5)),
    min: 0.05,
    max: 8,
    step: 0.05,
    unit: 'Hz',
    disabled: !creativeMode,
    title: 'LFO frequency (0.05–8 Hz)',
    getCommitCmd: rateHz => lfoCmd({ rateHz })
  });
  const readBasePos01 = () => Math.max(0, Math.min(1, Number(store.state.parameters?.values?.[pathId(driver)] ?? 0)));
  let previewDepthPct = Math.round(lfo.depth * 100);
  const swingValEl = element('span', { className: 'path-lfo-swing' });
  const warnEl = element('small', {
    className: 'note path-lfo-warn',
    text: 'LFO crosses the path boundary.',
    title: 'Open paths clamp at the ends. Closed paths wrap.',
    'aria-description': 'Open paths clamp at the ends. Closed paths wrap.'
  });
  let keepBtn = null;
  const refreshSwingUi = (depthPct = previewDepthPct) => {
    previewDepthPct = Math.max(0, Math.min(100, Number(depthPct) || 0));
    const sw = computePathLfoSwing(readBasePos01(), previewDepthPct / 100, !!p.closed);
    const warns = previewDepthPct > 1e-6 && sw.leavesEnds;
    swingValEl.textContent = sw.text;
    swingValEl.classList.toggle('warn', warns);
    warnEl.hidden = !warns;
    if (keepBtn) keepBtn.hidden = !warns;
    return sw;
  };
  keepBtn = button('Keep inside path', () => {
    const sw = computePathLfoSwing(readBasePos01(), previewDepthPct / 100, !!p.closed);
    store.command(lfoCmd({ depth: sw.safeDepth }));
  }, {
    className: 'path-lfo-keep-btn',
    disabled: !creativeMode,
    'aria-label': 'Clamp LFO depth to keep swing inside path 0 to 100 percent',
    'data-focus-key': `path-lfo-keep-${object}`,
    title: 'Clamp depth so Position ± depth stays inside 0–100 %'
  });

  const depthSlider = txSlider({
    store,
    label: 'LFO depth',
    txLabel: 'Edit path LFO depth',
    value: previewDepthPct,
    min: 0,
    max: 100,
    step: 1,
    unit: '%',
    disabled: !creativeMode,
    title: wrapTooltip,
    onPreview: pct => refreshSwingUi(pct),
    getCommitCmd: depthPct => lfoCmd({ depth: Number((depthPct / 100).toFixed(4)) })
  });
  const phaseSlider = txSlider({
    store,
    label: 'LFO phase',
    txLabel: 'Edit path LFO phase',
    value: Math.round(lfo.phaseDeg),
    min: 0,
    max: 360,
    step: 1,
    unit: '°',
    disabled: !creativeMode,
    title: 'Initial LFO phase (0–360°)',
    getCommitCmd: phaseDeg => lfoCmd({ phaseDeg })
  });
  refreshSwingUi(previewDepthPct);
  lfoDisposers.push(
    () => rateSlider.dispose?.(),
    () => depthSlider.dispose?.(),
    () => phaseSlider.dispose?.(),
    store.subscribe(({ reason }) => {
      if (reason === 'parameters') refreshSwingUi(previewDepthPct);
      else if (reason === 'patch' || reason === 'snapshot') {
        const curLfo = normalizeLfo(store.state?.document?.paths?.[object]?.lfo);
        refreshSwingUi(Math.round(curLfo.depth * 100));
      }
    })
  );

  const lfoBlock = element('div', { className: `path-lfo${creativeMode ? '' : ' is-physical'}`, title: wrapTooltip }, [
    element('div', { className: 'path-lfo-head' }, [
      ...(collapsible ? [] : [element('span', { className: 'path-lfo-title', text: 'Path LFO' })]),
      element('span', { className: `path-lfo-hint${creativeMode ? '' : ' warning'}`, text: 'Creative mode only' })
    ]),
    element('div', { className: 'path-lfo-top' }, [lfoEnableChk, lfoShapeSel]),
    element('div', { className: 'path-lfo-sliders' }, [rateSlider, depthSlider, phaseSlider]),
    element('div', { className: 'path-lfo-swing-row' }, [swingValEl, keepBtn]),
    warnEl
  ]);
  lfoBlock.dispose = () => lfoDisposers.forEach(fn => fn?.());

  const wander = normalizeWander(p.wander);
  const wanderTooltip = 'Deterministic smooth random transverse deviation across the path (horizontal & vertical). Creative mode only.';
  const wanderCmd = patch => ({ op: 'path.setWander', object, wander: normalizeWander({ ...wander, ...patch }) });
  const wanderEnableChk = check('Path wander', wander.enabled, enabled => store.command(wanderCmd({ enabled })), {
    disabled: !creativeMode,
    'aria-label': 'Enable path wander',
    'data-path-wander': String(object),
    title: wanderTooltip
  });
  const reseedBtn = button(`Reseed #${wander.seed}`, () => {
    const nextSeed = 1 + ((Math.floor(Math.random() * 999998) + wander.seed) % 999999);
    store.command(wanderCmd({ seed: nextSeed === wander.seed ? (wander.seed % 999999) + 1 : nextSeed }));
  }, {
    className: 'path-wander-reseed',
    disabled: !creativeMode,
    'aria-label': 'Reseed path wander',
    'data-path-wander-reseed': String(object),
    title: `Generate new deterministic seed (current #${wander.seed})`
  });
  const wanderReadoutEl = element('div', { className: 'path-wander-readout' });
  let previewWander = { ...wander };
  const refreshWanderReadout = (patch = {}) => {
    previewWander = { ...previewWander, ...patch };
    const corrS = previewWander.rateHz > 0 ? 1 / previewWander.rateHz : 0;
    const hText = `±${previewWander.ampHorizM.toFixed(2)} m H`;
    const vText = previewWander.horizOnly ? 'Z off' : `±${previewWander.ampVertM.toFixed(2)} m V`;
    const lapText = p.closed && p.endless && (p.endlessPeriodS ?? 8) > 0
      ? ` (~${(corrS / (p.endlessPeriodS ?? 8)).toFixed(2)} lap)`
      : '';
    wanderReadoutEl.textContent = `${hText} · ${vText} · corr ${corrS.toFixed(2)} s${lapText}`;
  };
  const wanderHorizSlider = txSlider({
    store,
    label: 'Horiz amp',
    txLabel: 'Edit path wander horizontal amplitude',
    value: Math.min(10, wander.ampHorizM),
    min: 0,
    max: 10,
    step: 0.05,
    unit: 'm',
    disabled: !creativeMode,
    title: 'Horizontal transverse RMS amplitude (m)',
    onPreview: ampHorizM => refreshWanderReadout({ ampHorizM }),
    getCommitCmd: ampHorizM => wanderCmd({ ampHorizM: Number(ampHorizM.toFixed(3)) })
  });
  const wanderVertSlider = txSlider({
    store,
    label: 'Vert amp',
    txLabel: 'Edit path wander vertical amplitude',
    value: Math.min(5, wander.ampVertM),
    min: 0,
    max: 5,
    step: 0.05,
    unit: 'm',
    disabled: !creativeMode || wander.horizOnly,
    title: 'Vertical (Z) RMS amplitude (m)',
    onPreview: ampVertM => refreshWanderReadout({ ampVertM }),
    getCommitCmd: ampVertM => wanderCmd({ ampVertM: Number(ampVertM.toFixed(3)) })
  });
  const wanderRateSlider = txSlider({
    store,
    label: 'Wander rate',
    txLabel: 'Edit path wander rate',
    value: wander.rateHz,
    min: 0.05,
    max: 8,
    step: 0.05,
    unit: 'Hz',
    disabled: !creativeMode,
    title: 'Correlation node rate (0.05–8 Hz; lower = slower drift)',
    onPreview: rateHz => refreshWanderReadout({ rateHz }),
    getCommitCmd: rateHz => wanderCmd({ rateHz: Number(rateHz.toFixed(3)) })
  });
  const wanderSmoothSlider = txSlider({
    store,
    label: 'Smoothness',
    txLabel: 'Edit path wander smoothness',
    value: Math.round(wander.smoothness * 100),
    min: 0,
    max: 100,
    step: 1,
    unit: '%',
    disabled: !creativeMode,
    title: 'Spline smoothness (0% C1 Catmull-Rom → 100% C2 cubic B-spline)',
    getCommitCmd: pct => wanderCmd({ smoothness: Number((pct / 100).toFixed(3)) })
  });
  const pinEndsChk = check('Pin ends', wander.pinEnds, pinEnds => store.command(wanderCmd({ pinEnds })), {
    disabled: !creativeMode || !!p.closed,
    'aria-label': 'Pin path wander ends',
    title: p.closed ? 'Open paths only (closed paths interpolate continuously across closure)' : 'Taper wander offset to zero at path start and end'
  });
  const horizOnlyChk = check('Horiz only', wander.horizOnly, horizOnly => store.command(wanderCmd({ horizOnly })), {
    disabled: !creativeMode,
    'aria-label': 'Horizontal only path wander',
    title: 'Disable vertical Z displacement while preserving Vert amp setting'
  });
  refreshWanderReadout();
  const wanderBlock = element('div', { className: `path-lfo path-wander${creativeMode ? '' : ' is-physical'}`, title: wanderTooltip }, [
    element('div', { className: 'path-lfo-head' }, [
      ...(collapsible ? [] : [element('span', { className: 'path-lfo-title', text: 'Path wander' })]),
      element('span', { className: `path-lfo-hint${creativeMode ? '' : ' warning'}`, text: 'Creative mode only' })
    ]),
    element('div', { className: 'path-wander-top' }, [wanderEnableChk, reseedBtn]),
    element('div', { className: 'path-lfo-sliders' }, [wanderHorizSlider, wanderVertSlider, wanderRateSlider, wanderSmoothSlider]),
    element('div', { className: 'path-wander-flags' }, [pinEndsChk, horizOnlyChk]),
    wanderReadoutEl
  ]);
  wanderBlock.dispose = () => {
    wanderHorizSlider.dispose?.();
    wanderVertSlider.dispose?.();
    wanderRateSlider.dispose?.();
    wanderSmoothSlider.dispose?.();
  };

  if (!collapsible) block.append(flags, groupRow, ...(groupNote ? [groupNote] : []), param(pathId(driver), { label: posLabel }));
  else block.append(flags, param(pathId(driver), { label: posLabel }));

  const curStart = p.start ?? 0, curEnd = p.end ?? 100;
  const startField = numericField('Path start %', curStart, 0, 99.99, 0.5, raw => {
    const start = Number(Math.max(0, Math.min(curEnd - MIN_WINDOW_GAP, raw)).toFixed(4));
    store.command({ op: 'path.setFlags', object, start });
  });
  const endField = numericField('Path end %', curEnd, 0.01, 100, 0.5, raw => {
    const end = Number(Math.max(curStart + MIN_WINDOW_GAP, Math.min(100, raw)).toFixed(4));
    store.command({ op: 'path.setFlags', object, end });
  });
  const windowRow = element('div', { className: 'path-window' }, [
    element('label', { className: 'path-window-field' }, [element('span', { text: 'Start %' }), startField]),
    element('label', { className: 'path-window-field' }, [element('span', { text: 'End %' }), endField])
  ]);
  block.append(windowRow);

  if (p.closed) {
    const lapsField = numericField('Path laps', p.laps ?? 1, 1, 64, 1, laps => store.command({ op: 'path.setFlags', object, laps: Math.round(laps) }));
    if (p.endless) {
      lapsField.disabled = true;
      lapsField.setAttribute('aria-disabled', 'true');
      lapsField.title = 'Endless: position is driven by transport';
    }
    block.append(Object.assign(row('Laps', lapsField), {
      className: `row path-laps${p.endless ? ' is-disabled locked' : ''}`,
      title: p.endless ? 'Endless: position is driven by transport' : 'Number of circuits across the movement window'
    }));
    const isEndless = !!p.endless;
    const periodS = Number.isFinite(p.endlessPeriodS) && p.endlessPeriodS >= 0.25 ? p.endlessPeriodS : 8;
    const totalLen = compilePath(p).length;
    const speedMps = totalLen > 0 && periodS > 0 ? Number((totalLen / periodS).toFixed(2)) : 0;
    const endlessChk = check('Endless (∞)', isEndless, endless => {
      store.command({
        op: 'path.setFlags',
        object,
        endless,
        ...(endless && !Number.isFinite(p.endlessPeriodS) ? { endlessPeriodS: 8 } : {})
      });
    }, {
      'aria-label': 'Endless loop',
      'data-path-endless': String(object),
      title: 'Circulate continuously at constant speed while transport runs, starting at Position (no lap count)'
    });
    endlessChk.classList.add('path-endless-check');
    const endlessRow = element('div', { className: 'path-endless-row', title: 'Endless closed-loop circulation' }, [endlessChk]);
    if (isEndless) {
      const periodField = numericField('Endless period, s', Number(periodS.toFixed(2)), 0.25, 3600, 0.5, rawP => {
        const nextP = Number(Math.max(0.25, Math.min(3600, rawP)).toFixed(4));
        store.command({ op: 'path.setFlags', object, endlessPeriodS: nextP });
      });
      const speedField = numericField('Endless speed, m/s', speedMps, 0.01, 200, 0.1, rawV => {
        if (!(rawV > 0) || !(totalLen > 0)) return;
        const nextP = Number(Math.max(0.25, Math.min(3600, totalLen / rawV)).toFixed(4));
        store.command({ op: 'path.setFlags', object, endlessPeriodS: nextP });
      });
      endlessRow.append(
        element('label', { className: 'path-window-field path-endless-field', title: 'Seconds per lap (0.25–3600 s)' }, [element('span', { text: 'Period s' }), periodField]),
        element('label', { className: 'path-window-field path-endless-field', title: 'Constant circulation speed along path (m/s)' }, [element('span', { text: 'm/s' }), speedField])
      );
    }
    block.append(endlessRow);
    block.append(element('small', {
      className: 'note path-lap-note',
      text: isEndless
        ? `Endless: 1 lap per ${Number(periodS.toFixed(2))} s (${speedMps.toFixed(2)} m/s) from Position while transport runs`
        : 'Timing shapes overall progress before laps repeat'
    }));
  }

  if (collapsible) {
    const shapeLabel = LFO_SHAPES.find(s => s.id === lfo.shape)?.label || lfo.shape;
    const couplingNode = accordionSection(store, 'main.path.coupling', {
      title: 'Coupling / group',
      hint: curGroup >= 0 ? `Group ${curGroup + 1}` : '',
      defaultOpen: true,
      nested: true,
      nodes: [groupRow, ...(groupNote ? [groupNote] : [])]
    });
    const lfoNode = accordionSection(store, 'main.path.lfo', {
      title: 'Path LFO',
      hint: lfo.enabled ? shapeLabel : 'Off',
      defaultOpen: lfo.enabled,
      nested: true,
      nodes: [lfoBlock]
    });
    const wanderHint = !wander.enabled ? 'Off'
      : wander.horizOnly ? `±${wander.ampHorizM.toFixed(2)} m H`
      : `±${wander.ampHorizM.toFixed(2)}/${wander.ampVertM.toFixed(2)} m`;
    const wanderNode = accordionSection(store, 'main.path.wander', {
      title: 'Path wander',
      hint: wanderHint,
      defaultOpen: wander.enabled,
      nested: true,
      nodes: [wanderBlock]
    });
    block.append(...[couplingNode, lfoNode, wanderNode, ...bakeNodes].filter(Boolean));
  } else {
    block.append(lfoBlock, wanderBlock, ...bakeNodes);
  }

  let selectionPanel = null;  // timing box / hint: BELOW the point list so the rows never shift with the selection
  if (selectedPt >= 0 && selectedPt < p.points.length) {
    const compiled = compilePath(p);
    const pinnedStart = selectedPt === 0;
    const pinnedEnd = !p.closed && selectedPt === p.points.length - 1;
    const isPinned = pinnedStart || pinnedEnd;
    const rawTime = p.times?.[selectedPt];
    const isAuto = !isPinned && (rawTime === null || rawTime === undefined);
    const computedTime = compiled.computedTimes[selectedPt] ?? (pinnedEnd ? 100 : 0);
    const autoText = `auto (${Number(computedTime.toFixed(1))}%)`;
    const displayTime = isPinned ? (pinnedStart ? '0 (pinned)' : '100 (pinned)') : isAuto ? autoText : String(Number(rawTime.toFixed(3)));
    const timeInput = element('input', {
      type: 'text',
      className: 'readout path-pt-time-input',
      value: displayTime,
      placeholder: isAuto ? autoText : '0..100',
      disabled: isPinned,
      'aria-label': `Point ${selectedPt + 1} time %`,
      'data-focus-key': `path-pt-time-${object}-${selectedPt}`,
      title: isPinned ? 'First and open-last points are pinned to 0 / 100 % — use Path Start / End' : 'Set time % within window (clamped between neighbours), or clear for auto'
    });
    let timeCommitted = false;
    const submitTime = () => {
      if (isPinned || timeCommitted) return;
      timeCommitted = true;
      const raw = timeInput.value.trim();
      if (!raw || /^auto\b/i.test(raw)) {
        if (!isAuto) store.command({ op: 'path.setPointTiming', object, index: selectedPt, time: null });
        else timeInput.value = autoText;
        return;
      }
      const num = Number(raw.replace(/%/g, '').trim());
      if (!Number.isFinite(num)) { timeInput.value = displayTime; return; }
      const clamped = Number(clampPointTime(p, selectedPt, num).toFixed(4));
      timeInput.value = String(Number(clamped.toFixed(3)));
      if (isAuto || Math.abs(clamped - rawTime) > 1e-6)
        store.command({ op: 'path.setPointTiming', object, index: selectedPt, time: clamped });
    };
    timeInput.addEventListener('focus', () => {
      if (isPinned) return;
      timeCommitted = false;
      if (isAuto) timeInput.value = '';
      else timeInput.select();
    });
    timeInput.addEventListener('input', () => { timeCommitted = false; });
    timeInput.addEventListener('change', submitTime);
    timeInput.addEventListener('keydown', e => {
      if (e.key === 'Enter') { e.preventDefault(); submitTime(); timeInput.blur(); }
      if (e.key === 'Escape') { e.preventDefault(); timeCommitted = true; timeInput.value = displayTime; timeInput.blur(); }
    });
    timeInput.addEventListener('blur', () => {
      if (isPinned) return;
      if (isAuto && !timeInput.value.trim()) timeInput.value = autoText;
    });
    const autoBtn = button('Auto', () => store.command({ op: 'path.setPointTiming', object, index: selectedPt, time: null }), {
      className: 'path-pt-auto',
      disabled: isPinned || isAuto,
      'aria-label': 'Clear point time to auto',
      title: 'Reset point time to automatic arc-length interpolation'
    });
    const timingBox = element('div', { className: 'path-pt-timing', 'data-selected-point': String(selectedPt) }, [
      element('div', { className: 'path-pt-timing-head' }, [
        element('span', { text: `Point ${selectedPt + 1} timing` }),
        element('small', { text: isPinned ? 'Pinned' : isPointKey(p, selectedPt) ? 'Key' : 'Auto' })
      ]),
      element('div', { className: 'row' }, [
        element('span', { text: 'Time %' }),
        element('div', { className: 'path-pt-time-ctrl' }, [timeInput, autoBtn])
      ])
    ]);
    if (!pinnedEnd) {
      const curEase = p.easings?.[selectedPt] || 'linear';
      timingBox.append(row('Key easing', select('Point key easing', [
        ['linear', 'Linear'],
        ['easeIn', 'Ease in'],
        ['easeOut', 'Ease out'],
        ['easeInOut', 'Ease in-out']
      ], curEase, easing => {
        if (isAuto) {
          if (easing === 'linear') return;
          const time = Number(clampPointTime(p, selectedPt, computedTime).toFixed(4));
          store.command({ op: 'path.setPointTiming', object, index: selectedPt, time, easing });
        } else {
          store.command({ op: 'path.setPointTiming', object, index: selectedPt, easing });
        }
      }, { 'data-path-easing': String(selectedPt), ...(isAuto ? {
        title: 'Setting an easing makes this point a key at its current time.',
        'aria-description': 'Setting an easing makes this point a key at its current time.'
      } : {}) })));
    } else {
      timingBox.append(element('small', { className: 'note path-pt-ease-note', text: 'End of path: no easing' }));
    }
    selectionPanel = timingBox;
  } else {
    selectionPanel = null;
  }

  const pointHint = 'Select a point here or in the viewport to edit its time and easing.';
  const ptsList = element('div', { className: 'path-points', role: 'group', 'aria-label': 'Path points',
    title: pointHint, 'aria-description': pointHint });
  const arPts = sceneAutomationRange(store.state.document.scene);
  p.points.forEach((point, index) => {
    const latestPt = () => store.state.document.paths?.[object]?.points?.[index] || point;
    const xField = numericField(`Path point ${index + 1} X, m`, point[0], Math.min(arPts.xM[0], point[0]), Math.max(arPts.xM[1], point[0]), 0.01, x => {
      const cur = latestPt();
      store.command({ op: 'path.movePoint', object, index, point: [x, cur[1], cur[2]] });
    });
    const yField = numericField(`Path point ${index + 1} Y, m`, point[1], Math.min(arPts.yM[0], point[1]), Math.max(arPts.yM[1], point[1]), 0.01, y => {
      const cur = latestPt();
      store.command({ op: 'path.movePoint', object, index, point: [cur[0], y, cur[2]] });
    });
    const zField = numericField(`Path point ${index + 1} Z, m`, point[2], Math.min(arPts.zM[0], point[2]), Math.max(arPts.zM[1], point[2]), 0.01, z => {
      const cur = latestPt();
      store.command({ op: 'path.movePoint', object, index, point: [cur[0], cur[1], z] });
    });
    const coord = (axis, field) => element('label', { className: 'path-pt-coord', title: `Pt ${index + 1} ${axis}, m` }, [
      element('i', { className: 'path-pt-axis', text: axis }),
      field
    ]);
    const delBtn = button('×', () => store.command({ op: 'path.removePoint', object, index }), {
      className: 'path-pt-del',
      disabled: p.points.length <= 2,
      'aria-label': `Delete path point ${index + 1}`,
      title: p.points.length <= 2 ? 'A path needs at least 2 points — use Clear path' : `Remove point ${index + 1}`
    });
    const ptTime = p.times?.[index];
    const badge = (ptTime !== null && ptTime !== undefined)
      ? element('small', { className: 'path-pt-badge', text: ` @ ${Number(ptTime.toFixed(1))}%` })
      : null;
    ptsList.append(element('div', {
      className: `row path-pt-row${selectedPt === index ? ' is-selected-point' : ''}`,
      'data-point-index': String(index),
      onclick: e => { if (!e.target.closest('input,button')) store.setView({ pathPoint: { object, index, point } }); }
    }, [
      element('div', { className: 'path-pt-head' }, [
        element('span', { className: 'path-pt-label' }, [`Pt ${index + 1}`, ...(badge ? [badge] : [])]),
        delBtn
      ]),
      element('div', { className: 'path-pt-coords' }, [
        coord('X', xField),
        coord('Y', yField),
        coord('Z', zField)
      ])
    ]));
  });
  const defaultPointsOpen = p.points.length <= 8;
  const savedPointsOpen = store.view.pathPointsOpen?.[object];
  let isPointsOpen = typeof savedPointsOpen === 'boolean' ? savedPointsOpen : defaultPointsOpen;
  const ptsToggleBtn = element('button', {
    type: 'button',
    className: 'acc-head acc-nested-head path-points-toggle',
    'aria-expanded': String(isPointsOpen),
    'aria-label': `Path points (${p.points.length})`,
    'data-path-points-toggle': String(object),
    title: isPointsOpen ? 'Collapse XYZ point list' : 'Expand XYZ point list'
  }, [
    element('span', { className: 'acc-chevron', 'aria-hidden': 'true', text: isPointsOpen ? '▾' : '▸' }),
    element('span', { className: 'acc-title', text: `Points (${p.points.length})` }),
    element('small', { className: 'acc-hint', text: `${compilePath(p).length.toFixed(2)} m` })
  ]);
  const ptsBody = element('div', {
    className: 'acc-body path-points-body',
    hidden: !isPointsOpen
  }, [ptsList, ...(selectionPanel ? [selectionPanel] : [])]);
  const ptsSection = element('div', {
    className: `acc-section acc-nested path-points-section${isPointsOpen ? ' is-open' : ' is-collapsed'}`,
    'data-path-points-section': String(object),
    'data-points-count': String(p.points.length)
  }, [ptsToggleBtn, ptsBody]);
  ptsToggleBtn.addEventListener('click', () => {
    isPointsOpen = !isPointsOpen;
    store.view.pathPointsOpen = { ...(store.view.pathPointsOpen || {}), [object]: isPointsOpen };
    ptsSection.classList.toggle('is-open', isPointsOpen);
    ptsSection.classList.toggle('is-collapsed', !isPointsOpen);
    ptsToggleBtn.setAttribute('aria-expanded', String(isPointsOpen));
    ptsToggleBtn.title = isPointsOpen ? 'Collapse XYZ point list' : 'Expand XYZ point list';
    const chev = ptsToggleBtn.querySelector('.acc-chevron');
    if (chev) chev.textContent = isPointsOpen ? '▾' : '▸';
    ptsBody.hidden = !isPointsOpen;
  });
  block.append(ptsSection);
  return [block];
}
