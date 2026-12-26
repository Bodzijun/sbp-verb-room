import { surface } from './selectors.js';
import { CLASS_COLOURS, materialColour } from '../viewport/colour.js';

export const BAKE_PAUSED_REASON = 'Bake is unavailable while Scene States (Preview) are defined';
export const BAKE_PAUSED_STATUS = 'Bake paused: Scene States';
export const MOTION_TAIL_FIXED_BADGE = 'States: tail fixed in Motion (Preview)';
export const OVERRIDE_TARGET_HINT = 'Group: all surfaces with the exact same group name change together; Material: all surfaces with this base material change together.';
export const DEFAULT_STATE_LIMITS = { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 };

// Distinct, high-contrast colours for state keys across all viewport themes.
export const STATE_KEY_COLOURS = ['#8dabb9', '#29d3a8', '#e8a84a', '#a88cf0'];

// Human-readable UI labels for 0.7 material catalogue entries (canonical wire tokens stay unchanged).
export const MATERIAL_DISPLAY_LABELS = {
  Open: 'Open aperture',
  Curtain_heavy_wall: 'Heavy wall curtain (opaque)',
  Curtain_light_wall: 'Light wall curtain (opaque)'
};

// Built-in 0.7 presets for mock mode when no native catalogs.list event has populated the library.
export const STATE_CATALOG_PRESETS = [
  {
    name: 'Open',
    classId: 7,
    alpha: [0, 0, 0, 0, 0, 0, 0],
    tau: [1, 1, 1, 1, 1, 1, 1],
    scatterLF: 0,
    scatterHF: 0,
    tags: ['aperture', 'doorway', 'opening', 'open aperture']
  },
  {
    name: 'Curtain_heavy_wall',
    classId: 4,
    alpha: [0.35, 0.55, 0.72, 0.80, 0.82, 0.80, 0.75],
    tau: [0, 0, 0, 0, 0, 0, 0],
    scatterLF: 0.20,
    scatterHF: 0.60,
    tags: ['curtain', 'heavy', 'wall', 'opaque', 'fabric']
  },
  {
    name: 'Curtain_light_wall',
    classId: 4,
    alpha: [0.15, 0.25, 0.35, 0.42, 0.46, 0.48, 0.45],
    tau: [0, 0, 0, 0, 0, 0, 0],
    scatterLF: 0.15,
    scatterHF: 0.50,
    tags: ['curtain', 'light', 'wall', 'opaque', 'fabric']
  }
];

export function materialDisplayName(name) {
  if (!name) return '';
  if (Object.hasOwn(MATERIAL_DISPLAY_LABELS, name)) return MATERIAL_DISPLAY_LABELS[name];
  return String(name).replace(/_/g, ' ');
}

export function isOpenApertureMaterial(mat) {
  if (!mat) return false;
  if (mat.name === 'Open' || mat.name === 'Open_aperture') return true;
  return Array.isArray(mat.tau) && mat.tau.length === 7 && mat.tau.every(v => v >= 0.999)
    && Array.isArray(mat.alpha) && mat.alpha.every(v => v <= 1e-4);
}

export function sceneStatesCapability(state) {
  const raw = state?.capabilities?.features?.['scene.states'];
  if (!raw || raw.available !== true) {
    return {
      available: false,
      status: raw?.status || 'unavailable',
      limits: { ...DEFAULT_STATE_LIMITS, ...(raw?.limits || {}) },
      reasonCode: raw?.reasonCode || '',
      note: raw?.note || ''
    };
  }
  return {
    available: true,
    status: raw.status || 'preview',
    limits: { ...DEFAULT_STATE_LIMITS, ...(raw.limits || {}) },
    reasonCode: raw.reasonCode || '',
    note: raw.note || ''
  };
}

export function sceneStateAxis(stateOrScene) {
  const scene = stateOrScene?.document?.scene ?? stateOrScene;
  const axes = scene?.stateAxes;
  return Array.isArray(axes) && axes.length > 0 ? axes[0] : null;
}

