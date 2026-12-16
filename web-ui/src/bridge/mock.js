import { clone, loadContract } from './contract.js';
import { canonical } from './parameters.js';
import { applyMutation, validateModel, updateEffective, updateHost, updateStemWarnings, reject, isDefaultAutomationRange, syncDescriptorsWithRange, expandRangeWithPoint, sanitiseAutomationRange, withPortalModules } from './mock-model.js';
import { computeModulationTelemetry, resolveModulatedPoseState, simulateMidiOut, driverMeta, isGlobalTarget, hasValidReference } from '../components/modulation-model.js';
import { computeZoneOccupancy } from '../state/trigger-zones.js';
import { makeSyntheticEnergy } from '../viewport/energy-layer.js';
import { mockClutterEvent, mockClutterSignature } from './mock-clutter.js';
import { BAKE_PAUSED_REASON, STATE_CATALOG_PRESETS, evaluateStateAxis, sceneHasStateOverrides } from '../state/scene-states.js';
export const FIXTURES = ['default-physical', 'legacy-creative', 'small-room', 'large-hall', 'energy-result', 'error-resync', 'zones-creative', 'zones-midi-creative', 'spatial-routing', 'direct-occlusion', 'portal-out-targets', 'directivity-amount', 'rig-walk', 'scene-states', 'listener-follow'];
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const SOURCES_LAYOUT_KEY = 'verbroom.sourcesLayout';
export async function createMockBridge(options = {}) {
  const read = options.read || (async name => {
    const response = await fetch(new URL(`../../fixtures/${name}.json`, import.meta.url));
    if (!response.ok) throw new Error(`Cannot read fixture ${name}`); return response.json();
  });
  const validator = options.validator || await loadContract();
  const data = new Map(await Promise.all(['parameters.default', ...FIXTURES.map(n => n.startsWith('energy') || n.startsWith('error') ? n : `snapshot.${n}`)].map(async n => [n, await read(n)])));
  data.forEach((value, key) => validator.assert(value, key === 'parameters.default' ? 'fixture-parameters' : 'fixture'));
  const descriptors = data.get('parameters.default').descriptors, listeners = new Set(), parameterListeners = new Set();
  let nextPortalId = 1;
  const featureOverrides = { ...(options.features || {}) };
  const audit = [], resources = new Map(), history = [], redo = [], seen = new Map(), timers = new Set(), gestures = new Set();
  let state, selected = 'default-physical', sessionId = 'editor-mock', generation = 0, job = null, tx = null, closed = false, seq = 0, meterToken = 0, targetToken = 0, tailSubscribed = false, tailTimer = null;
  let clientContractMinor = 6, sceneStatesStatusOverride = null;
  const latency = options.delayMs ?? 35;
  const emptyBake=()=>({state:'notBaked',object:-1,name:'',percent:0,reason:'',done:0,total:0,workers:0,paths:[]});
  const enabledPaths=doc=>(doc.paths||[]).map((path,object)=>({path,object})).filter(x=>x.path?.enabled&&x.path.points.length>=2);
  const pathGroupDriver=(paths,object)=>{const p=paths?.[object],g=p?.group??-1;if(g<0||!p?.enabled||(p.points?.length??0)<2)return object;for(let o=0;o<32;o++)if(paths[o]?.enabled&&paths[o].points?.length>=2&&(paths[o].group??-1)===g)return o;return object;};
  let bakeStatus=emptyBake(),bakeToken=0,bakeOrigin='none';
  let motionToken = 0;
  let modTickTimer = null, modEpochMs = Date.now(), lastModSig = '';
  const mockMidiMemory = [];  // V04e: per-route state of the emulated MIDI out indicator
  let mockTransport = { playing: true, samplePos: 48000, timeSec: 1.0, sampleRate: 48000 };
  const hasAnyEndlessPath = () => (state?.document?.paths || []).some(p => p?.enabled && p?.closed && p?.endless && (p.points?.length ?? 0) >= 2);
  const transportFields = () => hasAnyEndlessPath() ? { transport: { ...mockTransport } } : {};
  function bakeInput() {
    const enabled=enabledPaths(state.document);
    const paths=state.document.paths || [];
    const moving=new Set(enabled.map(({object})=>object));
    const listener=paths[32];
    const listenerActive=moving.has(32);
    const groupOf=({object,path})=>(path.group??-1)>=0?1000+path.group:object;
    const groups=new Set(enabled.map(groupOf));
    const followsMoving=path=>path?.lookAt&&!path.lookPos&&moving.has(path.lookTarget);
    const conflict=enabled.find(({object,path})=>followsMoving(path)&&path.lookTarget!==object
      && ((path.group??-1)<0||path.group!==paths[path.lookTarget]?.group));
    const listenerRides=!listenerActive&&followsMoving(listener);
    const drawn=enabled.length>0&&!conflict&&(!(listenerActive||listenerRides)||groups.size===1);
    const hasRecording=[3,4].includes(bakeStatus.passState)&&bakeStatus.passSamples>=2;
    return {enabled,groups,listenerActive,listenerRides,conflict,drawn,hasRecording};
  }
  function bakeFields(input) {
    const {enabled,groups,drawn,hasRecording}=input;
    const group=enabled[0]?.path.group??-1;
    return {
      bakeSource:drawn?'drawn':hasRecording?'recorded':'none',
      ...(drawn&&groups.size===1&&group>=0?{bakeSourceGroup:group+1}:{}),
      ...(drawn&&hasRecording?{recordingNote:'Recording kept, not used: drawn paths are baked instead. Press Discard if you do not need it.'}:{})
    };
  }
  const hasActiveModLfo = () => {
    const paths = state?.document?.paths || [];
    if ((state?.parameters?.values?.mode ?? 0) < 0.5) return false;
    return paths.some((p, o) => {
      if (!p?.enabled || (p.points?.length ?? 0) < 2) return false;
      const drv = pathGroupDriver(paths, o);
      const lfo = paths[drv]?.lfo;
      return !!(lfo?.enabled && lfo.depth > 0);
    });
  };
  const modFields = () => {
    const routes = state?.document?.modulation?.routes;
    if (!routes?.length) return {};
    const elapsed = (Date.now() - modEpochMs) / 1000;
    const t = computeModulationTelemetry(state, elapsed);
    // V04e: emulated MIDI out indicator (count + last message), same rules as the processor's generator.
    if (routes.some(r => r?.midi && r.midi.mode !== 'off')) {
      const playing = transportFields()?.transport?.playing !== false;
      const midi = simulateMidiOut(routes, t.routes.map((w, i) => ({ ...w, active: w.active && playing, norm: t.previews[i]?.norm ?? 0 })), mockMidiMemory);
      return { modulation: { routes: t.routes.map((w, i) => midi[i] ? { ...w, midi: midi[i] } : w) } };
    }
    return { modulation: { routes: t.routes } };
  };
  // V04c: zone occupancy from the current (mock) poses; stateless (no hysteresis / sweep, which only the processor has).
  const zoneFields = () => {
    const zones = state?.document?.zones;
    if (!zones?.length) return {};
    const pose = resolveModulatedPoseState(state, (Date.now() - modEpochMs) / 1000, { includeLfo: true });
    return { zones: { occupancy: computeZoneOccupancy(zones, pose.values, state.document.sources.length) } };
  };
  function bakeEvent(overrides = {}) {
    statusEvent({ pathBake: { ...bakeStatus, ...bakeFields(bakeInput()), ...overrides } });
  }
  function mockSelectedKey(st, effX) {
    const ax = st?.document?.scene?.stateAxes?.[0];
    if (!ax || !Array.isArray(ax.keys) || !ax.keys.length) return null;
    if (st.document?.motionTail) return 0;
    const ev = evaluateStateAxis(ax, effX);
    if (!ev) return 0;
    return ev.weightB > ev.weightA ? ev.keyB.index : ev.keyA.index;
  }
  function syncSceneStates(st) {
    if (!st) return;
    if (clientContractMinor < 6) {
      delete st.sceneState;
      if (st.load) delete st.load.sceneStates;
      if (st.document?.scene) delete st.document.scene.stateAxes;
      return;
    }
    const vals = Array.isArray(st.sceneState?.values) && st.sceneState.values.length === 4
      ? st.sceneState.values.map(v => Math.max(0, Math.min(1, Number(v) || 0))) : [0, 0, 0, 0];
    let delta0 = 0;
    const routes = st.document?.modulation?.routes || [];
    if ((st.parameters?.values?.mode ?? 0) >= 0.5 && routes.some(r => r.target === 'sceneState' && r.enabled)) {
      const tel = computeModulationTelemetry(st, (Date.now() - modEpochMs) / 1000);
      routes.forEach((r, i) => {
        if (r.target === 'sceneState' && tel.routes[i]?.active) delta0 += tel.routes[i].value;
      });
    }
    const effs = vals.slice();
    effs[0] = Math.max(0, Math.min(1, vals[0] + delta0));
    st.sceneState = { values: vals, effective: effs };
    if (sceneStatesStatusOverride) {
      st.load.sceneStates = clone(sceneStatesStatusOverride);
      return;
    }
    const axes = st.document?.scene?.stateAxes;
    if (!Array.isArray(axes) || !axes.length) {
      st.load.sceneStates = {
        phase: 'ready', keys: [], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0,
        selectedKey: null, x: effs[0], values: vals.slice(), effective: effs.slice()
      };
    } else {
      st.load.sceneStates = {
        phase: 'ready',
        keys: axes[0].keys.map(k => ({ index: k.index, state: 'ready' })),
        motionTailFixed: !!st.document?.motionTail,
        bakePaused: sceneHasStateOverrides(st),
        extraMemoryMB: Math.round((axes[0].keys.length - 1) * 12 * 10) / 10,
        selectedKey: mockSelectedKey(st, effs[0]),
        x: effs[0],
        values: vals.slice(),
        effective: effs.slice()
      };
    }
  }
  function statusEvent(extra = {}) {
    syncSceneStates(state);
    event({ event: 'status.load', ...state.load, sceneSerial: state.sceneSerial || '0', loadSerial: state.loadSerial || '0',
      rebuilding: false, pathBake: { ...bakeStatus, ...bakeFields(bakeInput()) }, ...transportFields(), ...modFields(), ...zoneFields(), ...extra });
  }
  function prepareMotion(next) {
    const token = ++motionToken;
    if (!next.document.motionTail) {
      delete next.load.motionTail;
      next.load.tailCurrent = true;
      return;
    }
    next.load.motionTail = 'preparing';
    next.load.tailCurrent = false;
    later(() => {
      if (token !== motionToken) return;
      state.load.motionTail = 'ready';
      state.load.tailCurrent = true;
      statusEvent();
    }, 750);
  }
  function emitModIfChanged(force = false) {
    const mf = modFields(), zf = zoneFields();
    const sig = (mf.modulation ? JSON.stringify(mf.modulation) : '') + (zf.zones ? JSON.stringify(zf.zones) : '');
    if (!force && sig === lastModSig) return;
    lastModSig = sig;
    if (!closed && state) bakeEvent();
  }
  function scheduleModTick() {
    if (modTickTimer) { clearTimeout(modTickTimer); timers.delete(modTickTimer); modTickTimer = null; }
    if (closed || !(state?.document?.modulation?.routes?.length || state?.document?.zones?.length) || !hasActiveModLfo()) return;
    const gen = generation;
    const id = setTimeout(() => {
      timers.delete(id);
      if (modTickTimer === id) modTickTimer = null;
      if (closed || generation !== gen) return;
      emitModIfChanged(true);
      scheduleModTick();
    }, 100);
    modTickTimer = id; timers.add(id);
  }
  function emit(kind, payload, requestId) {
    const message = { schemaVersion: 1, sessionId, kind, ...(requestId ? { requestId } : {}), payload: clone(payload) };
    validator.assert(message); audit.push({ direction: 'in', message: clone(message) });
    if (audit.length > 4096) audit.splice(0, audit.length - 4096);
    listeners.forEach(fn => fn(message)); return message;
  }
  function event(payload) { return emit('event', payload); }
  function later(fn, ms) {
    const gen = generation; const id = setTimeout(() => { timers.delete(id); if (!closed && generation === gen) fn(); }, ms); timers.add(id);
  }
  function scheduleTail(ms = 30) {
    if (!tailSubscribed || closed) return;
    if (tailTimer) { clearTimeout(tailTimer); timers.delete(tailTimer); tailTimer = null; }
    const gen = generation;
    const id = setTimeout(() => { timers.delete(id); if (tailTimer === id) tailTimer = null; if (!closed && generation === gen) bridge.emitSyntheticTail(); }, ms);
    tailTimer = id; timers.add(id);
  }
  function stopJobs() { timers.forEach(clearTimeout); timers.clear(); tailTimer = null; modTickTimer = null; modEpochMs = Date.now(); lastModSig = ''; job = null; meterToken++; }
  function restorePortals(next, edit) {
    const inverse = { portalsBefore: clone(next.document.portals ?? []), undoLabel: edit.undoLabel };
    if (edit.portalsBefore.length) next.document.portals = edit.portalsBefore;
    else delete next.document.portals;
    return inverse;
  }
  function restoreSceneStates(next, edit) {
    const inverse = {
      sceneStatesBefore: clone(next.document.scene.stateAxes ?? []),
      sceneMaterialsBefore: clone(next.document.scene.materials),
      undoLabel: edit.undoLabel
    };
    next.document.scene.materials = clone(edit.sceneMaterialsBefore);
    if (edit.sceneStatesBefore.length) next.document.scene.stateAxes = clone(edit.sceneStatesBefore);
    else delete next.document.scene.stateAxes;
    syncSceneStates(next);
    return inverse;
  }
  function historyEvent() { event({event:'history.changed',canUndo:history.length>0,undoDepth:history.length,canRedo:redo.length>0,undoLabel:history.length ? (history.at(-1).undoLabel || 'Scene edit') : '',redoLabel:redo.at(-1)?.undoLabel || ''}); }
  let clutterSignature = null;
  let mockUpdate = null;
  let slotA = null, slotB = null, activeSlot = 'A';
  function buildMockUpdateEvent(override) {
    const currentVersion = String(state?.capabilities?.pluginVersion || '0.7.5');
    if (!override) {
      return {
        event: 'status.update',
        state: 'upToDate',
        currentVersion,
        latestVersion: currentVersion,
        checkedAtEpochS: Math.floor(Date.now() / 1000),
      };
    }
    const payload = {
      event: 'status.update',
      state: override.state || 'idle',
      currentVersion,
    };
    if (override.latestVersion) payload.latestVersion = String(override.latestVersion);
    if (override.url) payload.url = String(override.url);
    if (Array.isArray(override.notes)) {
      const cleanNotes = override.notes.map(s => String(s || '').trim()).filter(Boolean).slice(0, 6);
      if (cleanNotes.length) payload.notes = cleanNotes;
    }
    if (Number.isInteger(override.checkedAtEpochS) && override.checkedAtEpochS >= 0) payload.checkedAtEpochS = override.checkedAtEpochS;
    if (override.error) payload.error = String(override.error);
    return payload;
  }
  function clutterEvent(force = false) { const signature = mockClutterSignature(state); if (force || signature !== clutterSignature) { clutterSignature = signature; event(mockClutterEvent(state)); } }
  function snapshot() { const mf = modFields(); lastModSig = mf.modulation ? JSON.stringify(mf.modulation) : ''; const result = emit('snapshot', state); historyEvent(); clutterEvent(); bakeEvent(); scheduleModTick(); return result; }
  function fresh(name, keepPreferences = false, keepComparison = false) {
    const old = state; generation++; stopJobs(); bakeToken++;bakeStatus=emptyBake();bakeOrigin='none';tx = null; gestures.clear(); history.length = 0; redo.length = 0; seen.clear(); resources.clear(); selected = name;
    clutterSignature = null;
    if (!keepComparison) { slotA = null; slotB = null; activeSlot = 'A'; }
    const fixture = data.get(name === 'error-resync' ? name : `snapshot.${name === 'energy-result' ? 'default-physical' : name}`);
    state = clone(fixture.messages.find(m => m.kind === 'snapshot').payload); state.parameters.descriptors = clone(descriptors);for(const d of descriptors.parameters)state.parameters.values[d.id] ??= d.default;syncDescriptorsWithRange(state);
    state.capabilities = state.capabilities || {};
    state.capabilities.features = state.capabilities.features || {};
    state.capabilities.features['colours.source'] = { available: true, status: 'available' };
    state.capabilities.features['tail.motion'] = { available: true, status: 'available' };
    if (clientContractMinor < 7) {  // 1.6 profile hides Listener links: the source stays a static source
      (state.document.paths || []).forEach((p, o) => { if (p?.follow?.target === 32) state.document.paths[o] = { points: [], enabled: true, closed: false, smooth: false, orient: !!p.orient, laps: 1 }; });
      delete state.capabilities.features['path.followListener'];
    }
    state.capabilities.contractMinor = Math.min(7, clientContractMinor);
    if (clientContractMinor >= 7) state.capabilities.features['path.followListener'] ??= { available: true, status: 'available', note: 'Contract 1.7: sources follow the Listener path (frame path | listener), path.unlinkAll' };
    state.capabilities.features['portals.modules'] ??= { available: true, status: 'available', note: 'Preview: FX portal modules Echo and Dispersion, contract 1.4' };
    state.capabilities.features['orientation.resetAzimuth'] ??= { available: true, status: 'available', note: 'Preview: path.setFlags resetAzimuth is one undo step with the Azimuth / Yaw parameter, contract 1.5' };
    if (clientContractMinor >= 6) {
      state.capabilities.features['scene.states'] ??= {
        available: true,
        status: 'preview',
        limits: { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 },
        note: 'Preview: discrete scene material states (1 state control, up to 3 keys, up to 32 overrides per key, 256 MB state memory budget), contract 1.6'
      };
    } else {
      delete state.capabilities.features['scene.states'];
    }
    if (state.document.portals) state.document.portals = state.document.portals.map(withPortalModules);
    for (const [key, feature] of Object.entries(featureOverrides)) {
      if (key === 'scene.states' && clientContractMinor < 6) continue;
      state.capabilities.features[key] = clone(feature);
    }
    state.capabilities.features['modulation.spatialRouting'] = { available: true, status: 'available' };
    state.capabilities.features['ab.compare'] = { available: true, status: 'available' };
    state.limits = state.limits || {};
    state.limits.maxClutterUi = 100;
    state.document.editorFlags = state.document.editorFlags || {};
    state.document.editorFlags.ecoMode ??= 'full';
    state.comparison = { active: activeSlot, populated: { A: !!slotA, B: !!slotB } };
    if (keepPreferences && old) state.preferences = clone(old.preferences || {});
    try {
      const layout = globalThis.localStorage?.getItem(SOURCES_LAYOUT_KEY);
      if (layout === 'rows' || layout === 'strips') (state.preferences ??= {}).sourcesLayout = layout;
    } catch { /* storage unavailable */ }
    if (name === 'error-resync') state.revision = '43';
    updateStemWarnings(state);
    syncSceneStates(state);
    validateModel(state, validator);
  }
  function change(next, requestId, paths = ['document', 'host', 'parameters', 'preferences'], editedPathObject = null, { preserveBake = false, updateCpuMode = false } = {}) {
    if (!updateCpuMode) next.document.editorFlags.ecoMode = state.document.editorFlags.ecoMode;
    // Compare the acoustic document without the format choices. This also keeps
    // a bake current when output-only changes are undone.
    const acousticDocument = ({ output, scene, modulation, paths, motionTail, editorFlags, ...document }) => {
      const { ambisonicsNormalization, ambisonicsLevelDb, dryFoldDown, ...receivers } = output;
      const { automationRange, stateAxes, ...sceneRest } = scene || {};
      const acousticPaths = Array.isArray(paths)
        ? paths.map(p => { if (!p || typeof p !== 'object' || (!('lfo' in p) && !('wander' in p))) return p; const { lfo, wander, ...rest } = p; return rest; })
        : paths;
      return { ...document, scene: sceneRest, output: receivers, ...(acousticPaths !== undefined ? { paths: acousticPaths } : {}) };
    };
    const posMoved = ['s', 'l'].some(p => Object.keys(next.parameters?.values || {}).some(k => /^(?:s\d+|l)[xyz]$/.test(k) && next.parameters.values[k] !== state.parameters.values[k]));
    const acousticChange = !preserveBake && (posMoved || JSON.stringify(acousticDocument(next.document)) !== JSON.stringify(acousticDocument(state.document)));
    const motionChanged = next.document.motionTail !== state.document.motionTail;
    const motionPrepare = motionChanged || (next.document.motionTail &&
      JSON.stringify([next.document.scene, next.document.tail]) !== JSON.stringify([state.document.scene, state.document.tail]));
    if (motionPrepare) {
      prepareMotion(next);
      if (motionChanged && next.document.motionTail && bakeStatus.state === 'baking') {
        bakeToken++;
        bakeStatus = { ...bakeStatus, state: 'cancelled', percent: 0, reason: 'Cancelled' };
      }
    }
    const bakeInvalid=acousticChange&&(['baking','baked','approximate'].includes(bakeStatus.state)||(Array.isArray(bakeStatus.paths)&&bakeStatus.paths.some(x=>['baking','baked','approximate'].includes(x.state))));
    const oldPaths=state.document?.paths;
    const fromRevision = state.revision; next.revision = (BigInt(fromRevision) + 1n).toString();
    syncSceneStates(next);
    validateModel(next, validator); state = next;
    const ops = paths.filter(key => state[key] !== undefined).map(key => ({ op: 'replace', path: `/${key}`, value: clone(state[key]) }));
    emit('patch', { fromRevision, toRevision: state.revision, originRequestId: requestId, ops });
    clutterEvent();
    if(bakeInvalid){
      bakeToken++;
      const msg='Room, quality or path changed - bake again';
      let updatedPaths=bakeStatus.paths||[];
      if(Number.isInteger(editedPathObject)&&updatedPaths.length){
        const oldG=oldPaths?.[editedPathObject]?.group??-1;
        const newG=next.document?.paths?.[editedPathObject]?.group??-1;
        updatedPaths=updatedPaths.map(item=>(item.object===editedPathObject||(oldG>=0&&item.group===oldG)||(newG>=0&&item.group===newG))?{...item,state:'outdated',percent:0,reason:msg}:item);
      }else if(updatedPaths.length){
        updatedPaths=updatedPaths.map(item=>({...item,state:'outdated',percent:0,reason:msg}));
      }
      bakeStatus={...bakeStatus,state:'outdated',percent:0,reason:msg,paths:updatedPaths};
    }
    if(motionPrepare||bakeInvalid||JSON.stringify(oldPaths)!==JSON.stringify(next.document?.paths)) bakeEvent();
    else emitModIfChanged();
    scheduleModTick();
    return state.revision;
  }
  function replayEnergy() {
    data.get('energy-result').messages.forEach((m, index) => later(() => {
      if (m.payload.result) resources.set(m.payload.result.blob.fullUrl, makeSyntheticEnergy(m.payload.result));
      if (m.payload.event === 'analysis.result') job = null;
      event(m.payload);
    }, 80 + index * 180));
  }
  function relay(values = state.parameters.values, effective = state.parameters.effective) {
    validator.assert(values, 'parameters', 'Values'); validator.assert(effective, 'parameters', 'Effective');
    const message = { values: clone(values), effective: clone(effective) };
    audit.push({ direction: 'relay-in', message }); parameterListeners.forEach(fn => fn(message));
  }
  function paramDesc(id) { return (state?.parameters?.descriptors?.parameters || descriptors.parameters).find(p => p.id === id); }
  function parameterAction(type, id, value) {
    if (!state || closed) throw new Error('Bridge is not ready');
    const d = paramDesc(id); if (!d) throw new Error('Unknown parameter');
    if (type === 'begin') { if (gestures.has(id)) throw new Error(`Gesture already open: ${id}`); gestures.add(id); }
    if (type === 'change') {
      if (!gestures.has(id)) throw new Error(`Change outside gesture: ${id}`);
      if (canonical(d, value) !== value) throw new Error(`Noncanonical parameter value: ${id}`);
      state.parameters.values[id] = value; updateEffective(state); relay();
      if ((state.document?.modulation?.routes?.length || state.document?.zones?.length) && (/^(?:s\d+|l)(?:x|y|z|az|path)$/.test(id) || id === 'mode')) { emitModIfChanged(); scheduleModTick(); }
      if (job?.resultId) event({ event: 'analysis.stale', resultId: job.resultId, stale: true });
      if (['size', 'absorption', 'decayLow', 'decayMid', 'decayHigh', 'mode'].includes(id)) scheduleTail(15);
    }
    if (type === 'end') gestures.delete(id);
    audit.push({ direction: 'relay-out', message: { type, id, ...(value !== undefined ? { value } : {}) } });
  }
  const bridge = {
    mode: 'mock', validator, audit,
    get selectedFixture() { return selected; },
    subscribe(fn) { listeners.add(fn); return () => listeners.delete(fn); },
    parameters: { subscribe(fn) { parameterListeners.add(fn); return () => parameterListeners.delete(fn); },
      begin: id => parameterAction('begin', id), change: (id, value) => parameterAction('change', id, value), end: id => parameterAction('end', id) },
    async send(message) {
      const portalOp = message.kind === 'command' && /^portal\.(create|set|delete)$/.test(message.payload?.op);
      if (!portalOp) validator.assert(message);
      audit.push({ direction: 'out', message: clone(message) });
      if (closed) throw new Error('Bridge disposed');
      sessionId = message.sessionId; const gen = generation;
      if (!(message.transactionId && message.payload?.op === 'path.set')) await delay(latency);
      else await delay(0);
      if (gen !== generation) return null;
      if (message.kind === 'hello') {
        const wantMinor = Number.isInteger(message.payload?.contractMinor) ? Math.max(0, Math.min(7, message.payload.contractMinor)) : 6;
        const minorChanged = wantMinor !== clientContractMinor;
        clientContractMinor = wantMinor;
        if (!state || minorChanged) fresh(selected);
        const result = snapshot();
        if (mockUpdate) event(buildMockUpdateEvent(mockUpdate));
        if (selected === 'energy-result') replayEnergy();
        return result;
      }
      if (message.kind !== 'command') throw new Error('Only hello / command messages may be sent');
      if (seen.has(message.requestId)) return clone(seen.get(message.requestId));
      const p = message.payload, op = p.op;
      try {
        if (portalOp) {
          const definition = { 'portal.create': 'PortalCreate', 'portal.set': 'PortalSet', 'portal.delete': 'PortalDelete' }[op];
          const [problem] = validator.errors(p, 'command', definition);
          if (problem) {
            const [path, reason] = problem.split(': ');
            const field = path.slice(2).split('[')[0] || /^(?:unexpected|required) (\w+)$/.exec(reason)?.[1];
            reject('invalid', problem, field);
          }
          validator.assert(message);
        }
        if (message.baseRevision && message.baseRevision !== state.revision) reject('staleRevision', 'Mock rejected an obsolete revision; requesting a fresh snapshot');
        const ack = extra => emit('ack', { requestId: message.requestId, revision: state.revision, status: 'accepted', ...extra }, message.requestId);
        let result;
        if(op==='path.recordPass'||op==='path.recordStop'||op==='path.recordClear'){
          if(op==='path.recordPass'){
            if (state.load?.sceneStates?.bakePaused) reject('notReady', BAKE_PAUSED_REASON);
            const outdated=bakeOrigin==='recorded'&&['baking','baked','approximate'].includes(bakeStatus.state);
            if(outdated)bakeToken++;
            bakeStatus={...bakeStatus,...(outdated?{state:'outdated',percent:0,reason:'Room, quality or recorded pass changed - bake again'}:{}),passState:1,passSamples:0};
          }else if(op==='path.recordClear'){
            if(bakeOrigin==='recorded'){
              bakeToken++;bakeStatus=emptyBake();bakeOrigin='none';
            }
            bakeStatus={...bakeStatus,passState:0,passSamples:0};
          }else if([1,2].includes(bakeStatus.passState)){
            const samples=bakeStatus.passSamples??0;
            bakeStatus={...bakeStatus,passState:samples>=2?3:0,passSamples:samples>=2?samples:0};
          }
          bakeEvent();result=ack();
        }
        else if(op==='path.bakeClear'){
          bakeToken++;bakeOrigin='none';bakeStatus={...emptyBake(),passState:bakeStatus.passState??0,passSamples:bakeStatus.passSamples??0};bakeEvent();result=ack();
        }
        else if(op==='path.bake'||op==='path.bakeCancel'){
          if (op === 'path.bake' && state.load?.sceneStates?.bakePaused) reject('notReady', BAKE_PAUSED_REASON);
          if (op === 'path.bake' && state.document.motionTail) reject('notReady', 'Turn off Motion to bake the path');
          const token=++bakeToken;
          const keepPass={passState:bakeStatus.passState??0,passSamples:bakeStatus.passSamples??0};
          if(op==='path.bakeCancel'){bakeStatus={...bakeStatus,...keepPass,state:'cancelled',percent:0,reason:'Cancelled',paths:(bakeStatus.paths||[]).map(x=>x.state==='baking'?{...x,state:'cancelled',percent:0,reason:'Cancelled'}:x)};bakeEvent();}
          else{
            const {enabled,groups,listenerActive,listenerRides,conflict,drawn,hasRecording}=bakeInput();
            const object=enabled.length===1?enabled[0].object:-1;
            if(!drawn&&!hasRecording){
              const lGrp=state.document.paths?.[32]?.group??-1;
              const reason=enabled.length===0?'Enable a path or record a pass before baking':conflict||listenerRides?'Look at target moves independently: put both paths in one Group or record a pass':(listenerActive&&lGrp<0?'Cannot bake uncoupled moving listener with sources - assign them to one Group or record a pass':'Cannot bake uncoupled paths alongside a moving listener - couple all moving paths in one Group or record a pass');
              bakeOrigin='none';
              bakeStatus={...emptyBake(),...keepPass,state:'blocked',object,reason,paths:enabled.map(x=>({object:x.object,group:Number.isInteger(x.path.group)?x.path.group:-1,drivenBy:pathGroupDriver(state.document.paths,x.object),state:'blocked',percent:0,reason,done:0,total:0}))};
              bakeEvent();
            }else{
              const recordedMode=!drawn;
              bakeOrigin=recordedMode?'recorded':'drawn';
              const g0=enabled[0]?.path.group??-1;
              const name=recordedMode?'Recorded pass':(enabled.length===1?(object===32?'Listener':state.document.sources[object]?.name||`Source ${object+1}`):(groups.size===1&&g0>=0?`Group ${g0+1} (${enabled.length} paths)`:`${enabled.length} paths`));
              const totalStations=64*Math.max(1,recordedMode?1:groups.size);
              const items=enabled.map(x=>({object:x.object,group:Number.isInteger(x.path.group)?x.path.group:-1,drivenBy:pathGroupDriver(state.document.paths,x.object),state:'baking',percent:0,reason:'Tracing stations',done:0,total:64}));
              bakeStatus={...keepPass,state:'baking',object:recordedMode?-1:object,name,percent:0,reason:'Tracing stations',done:0,total:totalStations,workers:27,paths:items};
              bakeEvent();
              [15,45,72,100].forEach((percent,i)=>later(()=>{
                if(token!==bakeToken)return;
                const st=percent===100?'baked':'baking';
                const r=percent===100?'':percent<45?'Tracing stations':'Refining path';
                bakeStatus={...bakeStatus,state:st,percent,done:Math.round(percent*totalStations/100),reason:r,paths:bakeStatus.paths.map(x=>({...x,state:st,percent,done:Math.round(percent*.64),reason:r}))};
                bakeEvent();
              },(i+1)*(options.bakeDurationMs??1200)/4));
            }
          }
          result=ack();
        }
        else if (op === 'transaction.begin') { if (tx) reject('invalid', 'Another transaction is active'); if (!message.transactionId) reject('invalid', 'Transaction ID required'); tx = { id: message.transactionId, label: p.label, initial: clone(state), changed: false, commands: [] }; result = ack(); }
        else if (op === 'transaction.commit' || op === 'transaction.cancel') {
          if (!tx || tx.id !== message.transactionId) reject('invalid', 'Transaction not active');
          if (op === 'transaction.cancel' && tx.changed) change(clone(tx.initial), message.requestId);
          if (op === 'transaction.commit' && tx.changed) {
            if (tx.commands.length && tx.commands.every(cmd => cmd.op.startsWith('portal.'))) {
              const portalsBefore = tx.initial.document.portals ?? [];
              if (JSON.stringify(portalsBefore) !== JSON.stringify(state.document.portals ?? [])) {
                redo.length = 0;
                history.push({ portalsBefore: clone(portalsBefore), undoLabel: tx.label });
              }
            } else if (tx.commands.length && tx.commands.every(cmd => cmd.op === 'path.setPointTiming' && cmd.object === tx.commands[0].object)) {
              const pathObject = tx.commands[0].object;
              const pathBefore = tx.initial.document.paths[pathObject];
              if (JSON.stringify(pathBefore) !== JSON.stringify(state.document.paths[pathObject])) {
                history.push({ pathObject, pathBefore: clone(pathBefore), undoLabel: tx.label, timingEdit: true });
              }
            } else {
              history.push({ transactionDocument: clone(tx.initial.document), undoLabel: tx.label });
            }
          }
          tx = null; result = ack();
        } else if (op === 'telemetry.subscribe') {
          const token = ++meterToken;
          result = ack();
          if (p.topics.includes('meters')) {
            const tick = () => {
              if (token !== meterToken) return;
              const { inputChannels, inputBuses, inputBusWidth } = state.host;
              const peaks = Array.from({ length: inputChannels }, (_, i) =>
                inputBuses[Math.floor(i / inputBusWidth)] ? 0.03 + 0.05 * (1 + Math.sin(seq / 8 + i)) : 0);
              event({ event: 'meters.input', seq: seq++, hostInputChannels: inputChannels, peaks });
              const outputChannels = Math.min(state.host.outputChannels, state.limits.maxOutputs);
              const outputs = Array.from({ length: outputChannels }, (_, ch) => 0.08 + 0.13 * (1 + Math.sin(seq / 9 + ch)));
              const busPeaks = state.host.stemBuses.map((enabled, bus) => {
                if (!enabled) return [];
                return bus === 0 ? outputs : outputs.map((_, ch) => 0.04 + 0.12 * (1 + Math.sin(seq / 10 + bus + ch)));
              });
              state.stemPeaks = busPeaks.map(peaks => Math.max(0, ...peaks));
              state.stemChannelPeaks = busPeaks.map(peaks =>
                state.host.outputChannels <= 2 ? [peaks[0] ?? 0, peaks[1] ?? 0] : [0, 0]);
              event({ event: 'meters.output', seq: seq++, outputChannels, peaks: outputs,
                rms: outputs.map(peak => peak * 0.65), clips: outputs.map(() => false), stemPeaks: state.stemPeaks, stemChannelPeaks: state.stemChannelPeaks });
              later(tick, 40);
            };
            later(tick, 40);
          }
          if (p.topics.includes('tail')) { tailSubscribed = true; later(() => bridge.emitSyntheticTail(), 70); }
        } else if (op === 'preferences.set' || op === 'session.setViewState') {
          const next = clone(state); next.preferences = next.preferences || {};
          if (op === 'session.setViewState') {
            if (JSON.stringify(p.viewState).length > state.limits.maxViewStateBytes) reject('invalid', 'View state is too large');
            next.preferences.sessionViewState = p.viewState;
          } else {
            const { editorFlags, ...preferences } = p.patch;
            if (preferences.sourcesLayout) {
              try { globalThis.localStorage?.setItem(SOURCES_LAYOUT_KEY, preferences.sourcesLayout); } catch { /* storage unavailable */ }
            }
            Object.assign(next.preferences, preferences); if (editorFlags) Object.assign(next.document.editorFlags, editorFlags);
          }
          change(next, message.requestId, ['preferences', 'document']); result = ack();
        } else if (op === 'editor.setFlags') {
          const next = clone(state);
          applyMutation(next, p);
          change(next, message.requestId, ['document'], null, { updateCpuMode: true });
          result = ack();
        } else if (op === 'analysis.start') {
          if (job?.running) reject('notReady', 'An analysis is already running');
          const id = `mock-job-${Date.now()}`, startRevision = state.revision;
          job = { id, running: true }; result = ack({ jobId: id });
          for (let i = 1; i <= 5; i++) later(() => {
            if (!job?.running || job.id !== id) return;
            event({ event: 'analysis.progress', jobId: id, state: 'running', progress: i / 5 });
            if (i === 5) {
              const descriptor = clone(data.get('energy-result').messages.find(m => m.payload.result).payload.result);
              const vertices = state.document.scene.walls.flatMap(w => [w.a, w.b]);
              const xs = vertices.map(v => v[0]), ys = vertices.map(v => v[1]);
              const width = Math.max(0.1, Math.max(1, ...xs) - Math.min(0, ...xs)), height = Math.max(0.1, Math.max(1, ...ys) - Math.min(0, ...ys));
              Object.assign(descriptor, { resultId: id, sceneRevision: startRevision, nx: Math.max(2, Math.ceil(p.resolution * width / Math.max(width, height))), ny: Math.max(2, Math.ceil(p.resolution * height / Math.max(width, height))), x0: Math.min(0, ...xs), y0: Math.min(0, ...ys), heightM: p.heightM, raysUsed: p.rays,
                options: { source: p.source, durationS: p.durationS, resolution: p.resolution, rays: p.rays, components: p.components, earlyDb: state.parameters.effective.earlyDb, tailDb: state.parameters.effective.tailDb } });
              descriptor.dx = width / descriptor.nx; descriptor.dy = height / descriptor.ny;
              const count = descriptor.nx * descriptor.ny, usable = p.heightM < state.document.scene.heightM || state.document.scene.ceilingMaterial === null;
              descriptor.validCells = usable ? count : 0;
              descriptor.blob = { layoutVersion: 1, fullUrl: `/analysis/${id}/full.bin`, bandUrlTemplate: `/analysis/${id}/band/{band}.bin`, maskByteLength: Math.ceil(count / 32) * 4, fullByteLength: Math.ceil(count / 32) * 4 + count * 84 };
              resources.set(descriptor.blob.fullUrl, makeSyntheticEnergy(descriptor, usable));
              job = { id, running: false, resultId: id }; event({ event: 'analysis.result', jobId: id, outcome: 'done', result: descriptor });
              if (state.revision !== startRevision) event({ event: 'analysis.stale', resultId: id, stale: true });
            }
          }, i * 140);
        } else if (op === 'analysis.cancel') { if (job?.running) { const id = job.id; job = null; event({ event: 'analysis.result', jobId: id, outcome: 'cancelled' }); } result = ack(); }
        else if (op === 'rt60.start') { const token = ++targetToken; result = ack({ jobId: 'mock-target' }); event({ event: 'status.rt60', state: 1, requestedS: p.targetS, achievedS: null }); later(() => { if (token === targetToken) event({ event: 'status.rt60', state: 3, requestedS: p.targetS, achievedS: null }); }, 400); }
        else if (op === 'rt60.cancel') { targetToken++; event({ event: 'status.rt60', state: 4 }); result = ack(); }
        else if (op === 'preset.load') {
          if (p.source !== 'builtin' || !/^\d$/.test(p.id || '') || Number(p.id) > 3) reject('ioError', 'Mock has only four fixture rooms; native FileChooser is not connected');
          const old = clone(state), name = FIXTURES[Number(p.id)]; fresh(name, true, true);
          state.document.output.dryFoldDown = true;
          delete state.preferences.sessionViewState;
          state.host = old.host;
          if (old.document.motionTail) {
            state.document.motionTail = true;
            prepareMotion(state);
          }
          if (old.document.editorFlags.keepRouting) {
            state.document.sources = old.document.sources; state.document.output = old.document.output;
            const localN = old.document.sources.length;
            const roomGlobalTargets = new Set(['earlyLevel', 'tailLevel', 'mix', 'portalLevel', 'sceneState']);
            const refOk = r => !driverMeta(r.driver).hasReference || hasValidReference(r, localN);
            const localRoutes = (old.document.modulation?.routes || []).filter(r =>
              refOk(r) && !roomGlobalTargets.has(r.target)
              && (r.object === 32 || (r.object >= 0 && r.object < localN))
              && (isGlobalTarget(r.target) || (r.targetObject < 0 && r.object < localN) || (r.targetObject >= 0 && r.targetObject < localN)));
            const presetGlobalRoutes = (state.document.modulation?.routes || []).filter(r =>
              refOk(r) && roomGlobalTargets.has(r.target) && (r.object === 32 || (r.object >= 0 && r.object < localN)));
            const mergedRoutes = [...localRoutes, ...presetGlobalRoutes].slice(0, 64);
            if (mergedRoutes.length) state.document.modulation = { routes: mergedRoutes };
            else delete state.document.modulation;
            const ar = state.document.scene.automationRange;
            if (ar && !isDefaultAutomationRange(ar)) {
              for (let i = 0; i < old.document.sources.length; i++) {
                expandRangeWithPoint(ar, old.parameters.values[`s${i + 1}x`], old.parameters.values[`s${i + 1}y`], old.parameters.values[`s${i + 1}z`]);
                for (const pt of old.document.paths?.[i]?.points || []) expandRangeWithPoint(ar, pt[0], pt[1], pt[2]);
              }
              expandRangeWithPoint(ar, old.parameters.values.lx, old.parameters.values.ly, old.parameters.values.lz);
              for (const pt of old.document.paths?.[32]?.points || []) expandRangeWithPoint(ar, pt[0], pt[1], pt[2]);
              state.document.scene.automationRange = sanitiseAutomationRange(ar);
              syncDescriptorsWithRange(state);
            }
          }
          state.document.editorFlags = { ...state.document.editorFlags, ...Object.fromEntries(['keepRouting', 'keepProcessing', 'ecoMode', 'inputMeters', 'mixerCompact', 'navLocked', 'outlinerVisible'].filter(k => k in old.document.editorFlags).map(k => [k, old.document.editorFlags[k]])) };
          updateHost(state); validateModel(state, validator);
          state.revision = (BigInt(old.revision) + 1n).toString(); event({ event: 'resync.required', reason: 'asyncLoad', currentRevision: state.revision }); snapshot(); scheduleTail(35); result = ack();
        } else if (op === 'catalogs.list') {
          const seenMat = new Set((state.document.scene.materials || []).map(m => m.name.toLowerCase()));
          const extraPresets = STATE_CATALOG_PRESETS
            .filter(m => !seenMat.has(m.name.toLowerCase()))
            .map(({ tags: _t, ...m }) => clone(m));
          result = ack(); event({event:'catalogs.list',requestId:message.requestId,materials:[...clone(state.document.scene.materials), ...extraPresets],builtinRooms:FIXTURES.slice(0,4).map((name,id)=>({id,name})),userPresets:[]});
        } else if (op === 'reflections.query') { result = ack(); event({event:'diagnostics.paths',revision:state.revision,sceneSerial:state.sceneSerial || '0',sourceIndex:p.sourceIndex,paths:[],truncated:false,stale:false,engineOrder:1,receiver:'listener-centre'}); }
        else if (op === 'app.openExternal') {
          const allowed = new Set(['ko-fi.com', 'send.monobank.ua', 'github.com', 'bodzijun.github.io']);
          const url = p?.url;
          const bad = typeof url !== 'string' || !url.startsWith('https://') || url.length > 512 || /[\u0000-\u0020\u007f\\<>"'`]/.test(url);
          const rest = bad ? '' : url.slice(8);
          const sep = rest.search(/[/?#]/);
          const host = sep >= 0 ? rest.slice(0, sep) : rest;
          if (bad || !host || /[@:[\]%,;]/.test(host) || !allowed.has(host.toLowerCase())) {
            reject('invalid', 'External URL is not in the allow-list');
          } else {
            result = ack();
          }
        } else if (op === 'app.checkUpdates') {
          result = ack();
          event(buildMockUpdateEvent(mockUpdate));
        }
        else if (['preset.list', 'preset.save', 'ir.export', 'source.loadDirectivityFile'].includes(op)) reject('ioError', 'Mock only: native library / dialogs / file export are not connected');
        else if (op === 'comparison.capture' || op === 'comparison.activate') {
          const slot = p.slot === 'B' ? 'B' : p.slot === 'A' ? 'A' : null;
          if (!slot) reject('invalid', 'slot must be "A" or "B"');
          const captureLive = () => ({ document: clone(state.document), parameters: clone(state.parameters), selected });
          const syncCmp = () => { state.comparison = { active: activeSlot, populated: { A: !!slotA, B: !!slotB } }; };
          if (op === 'comparison.capture') {
            const snap = captureLive();
            if (slot === 'A') slotA = snap; else slotB = snap;
            if (activeSlot === 'A' && !slotA) slotA = clone(snap);
            if (activeSlot === 'B' && !slotB) slotB = clone(snap);
            syncCmp();
            snapshot();
            result = ack({ changed: ['comparison'] });
          } else {
            if (slot === activeSlot) {
              result = ack({ status: 'noChange' });
            } else {
              const live = captureLive();
              if (activeSlot === 'A') slotA = live; else slotB = live;
              const dst = slot === 'A' ? slotA : slotB;
              if (!dst) {
                if (slot === 'A') slotA = clone(live); else slotB = clone(live);
                activeSlot = slot;
                syncCmp();
                snapshot();
                result = ack({ changed: ['comparison'] });
              } else {
                const keptFlags = Object.fromEntries(['keepRouting', 'keepProcessing', 'ecoMode', 'inputMeters', 'mixerCompact', 'navLocked', 'outlinerVisible']
                  .filter(k => k in (state.document.editorFlags || {})).map(k => [k, state.document.editorFlags[k]]));
                const rev = (BigInt(state.revision) + 1n).toString();
                state.document = clone(dst.document);
                state.document.editorFlags = { ...(state.document.editorFlags || {}), ...keptFlags };
                state.parameters = clone(dst.parameters);
                selected = dst.selected || selected;
                activeSlot = slot;
                history.length = 0; redo.length = 0; tx = null; clutterSignature = null;
                state.revision = rev;
                syncDescriptorsWithRange(state);
                updateHost(state);
                updateEffective(state);
                syncCmp();
                validateModel(state, validator);
                event({ event: 'resync.required', reason: 'structuralChange', currentRevision: state.revision });
                snapshot();
                scheduleTail(35);
                result = ack({ changed: ['comparison', 'document'] });
              }
            }
          }
        }
        else if (op === 'sceneStates.audition') {
          if (clientContractMinor < 6 || state.capabilities?.features?.['scene.states']?.available !== true) {
            reject('unsupported', 'Scene states require WebView contract 1.6 or newer.', 'op',
              clientContractMinor < 6 ? 'contract-minor-required' : 'feature-unavailable');
          }
          if (!Number.isFinite(p.x) || p.x < 0 || p.x > 1)
            reject('invalid', 'x must be within [0, 1]', 'x', 'state-key-pos-out-of-range');
          state.sceneState ??= { values: [0, 0, 0, 0], effective: [0, 0, 0, 0] };
          state.sceneState.values[0] = p.x;
          syncSceneStates(state);
          validateModel(state, validator);
          result = ack({ changed: ['sceneState'] });
          snapshot();
        }
        else if (op === 'history.redo') {
          if (!redo.length) reject('unsupported', 'No edit to redo');
          const next = clone(state), edit = redo.pop();
          const isSceneStates = 'sceneStatesBefore' in edit;
          if ('portalsBefore' in edit) {
            history.push(restorePortals(next, edit));
          } else if (isSceneStates) {
            history.push(restoreSceneStates(next, edit));
          } else if (edit.timingEdit) {
            history.push({ ...edit, pathBefore: clone(state.document.paths[edit.pathObject]) });
            next.document.paths[edit.pathObject] = edit.pathBefore;
          } else if ('pathObject' in edit && edit.paramsBefore) {
            history.push(edit);
            next.document.paths[edit.pathObject] = clone(edit.pathAfter);
            Object.assign(next.parameters.values, edit.paramsAfter);
            updateEffective(next);
          } else if (edit.rig) {  // R075-L2: Link to path steps (link / setFollow / unlink / unlinkAll / clear) redo as one document step
            history.push({ rig: true, transactionDocument: clone(state.document), transactionParams: clone(state.parameters.values), undoLabel: edit.undoLabel });
            next.document = edit.transactionDocument; next.parameters.values = edit.transactionParams; syncDescriptorsWithRange(next);
          } else if ('motionBefore' in edit) {
            history.push({ motionBefore: !!state.document.motionTail, undoLabel: edit.undoLabel });
            applyMutation(next, { op: 'tail.setMotion', enabled: edit.motionBefore });
          } else {
            history.push({ dryBefore: state.document.output.dryFoldDown, undoLabel: edit.undoLabel });
            applyMutation(next, { op: 'output.set', dryFoldDown: edit.dryBefore });
          }
          if (isSceneStates) {
            change(next, message.requestId, ['document', 'load', 'sceneState'], null, { preserveBake: true });
            bakeEvent();
          } else {
            change(next, message.requestId);
          }
          result = ack();
        }
        else if (op === 'history.undo') {
          if (!history.length) result = ack({ status: 'noChange' });
          else if ('portalsBefore' in history.at(-1)) {
            const next = clone(state);
            redo.push(restorePortals(next, history.pop()));
            change(next, message.requestId);
            result = ack();
          }
          else if ('sceneStatesBefore' in history.at(-1)) {
            const next = clone(state);
            redo.push(restoreSceneStates(next, history.pop()));
            change(next, message.requestId, ['document', 'load', 'sceneState'], null, { preserveBake: true });
            bakeEvent();
            result = ack();
          }
          else if (history.at(-1).timingEdit) {
            const next = clone(state), edit = history.pop();
            redo.push({ ...edit, pathBefore: clone(state.document.paths[edit.pathObject]) });
            next.document.paths[edit.pathObject] = edit.pathBefore;
            change(next, message.requestId);
            result = ack();
          }
          else if ('motionBefore' in history.at(-1)) {
            const next = clone(state);
            redo.push({ motionBefore: !!state.document.motionTail, undoLabel: 'Toggle Motion' });
            applyMutation(next, { op: 'tail.setMotion', enabled: history.pop().motionBefore });
            change(next, message.requestId);
            result = ack();
          }
          else if ('dryBefore' in history.at(-1)) {
            const next = clone(state), edit = history.pop();
            redo.push({ dryBefore: state.document.output.dryFoldDown, undoLabel: edit.undoLabel });
            applyMutation(next, { op: 'output.set', dryFoldDown: edit.dryBefore });
            change(next, message.requestId);
            result = ack();
          }
          else { const next = clone(state); const previous=history.pop(); if(!previous.paramsBefore) redo.length = 0; if('makeupBefore' in previous) next.parameters.values.makeup=previous.makeupBefore; else if('pathObject' in previous) {if(previous.paramsBefore){ /* R062: orientation step = path flags + Azimuth / Yaw, undone and redone together */ redo.push(previous); Object.assign(next.parameters.values, previous.paramsBefore); updateEffective(next);} next.document.paths[previous.pathObject]=clone(previous.pathBefore);} else if(previous.transactionDocument) { if(previous.rig)redo.push({rig:true,transactionDocument:clone(state.document),transactionParams:clone(state.parameters.values),undoLabel:previous.undoLabel}); next.document=previous.transactionDocument; if(previous.transactionParams) next.parameters.values=previous.transactionParams; syncDescriptorsWithRange(next); } else next.document.scene=previous; change(next, message.requestId); event({ event: 'resync.required', reason: 'undo', currentRevision: state.revision }); snapshot(); scheduleTail(35); result = ack(); }
        } else {
          if (message.transactionId && tx?.id !== message.transactionId) reject('invalid', 'Unknown transaction');
          const next = clone(state), materials = [
            ...[...data.values()].flatMap(f => f.messages?.find(m => m.kind === 'snapshot')?.payload.document.scene.materials || []),
            ...STATE_CATALOG_PRESETS.map(({ tags: _t, ...m }) => m)
          ];
          const commands = tx && message.transactionId ? [...tx.commands] : null;
          let details;
          const slot = commands ? (
            op === 'surface.translate'
              ? commands.findIndex(command => command.op === op && JSON.stringify(command.refs) === JSON.stringify(p.refs))
              : op === 'path.set'
                ? commands.findIndex(command => command.op === op && command.object === p.object)
                : -1
          ) : -1;
          if (slot >= 0) {
            // Match native keyRefs coalescing even if Alt or autoLink changes during the drag.
            commands[slot] = p;
            next.document = clone(tx.initial.document);
            next.parameters.values = clone(tx.initial.parameters.values);
            for (const command of commands) applyMutation(next, command, tx.initial, materials);
          } else {
            let command = p;
            if (op === 'portal.create' && !('id' in p)) {
              let id = Math.max(nextPortalId, 1 + Math.max(0, ...(state.document.portals ?? []).map(portal => portal.id)));
              const reserved = new Set((state.document.modulation?.routes ?? [])
                .filter(route => route.target === 'portalLevel').map(route => route.portalId));
              while (reserved.has(id)) ++id;
              command = { ...p, id };
            }
            details = applyMutation(next, command, tx?.initial || state, materials);
            commands?.push(command);
          }
          validateModel(next, validator);
          if (commands) tx.commands = commands;
          if (op === 'portal.create') nextPortalId = Math.max(nextPortalId, details.portalId + 1);
          const extra = op === 'scene.joinCorners' || (['zone.create', 'portal.create', 'sceneStates.addKey'].includes(op) && details) ? { details } : {};
          if (JSON.stringify(next) === JSON.stringify(state)) result = ack({ status: 'noChange', ...extra });
          else {
            if (!tx || !portalOp) redo.length = 0;
            if (!tx && portalOp) {
              const undoLabel = { 'portal.create': 'Create FX portal', 'portal.set': 'Edit portal', 'portal.delete': 'Delete portal' }[op];
              history.push({ portalsBefore: clone(state.document.portals ?? []), undoLabel });
            }
            if (!tx && op.startsWith('sceneStates.')) {
              const undoLabel = {
                'sceneStates.setAxis': 'Edit scene state control',
                'sceneStates.removeAxis': 'Remove scene states',
                'sceneStates.addKey': 'Add scene state key',
                'sceneStates.setKey': 'Edit scene state key',
                'sceneStates.removeKey': 'Remove scene state key',
                'sceneStates.setOverride': 'Edit scene state override'
              }[op] || 'Edit scene states';
              history.push({
                sceneStatesBefore: clone(state.document.scene.stateAxes ?? []),
                sceneMaterialsBefore: clone(state.document.scene.materials),
                undoLabel
              });
            }
            if (!tx && op === 'tail.setMotion') history.push({ motionBefore: !!state.document.motionTail, undoLabel: 'Toggle Motion' });
            const rigOp=op==='path.link'||op==='path.setFollow'||op==='path.unlink'||op==='path.unlinkAll'||(op==='path.clear'&&(state.document.paths||[]).some((q,i)=>i!==p.object&&q?.follow?.target===p.object));  // V04d: several paths change -> one document undo step
            if(!tx&&rigOp)history.push({rig:true,transactionDocument:clone(state.document),transactionParams:clone(state.parameters.values),undoLabel:op==='path.link'?(Array.isArray(p.objects)&&p.objects.length>1?`Link ${p.objects.length} sources to path`:'Link to path'):op==='path.setFollow'?('offset'in p?'Edit link offset':'frame'in p?'Change link frame':'target'in p?'Change link target':'Follow wander'):op==='path.unlink'?'Unlink path':op==='path.unlinkAll'?'Unlink all':'Clear path'});
            else if(!tx&&op.startsWith('path.'))history.push({pathObject:p.object,pathBefore:clone(state.document.paths?.[p.object]||{points:[],enabled:true,closed:false,smooth:false,orient:false,laps:1}), ...(op === 'path.setPointTiming' ? { timingEdit: true, undoLabel: 'Set point timing' } : {}), ...(op === 'path.setFlags' && p.resetAzimuth === true ? { pathAfter: clone(next.document.paths?.[p.object]), paramsBefore: { [p.object === 32 ? 'laz' : `s${p.object + 1}az`]: state.parameters.values[p.object === 32 ? 'laz' : `s${p.object + 1}az`] }, paramsAfter: { [p.object === 32 ? 'laz' : `s${p.object + 1}az`]: next.parameters.values[p.object === 32 ? 'laz' : `s${p.object + 1}az`] }, undoLabel: 'Orientation' } : {})});
            if (!tx && op === 'output.autoMakeup') history.push({makeupBefore:state.parameters.values.makeup});
            if (!tx && op === 'output.set') {
              history.push(Object.keys(p).length === 2 && 'dryFoldDown' in p
                ? { dryBefore: state.document.output.dryFoldDown, undoLabel: 'Output settings' }
                : { transactionDocument: clone(state.document), undoLabel: 'Output settings' });
            }
            if (!tx && op === 'source.setConfig') history.push({ transactionDocument: clone(state.document), undoLabel: 'color' in p ? 'Source colour' : 'Edit source' });
            if (!tx && (op === 'room.scale' || op === 'room.fitAutomationRange' || op === 'room.setAutomationRange' || op === 'source.setDirectivity' || op === 'source.setInstrument' || op === 'source.remove' || op.startsWith('modulation.') || op.startsWith('zone.'))) history.push({ transactionDocument: clone(state.document), transactionParams: clone(state.parameters.values), undoLabel: op === 'room.fitAutomationRange' ? 'Fit automation range' : op === 'room.setAutomationRange' ? (p.reset ? 'Reset automation range' : 'Set automation range') : op.startsWith('modulation.') ? 'Edit modulation' : op === 'zone.create' ? 'Add zone' : op === 'zone.delete' ? 'Delete zone' : op === 'zone.move' ? 'Reorder zones' : op === 'zone.set' ? ('points' in p && !('name' in p) ? 'Edit zone shape' : 'Edit zone') : undefined });
            else if (!tx && (op.startsWith('surface.') || ['room.setHeight', 'room.setOpening', 'room.setClutter', 'room.clear', 'scene.joinCorners'].includes(op))) history.push(clone(state.document.scene));
            history.splice(0, Math.max(0, history.length - 60)); if (tx) tx.changed = true;
            change(next, message.requestId, op.startsWith('sceneStates.') ? ['document', 'load', 'sceneState'] : undefined, op.startsWith('path.') ? (p.object ?? p.objects?.[0] ?? null) : null, { preserveBake: op.startsWith('sceneStates.') });
            if (op.startsWith('sceneStates.')) bakeEvent();
            if (job?.resultId) event({ event: 'analysis.stale', resultId: job.resultId, stale: true });
            if (['surface.delete', 'surface.create', 'source.add', 'source.remove'].includes(op)) { event({ event: 'resync.required', reason: 'structuralChange', currentRevision: state.revision }); snapshot(); }
            if (/^(surface|room|scene|sceneStates|tail)\./.test(op) || op === 'source.setDirectivity' || op === 'source.setInstrument') scheduleTail(35);
            if (op.startsWith('modulation.') && !tx) later(() => emitModIfChanged(), 0);  // V04e: refresh live route telemetry (MIDI indicator) after an edit
            result = ack(extra);
          }
        }
        if ((/^(history|surface|room|scene|sceneStates|transaction|path|modulation|zone|portal)\./.test(op)&&!['path.bake','path.bakeCancel','path.bakeClear','path.recordPass','path.recordStop','path.recordClear','sceneStates.audition'].includes(op)) || op === 'tail.setMotion' || op === 'output.autoMakeup' || (op === 'output.set' && !tx) || op === 'source.setDirectivity' || op === 'source.setInstrument' || op === 'source.remove' || (op === 'source.setConfig' && !tx)) historyEvent();
        if (/^(zone|history|transaction)\./.test(op) && (state.document?.zones?.length || lastModSig.includes('occupancy'))) emitModIfChanged();
        seen.set(message.requestId, result); if (seen.size > 512) seen.delete(seen.keys().next().value); return result;
      } catch (error) {
        const result = emit('error', { requestId: message.requestId, code: error.code || 'invalid', message: error.message, currentRevision: state.revision, ...(error.field ? { field: error.field } : {}), ...(error.reasonCode ? { reasonCode: error.reasonCode } : {}), ...(error.code === 'staleRevision' ? { resync: true } : {}) }, message.requestId);
        if (error.code === 'staleRevision') { tx = null; event({ event: 'resync.required', reason: 'staleRevision', currentRevision: state.revision }); snapshot(); }
        seen.set(message.requestId, result); return result;
      }
    },
    async readResource(url) { await delay(latency); if (!resources.has(url)) throw new Error('Mock binary resource not available'); return resources.get(url).slice(0); },
    // Test hook: override a capability feature for this and later fixtures.
    setFeature(key, feature) { if (feature == null) delete featureOverrides[key]; else featureOverrides[key] = clone(feature); if (feature != null) state.capabilities.features[key] = clone(feature); snapshot(); },
    async selectFixture(name) { if (!FIXTURES.includes(name)) throw new Error('Unknown fixture'); fresh(name); snapshot(); if (name === 'energy-result') replayEnergy(); if (name === 'error-resync') later(() => bridge.injectResync(), 100); scheduleTail(35); },
    // Test hook: simulate a host channel-count / layout change; the next snapshot carries the new host block.
    setHost(patch) {
      const { inputChannels, ...layout } = patch;
      if (inputChannels !== undefined && layout.inputBusWidth === undefined)
        layout.inputBusWidth = inputChannels;
      Object.assign(state.host, layout);
      updateStemWarnings(state);
      updateEffective(state);
      snapshot();
    },
    injectResync() {
      const error = clone(data.get('error-resync').messages.find(m => m.kind === 'error').payload); error.currentRevision = state.revision;
      emit('error', error, error.requestId); event({ event: 'resync.required', reason: 'staleRevision', currentRevision: state.revision }); snapshot();
    },
    automate(id, value) { const d = paramDesc(id); state.parameters.values[id] = canonical(d, value); updateEffective(state); relay(); if ((state.document?.modulation?.routes?.length || state.document?.zones?.length) && (/^(?:s\d+|l)(?:x|y|z|az|path)$/.test(id) || id === 'mode')) { emitModIfChanged(); scheduleModTick(); } if (['size', 'absorption', 'decayLow', 'decayMid', 'decayHigh', 'mode'].includes(id)) scheduleTail(15); },
    emitSyntheticTail() {
      const multipliers = state.parameters.effective.decay;
      const baseCurve = [2.8, 2.6, 2.2, 1.9, 1.6, 1.2, 0.9];
      const roomScale = selected === 'small-room' ? 0.2 : selected === 'large-hall' ? 2.4 : 1.0;
      const sizeScale = Math.max(0.2, (state.parameters.effective.sizePercent || 100) / 100);
      const absReq = Math.max(10, state.parameters.effective.absorption?.requested || 100) / 100;
      const scale = roomScale * sizeScale / Math.pow(absReq, 0.65);
      const physical = baseCurve.map(v => Math.max(0.08, Math.min(20, v * scale)));
      const factors = physical.map((_, b) => multipliers[b < 2 ? 0 : b < 5 ? 1 : 2]);
      const rt60 = physical.map((v, i) => Math.min(20, v * factors[i]));
      const durationS = Math.min(20, Math.max(1.5, Math.max(...rt60, ...physical) * 1.05));
      event({ event: 'diagnostics.tail', tailRevision: state.revision, durationS, points: 256,
        rt60, physicalRT60: physical, reliableSeconds: physical.map(v => v * 0.7), active: physical.map(() => true),
        multipliers, effectiveMultipliers: factors, reshapeStatus: rt60.map(v => v >= 20 ? 3 : 0),
        decayDb: rt60.map(v => Array.from({ length: 256 }, (_, j) => Math.max(-100, -60 * (j / 255 * durationS) / Math.max(0.05, v)))),
        physicalDecayDb: physical.map(v => Array.from({ length: 256 }, (_, j) => Math.max(-100, -60 * (j / 255 * durationS) / Math.max(0.05, v)))),
        raysUsed: state.document.tail.baseRays, rayLimit: state.document.tail.baseRays * 4, baseRays: state.document.tail.baseRays, shared: state.document.sources.length > 8, adaptive: state.document.tail.adaptive, needsMoreRays: false });
    },
    setCpuStatus(cpu) {
      statusEvent(cpu ? { cpu } : {});
    },
    setRebuilding(rebuilding) {
      statusEvent({ rebuilding: !!rebuilding && !state.document.motionTail });
    },
    setTransport(patch) {
      const sr = Number.isFinite(patch?.sampleRate) && patch.sampleRate > 0 ? patch.sampleRate : (state?.host?.sampleRate || mockTransport.sampleRate || 48000);
      const playing = typeof patch?.playing === 'boolean' ? patch.playing : mockTransport.playing;
      const samplePos = Number.isFinite(patch?.samplePos) ? Math.round(patch.samplePos) : (Number.isFinite(patch?.timeSec) ? Math.round(patch.timeSec * sr) : mockTransport.samplePos);
      const timeSec = Number.isFinite(patch?.timeSec) ? patch.timeSec : samplePos / sr;
      mockTransport = { playing, samplePos, timeSec, sampleRate: sr };
      statusEvent({ transport: { ...mockTransport } });
    },
    setBakeStatus(value){
      const {bakeSource,bakeSourceGroup,recordingNote,...status}=value;
      bakeToken++;
      bakeStatus={...emptyBake(),...status};
      bakeOrigin=bakeSource??bakeFields(bakeInput()).bakeSource;
      bakeEvent({...(bakeSource?{bakeSource}:{}),...(bakeSourceGroup?{bakeSourceGroup}:{}),...(recordingNote?{recordingNote}:{})});
    },
    setMockUpdate(payload) {
      mockUpdate = payload ? clone(payload) : null;
      event(buildMockUpdateEvent(mockUpdate || { state: 'idle' }));
    },
    setSceneStatesStatus(override) {
      sceneStatesStatusOverride = override ? clone(override) : null;
      syncSceneStates(state);
      statusEvent();
    },
    setSceneStateValue(x, effective) {
      const clamp01 = v => Math.max(0, Math.min(1, Number(v) || 0));
      state.sceneState ??= { values: [0, 0, 0, 0], effective: [0, 0, 0, 0] };
      state.sceneState.values[0] = clamp01(x);
      syncSceneStates(state);
      if (effective !== undefined) {
        state.sceneState.effective[0] = clamp01(effective);
        const ss = clone(state.load.sceneStates);
        ss.effective = state.sceneState.effective.slice();
        ss.x = state.sceneState.effective[0];
        if (!sceneStatesStatusOverride) ss.selectedKey = mockSelectedKey(state, state.sceneState.effective[0]);
        statusEvent({ sceneStates: ss });
        return;
      }
      statusEvent();
    },
    dispose() { closed = true; stopJobs(); gestures.clear(); listeners.clear(); parameterListeners.clear(); },
    get openGestures() { return [...gestures]; }
  };
  fresh(options.fixture || 'default-physical'); return bridge;
}