export function sortedStateKeys(axis) {
  if (!axis || !Array.isArray(axis.keys)) return [];
  return [...axis.keys].sort((a, b) => (a.pos !== b.pos ? a.pos - b.pos : a.index - b.index));
}

export function findStateKey(axis, keyIndex) {
  if (!axis || !Array.isArray(axis.keys) || keyIndex == null) return null;
  return axis.keys.find(k => k.index === keyIndex) ?? null;
}

export function sceneHasStateOverrides(stateOrScene) {
  const axis = sceneStateAxis(stateOrScene);
  return !!(axis?.keys?.some(k => k.index !== 0 && (k.overrides?.length || 0) > 0));
}

export function stateKeyColour(keyIndex) {
  const i = Math.max(0, Number.isInteger(keyIndex) ? keyIndex : 0);
  return STATE_KEY_COLOURS[i % STATE_KEY_COLOURS.length];
}

export function suggestNewKeyPosition(axis) {
  const keys = sortedStateKeys(axis);
  if (!keys.length) return 1;
  const positions = keys.map(k => Math.max(0, Math.min(1, Number(k.pos) || 0)));
  if (positions[positions.length - 1] < 1 - 1e-3) return 1;
  let bestPos = 0.5, bestGap = -1;
  for (let i = 1; i < positions.length; i++) {
    const gap = positions[i] - positions[i - 1];
    if (gap > bestGap + 1e-9) {
      bestGap = gap;
      bestPos = (positions[i - 1] + positions[i]) * 0.5;
    }
  }
  const rounded = Math.round(bestPos * 100) / 100;
  if (rounded > 0 && rounded <= 1 && !positions.some(p => Math.abs(p - rounded) <= 1e-4)) return rounded;
  return Number(Math.max(0.01, Math.min(1, bestPos)).toFixed(3));
}

export function readSceneStatesStatus(state, telemetry) {
  return telemetry?.['status.load']?.sceneStates ?? state?.load?.sceneStates ?? null;
}

export function readSceneStateX(state, telemetry) {
  const live = telemetry?.['sceneState.live'];
  const status = telemetry?.['status.load']?.sceneStates;
  const snap = state?.sceneState;
  const loadSnap = state?.load?.sceneStates;
  const rawVal = live?.values?.[0] ?? status?.values?.[0] ?? snap?.values?.[0] ?? loadSnap?.values?.[0] ?? 0;
  const rawEff = live?.effective?.[0] ?? status?.effective?.[0] ?? snap?.effective?.[0] ?? loadSnap?.effective?.[0] ?? rawVal;
  const clamp01 = n => (Number.isFinite(n) ? Math.max(0, Math.min(1, n)) : 0);
  return { value: clamp01(Number(rawVal)), effective: clamp01(Number(rawEff)) };
}

export function isSceneStatesBakePaused(state, telemetry) {
  return readSceneStatesStatus(state, telemetry)?.bakePaused === true;
}

export function hasBakedTable(state, telemetry) {
  const pb = telemetry?.['status.load']?.pathBake ?? state?.load?.pathBake;
  if (!pb) return false;
  const active = s => ['baked', 'approximate', 'outdated', 'baking'].includes(s);
  return active(pb.state) || (Array.isArray(pb.paths) && pb.paths.some(p => active(p?.state)));
}

const REASON_MESSAGES = {
  'engine-not-connected': 'State bank not connected (preview).',
  'state-rebuilding': 'Updating state tails…',
  'motion-graph-building': 'Building the Motion pose graph…',
  'state-memory-budget': 'State memory limit (256 MB) reached.',
  'state-build-failed': 'Could not update one or more state tails.',
  'state-motion-fixed': 'Motion active: tail stays on Key 0.',
  'state-no-axis': 'No scene states defined.',
  'contract-minor-required': 'Requires WebView contract 1.6 or newer.',
  'feature-unavailable': 'Scene States (Preview) unavailable.',
  'state-axis-limit': 'At most 1 state control is supported in Preview.',
  'state-key-limit': 'At most 3 keys (including Base) are supported in Preview.',
  'state-override-limit': 'At most 32 material overrides per key are allowed.',
  'state-base-key-immutable': 'Base key 0 cannot be removed.',
  'state-base-key-readonly': 'Base key 0 is read-only and cannot be renamed or moved.',
  'state-base-key-override': 'Base key 0 uses the base scene materials and cannot hold overrides.',
  'state-key-not-found': 'State key does not exist.',
  'state-too-few-keys': 'At least 2 keys are required; use Remove states to clear them.',
  'state-key-pos-duplicate': 'Another key already exists at this position.',
  'state-key-pos-out-of-range': 'Key position must be between 0 and 1.',
  'state-unknown-group': 'Surface group does not exist in the room.',
  'state-unknown-material': 'Unknown material or preset.',
  'state-invalid-interp': 'Interpolation must be Linear or Smooth.',
  'state-minms-out-of-range': 'Min transition must be between 0 and 2000 ms.',
  'state-invalid-name': 'Name must be 1–64 non-empty characters.'
};

const REASON_TITLES = {
  'engine-not-connected': 'Engine state bank is not connected yet (UI preview).',
  'state-rebuilding': 'Updating state tails in the background after a room, quality, or state change.',
  'motion-graph-building': 'Building the Motion pose graph in the background. Until it is ready, Motion plays the tail of the room pose only.',
  'state-memory-budget': 'State memory budget (256 MB) exceeded; using the nearest ready key.',
  'state-build-failed': 'Failed to build one or more state tails. Check room geometry and materials.',
  'state-motion-fixed': 'Motion keeps the late tail on Key 0 while direct sound, early reflections, and diffraction follow Scene State 1.',
  'feature-unavailable': 'Scene States (Preview) are unavailable in this host.'
};

export function humanizeSceneStatesReason(code) {
  if (!code) return '';
  if (Object.hasOwn(REASON_MESSAGES, code)) return REASON_MESSAGES[code];
  const cleaned = String(code).replace(/[-_]+/g, ' ').trim();
  return cleaned ? cleaned[0].toUpperCase() + cleaned.slice(1) : '';
}

export function humanizeSceneStatesReasonTitle(code) {
  if (!code) return '';
  if (Object.hasOwn(REASON_TITLES, code)) return REASON_TITLES[code];
  return humanizeSceneStatesReason(code);
}

export function resolveSoundingStateKey(state, telemetry) {
  const axis = sceneStateAxis(state);
  if (!axis || !Array.isArray(axis.keys) || !axis.keys.length) return null;
  const status = readSceneStatesStatus(state, telemetry);
  if (status && Object.hasOwn(status, 'selectedKey')) {
    if (status.selectedKey === null) return null;
    if (Number.isInteger(status.selectedKey) && findStateKey(axis, status.selectedKey)) {
      return status.selectedKey;
    }
    return null;
  }
  if (status?.motionTailFixed === true) return 0;
  const { effective } = readSceneStateX(state, telemetry);
  const ev = evaluateStateAxis(axis, effective);
  return ev?.dominantKey?.index ?? null;
}

export function mapSceneStatesStatus(state, telemetry) {
  const cap = sceneStatesCapability(state);
  const axis = sceneStateAxis(state);
  const status = readSceneStatesStatus(state, telemetry);
  const memoryLimitMB = cap.limits.stateMemoryMB ?? 256;

  if (!cap.available) {
    const code = cap.reasonCode || 'feature-unavailable';
    return {
      available: false,
      hasAxis: false,
      phase: 'unavailable',
      phaseLabel: 'Unavailable',
      phaseTone: 'muted',
      keyStates: new Map(),
      readyKeys: 0,
      totalKeys: 0,
      extraMemoryMB: 0,
      memoryLimitMB,
      memoryText: '',
      memoryWarn: false,
      reasonCode: code,
      reasonText: humanizeSceneStatesReason(code),
      statusNote: humanizeSceneStatesReason(code),
      statusTitle: humanizeSceneStatesReasonTitle(code),
      motionTailFixed: false,
      bakePaused: false,
      selectedKey: null,
      soundingKey: null,
      badges: []
    };
  }

  if (!axis) {
    return {
      available: true,
      hasAxis: false,
      phase: 'ready',
      phaseLabel: 'No states',
      phaseTone: 'muted',
      keyStates: new Map(),
      readyKeys: 0,
      totalKeys: 0,
      extraMemoryMB: 0,
      memoryLimitMB,
      memoryText: '',
      memoryWarn: false,
      reasonCode: '',
      reasonText: '',
      statusNote: '',
      statusTitle: '',
      motionTailFixed: false,
      bakePaused: false,
      selectedKey: null,
      soundingKey: null,
      badges: []
    };
  }

  const phase = status?.phase || 'ready';
  const keyStates = new Map();
  for (const ks of status?.keys || []) {
    if (Number.isInteger(ks?.index)) {
      keyStates.set(ks.index, { state: ks.state || 'unavailable', error: ks.error || '' });
    }
  }
  const totalKeys = axis.keys.length;
  let readyKeys = 0;
  for (const k of axis.keys) {
    if (keyStates.get(k.index)?.state === 'ready') readyKeys++;
  }
  const extraMemoryMB = Number.isFinite(status?.extraMemoryMB) ? Math.max(0, status.extraMemoryMB) : 0;
  const reasonCode = status?.reasonCode || '';
  const memoryWarn = extraMemoryMB >= memoryLimitMB * 0.85 || reasonCode === 'state-memory-budget';
  const motionTailFixed = status?.motionTailFixed === true;
  const bakePaused = status?.bakePaused === true;

  const phaseMap = {
    ready: { label: 'Ready', tone: 'ok', note: 'All state tails ready.', title: 'All key states are built and ready within the memory budget.' },
    preparing: { label: `Preparing (${readyKeys}/${totalKeys})`, tone: 'warn', note: 'Updating state tails…', title: `Updating key state tails in the background (${readyKeys} of ${totalKeys} ready).` },
    stale: { label: 'Updating', tone: 'warn', note: 'Updating state tails…', title: 'Updating state tails in the background after a room, quality, or state change.' },
    unavailable: { label: 'Unavailable', tone: 'error', note: 'State tails unavailable.', title: 'One or more state tails are unavailable.' }
  };
  // R081-F2: the engine plays the room pose only until the Motion pose graph is built; show its progress, not Ready.
  const graphNodes = Number.isInteger(status?.motionGraphNodes) && status.motionGraphNodes >= 2 ? status.motionGraphNodes : 0;
  const graphBuilding = phase === 'preparing' && (graphNodes > 0 || reasonCode === 'motion-graph-building');
  if (graphBuilding) {
    const done = graphNodes ? Math.max(0, Math.min(graphNodes, Number.isInteger(status.motionGraphNodesReady) ? status.motionGraphNodesReady : 0)) : 0;
    const progress = graphNodes ? ` (${done}/${graphNodes})` : '';
    phaseMap.preparing = {
      label: `Building graph${progress}`,
      tone: 'warn',
      note: 'Building the Motion pose graph…',
      title: graphNodes
        ? `Building the Motion pose graph in the background: ${done} of ${graphNodes} poses ready. Until it is ready, Motion plays the tail of the room pose only.`
        : REASON_TITLES['motion-graph-building']
    };
  }
  const pm = phaseMap[phase] || phaseMap.unavailable;
  const reasonText = humanizeSceneStatesReason(reasonCode);
  const statusNote = reasonText || pm.note;
  const statusTitle = graphBuilding ? pm.title : humanizeSceneStatesReasonTitle(reasonCode) || pm.title;

  const badges = [];
  if (motionTailFixed) {
    badges.push({
      id: 'motion-tail-fixed',
      text: MOTION_TAIL_FIXED_BADGE,
      tone: 'info',
      title: 'Motion keeps the late tail fixed on Key 0 while direct sound, early reflections, and diffraction follow Scene State 1.'
    });
  }
  if (bakePaused) {
    badges.push({
      id: 'bake-paused',
      text: BAKE_PAUSED_STATUS,
      tone: 'warn',
      title: BAKE_PAUSED_REASON
    });
  }

  return {
    available: true,
    hasAxis: true,
    phase,
    phaseLabel: pm.label,
    phaseTone: pm.tone,
    keyStates,
    readyKeys,
    totalKeys,
    extraMemoryMB,
    memoryLimitMB,
    memoryText: `${extraMemoryMB.toFixed(1)} / ${memoryLimitMB} MB`,
    memoryWarn,
    reasonCode,
    reasonText,
    statusNote,
    statusTitle,
    motionTailFixed,
    bakePaused,
    selectedKey: status && Object.hasOwn(status, 'selectedKey') ? status.selectedKey : undefined,
    soundingKey: resolveSoundingStateKey(state, telemetry),
    badges
  };
}

export function evaluateStateAxis(axis, x) {
  const keys = sortedStateKeys(axis);
  if (!keys.length) return null;
  const clamped = Number.isFinite(x) ? Math.max(0, Math.min(1, x)) : 0;
  if (keys.length === 1 || clamped <= keys[0].pos + 1e-9) {
    return { keyA: keys[0], keyB: keys[0], weightA: 1, weightB: 0, dominantKey: keys[0] };
  }
  const last = keys[keys.length - 1];
  if (clamped >= last.pos - 1e-9) {
    return { keyA: last, keyB: last, weightA: 1, weightB: 0, dominantKey: last };
  }
  for (let i = 1; i < keys.length; i++) {
    const a = keys[i - 1], b = keys[i];
    if (clamped <= b.pos + 1e-9) {
      const span = Math.max(1e-9, b.pos - a.pos);
      let t = Math.max(0, Math.min(1, (clamped - a.pos) / span));
      if (axis.interp === 'smooth') t = t * t * (3 - 2 * t);
      const weightB = t;
      const weightA = 1 - t;
      const dominantKey = clamped <= 1e-6 ? keys[0] : (weightB >= weightA ? b : a);
      return { keyA: a, keyB: b, weightA, weightB, dominantKey };
    }
  }
  return { keyA: last, keyB: last, weightA: 1, weightB: 0, dominantKey: last };
}

export function findSurfaceOverrideInKey(scene, ref, keyObj) {
  if (!scene || !ref || !keyObj || keyObj.index === 0 || !Array.isArray(keyObj.overrides) || !keyObj.overrides.length) {
    return null;
  }
  const obj = surface(scene, ref);
  if (!obj || obj.material === null || obj.material === undefined) return null;
  const group = obj.editor?.group || '';
  if (group) {
    const gOv = keyObj.overrides.find(ov => ov?.target && 'group' in ov.target && ov.target.group === group);
    if (gOv) {
      return {
        override: gOv,
        scope: 'group',
        target: { group },
        materialIndex: gOv.material,
        material: scene.materials?.[gOv.material] ?? null
      };
    }
  }
  const mOv = keyObj.overrides.find(ov => ov?.target && 'material' in ov.target && ov.target.material === obj.material);
  if (mOv) {
    return {
      override: mOv,
      scope: 'material',
      target: { material: obj.material },
      materialIndex: mOv.material,
      material: scene.materials?.[mOv.material] ?? null
    };
  }
  return null;
}

export function resolveSurfaceOverrideTargets(scene, refs) {
  if (!scene || !Array.isArray(refs)) return [];
  const groupsSeen = new Set();
  const matsSeen = new Set();
  const targets = [];
  for (const ref of refs) {
    const obj = surface(scene, ref);
    if (!obj || obj.material === null || obj.material === undefined) continue;
    const group = obj.editor?.group || '';
    if (group) {
      if (!groupsSeen.has(group)) {
        groupsSeen.add(group);
        targets.push({
          scope: 'group',
          target: { group },
          label: group,
          baseMaterialIndex: obj.material
        });
      }
    } else if (!matsSeen.has(obj.material)) {
      matsSeen.add(obj.material);
      const mat = scene.materials?.[obj.material];
      targets.push({
        scope: 'material',
        target: { material: obj.material },
        label: materialDisplayName(mat?.name || `Material ${obj.material}`),
        baseMaterialIndex: obj.material
      });
    }
  }
  return targets;
}

export function effectiveSurfaceMaterialInKey(scene, ref, keyObj) {
  const obj = surface(scene, ref);
  if (!obj || obj.material === null || obj.material === undefined) return null;
  const baseMat = scene.materials?.[obj.material] ?? null;
  if (!keyObj || keyObj.index === 0) return baseMat;
  const ov = findSurfaceOverrideInKey(scene, ref, keyObj);
  return ov?.material ?? baseMat;
}

function parseHexRgb(hex) {
  const m = /^#([0-9a-f]{6})$/i.exec(hex || '');
  if (!m) return null;
  const n = parseInt(m[1], 16);
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

export function blendHexColours(hexA, hexB, t) {
  if (hexA === hexB) return hexA;
  const clamped = Math.max(0, Math.min(1, Number(t) || 0));
  if (clamped <= 1e-4) return hexA;
  if (clamped >= 1 - 1e-4) return hexB;
  const a = parseHexRgb(hexA), b = parseHexRgb(hexB);
  if (!a || !b) return clamped >= 0.5 ? hexB : hexA;
  const mix = (x, y) => Math.round(x + (y - x) * clamped).toString(16).padStart(2, '0');
  return `#${mix(a[0], b[0])}${mix(a[1], b[1])}${mix(a[2], b[2])}`;
}

export function effectiveSurfaceDisplay(scene, ref, { axis, evalState, x = 0, editKeyIndex = null, preferences = {}, roles, role = 'wall' }) {
  if (!axis || !scene || !ref) return null;
  const obj = surface(scene, ref);
  if (!obj) return null;
  const baseMat = obj.material != null ? (scene.materials?.[obj.material] ?? null) : null;
  const baseColour = materialColour(preferences, baseMat, roles, role);
  const nonZeroKeys = sortedStateKeys(axis).filter(k => k.index !== 0);
  const editKey = editKeyIndex ? findStateKey(axis, editKeyIndex) : null;
  const editOv = editKey ? findSurfaceOverrideInKey(scene, ref, editKey) : null;
  const overridingKeys = nonZeroKeys.filter(k => findSurfaceOverrideInKey(scene, ref, k) !== null);
  const hasOverride = overridingKeys.length > 0;
  const inEditKey = editOv !== null;
  const canOpen = isOpenApertureMaterial(baseMat)
    || overridingKeys.some(k => isOpenApertureMaterial(effectiveSurfaceMaterialInKey(scene, ref, k)));

  const stateMatColour = mat => {
    if (!mat || mat === baseMat) return baseColour;
    const chosen = preferences.materialColours?.[`${mat.name}:${mat.classId}`];
    if (chosen) return chosen;
    if (isOpenApertureMaterial(mat)) return roles?.opening || '#a5e5f2';
    return CLASS_COLOURS[mat.classId ?? 7] || roles?.[role] || roles?.wall || baseColour;
  };

  let colour = baseColour;
  let effectiveMaterial = baseMat;
  let openFactor = isOpenApertureMaterial(baseMat) ? 1 : 0;
  let overrideMix = 0;
  let matA = baseMat;
  let matB = baseMat;

  if (x > 1e-6 && evalState) {
    matA = effectiveSurfaceMaterialInKey(scene, ref, evalState.keyA);
    matB = effectiveSurfaceMaterialInKey(scene, ref, evalState.keyB);
    const colA = stateMatColour(matA);
    const colB = stateMatColour(matB);
    colour = blendHexColours(colA, colB, evalState.weightB);
    effectiveMaterial = evalState.weightB >= evalState.weightA ? matB : matA;
    openFactor = (isOpenApertureMaterial(matA) ? evalState.weightA : 0)
      + (isOpenApertureMaterial(matB) ? evalState.weightB : 0);
    overrideMix = (matA !== baseMat ? evalState.weightA : 0)
      + (matB !== baseMat ? evalState.weightB : 0);
  }

  let dashColour = null;
  if (inEditKey) {
    dashColour = stateKeyColour(editKeyIndex);
  } else if (hasOverride) {
    if (x > 1e-6 && evalState?.dominantKey && evalState.dominantKey.index !== 0
      && findSurfaceOverrideInKey(scene, ref, evalState.dominantKey)) {
      dashColour = stateKeyColour(evalState.dominantKey.index);
    } else {
      dashColour = stateKeyColour(overridingKeys[0].index);
    }
  }

  let targetKey = '';
  let targetLabel = '';
  let stateLabel = '';
  let badgeText = '';
  if (hasOverride) {
    const activeOv = editOv
      || (x > 1e-6 && evalState?.keyB ? findSurfaceOverrideInKey(scene, ref, evalState.keyB) : null)
      || (x > 1e-6 && evalState?.keyA ? findSurfaceOverrideInKey(scene, ref, evalState.keyA) : null)
      || findSurfaceOverrideInKey(scene, ref, overridingKeys[0]);
    if (activeOv) {
      if (activeOv.scope === 'group') {
        targetKey = `group:${activeOv.target.group}`;
        targetLabel = obj.editor?.name?.trim() || activeOv.target.group.replace(/_/g, ' ');
      } else {
        targetKey = `material:${activeOv.target.material}`;
        targetLabel = materialDisplayName(baseMat?.name || `Material ${activeOv.target.material}`);
      }
    }
    const baseKeyName = sortedStateKeys(axis)[0]?.name || 'Base';
    if (inEditKey && editKey) {
      const ovMatName = materialDisplayName(editOv?.material?.name || baseMat?.name || '');
      stateLabel = `${editKey.name}: ${ovMatName}`;
    } else if (x <= 1e-4 || !evalState) {
      stateLabel = baseKeyName;
    } else {
      const openA = isOpenApertureMaterial(matA);
      const openB = isOpenApertureMaterial(matB);
      if (openFactor >= 0.95) {
        stateLabel = evalState.dominantKey?.name || 'Open';
      } else if (openA !== openB && openFactor > 0.04 && openFactor < 0.96) {
        stateLabel = `${Math.round(openFactor * 100)}% open`;
      } else if (evalState.keyA.index !== evalState.keyB.index && evalState.weightB > 0.04 && evalState.weightB < 0.96) {
        stateLabel = `${evalState.keyA.name}→${evalState.keyB.name} ${Math.round(evalState.weightB * 100)}%`;
      } else {
        stateLabel = evalState.dominantKey?.name || materialDisplayName(effectiveMaterial?.name || baseKeyName);
      }
    }
    badgeText = targetLabel ? `${targetLabel} · ${stateLabel}` : stateLabel;
  }

  return {
    hasOverride,
    inEditKey,
    canOpen,
    dashColour,
    colour,
    baseColour,
    effectiveMaterial,
    openFactor,
    overrideMix,
    isOpen: openFactor >= 0.5,
    targetKey,
    targetLabel,
    stateLabel,
    badgeText
  };
}
