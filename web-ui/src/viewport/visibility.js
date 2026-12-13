// R070-D4: preview visibility model. One place that says which preview layers exist, where the "hidden" switch for each
// is remembered, and how many of them the user switched off. Every layer defaults to VISIBLE: a missing preference key
// means "on", so old projects, presets and a fresh install look exactly as before. Hiding a layer is a display choice only:
// it never changes the sound, the scene, a .verbroom file or Scene State 1.
//
// Layers are remembered like the older Paths / Zones / Clutter switches (preferences.set, per user, not per project).
// The bridge accepts any boolean key in `preferences`, so the new keys need no engine / contract change.

export const VIS_GROUPS = [
  { id: 'navigation', label: 'Navigation', title: 'Frame, lock and navigation helpers' },
  { id: 'helpers', label: 'Helpers', title: 'Grid, scale, text, guides and ray options' },
  { id: 'objects', label: 'Objects', title: 'Show or hide the things drawn in the preview' }
];

// key -> preference key. `kind: 'layer'` items are counted when switched off.
export const VIS_LAYERS = {
  grid: { pref: 'showGrid', group: 'helpers', label: 'Grid', hint: 'Grid lines and the finer grid that appears when you zoom in.' },
  scale: { pref: 'showScale', group: 'helpers', label: 'Scale bar', hint: 'The scale bar and grid step in the lower right corner.' },
  info: { pref: 'showInfo', group: 'helpers', label: 'Info text', hint: 'The view / size caption at the top and the hint line at the bottom. The caption stays while Energy is on; the hint stays while a path is drawn or edited or the viewport is locked.' },
  names: { pref: 'showNames', group: 'helpers', label: 'Names', hint: 'Source and Listener names. A selected object keeps its name.' },
  orientation: { pref: 'showOrientation', group: 'helpers', label: 'Orientation', hint: 'Heading ticks, pattern marks and the head symbol. A selected object keeps them.' },
  heightLines: { pref: 'showHeightLines', group: 'helpers', label: 'Height lines', hint: 'Dashed drop lines from sources and the Listener to the floor in Front, Side and 3D.' },
  sources: { pref: 'showSources', group: 'objects', label: 'Sources', hint: 'Source markers and their point lines. Selected sources and sources with a path being drawn stay visible.' },
  listener: { pref: 'showListener', group: 'objects', label: 'Listener', hint: 'The Listener marker. A selected Listener stays visible.' },
  paths: { pref: 'showPaths', group: 'objects', label: 'Paths', hint: 'Movement paths. A path being drawn or edited always stays visible.' },
  zones: { pref: 'showZones', group: 'objects', label: 'Zones', hint: 'Trigger zones and their labels. A selected zone, or any zone while a zone tool is active, stays visible.' },
  clutter: { pref: 'showClutter', group: 'objects', label: 'Clutter', hint: 'The clutter objects the engine placed (same seed as the sound).' },
  portals: { pref: 'showPortals', group: 'objects', label: 'Portals', hint: 'Room portals. A portal being edited stays visible.' },
  stateLabels: { pref: 'showStateLabels', group: 'objects', label: 'Scene State labels', hint: 'The "Group · state" badges next to surfaces that change with Scene State 1. Key edit mode keeps them visible.' },
  stateTint: { pref: 'showStateTint', group: 'objects', label: 'State tint', hint: 'The colour, hatching and open-door drawing that follow Scene State 1. Key edit mode keeps it visible. Sound is not affected.' }
};

export const VIS_KEYS = Object.keys(VIS_LAYERS);
export const VIS_PREF_KEYS = VIS_KEYS.map(k => VIS_LAYERS[k].pref);

/** True while the layer is shown. A missing key (old projects, presets, fresh install) means shown. */
export function layerShown(preferences, key) {
  const def = VIS_LAYERS[key];
  return !def || preferences?.[def.pref] !== false;
}

/** Layers of a group that the user switched off. */
export function hiddenLayers(preferences, groupId) {
  return VIS_KEYS.filter(k => VIS_LAYERS[k].group === groupId && !layerShown(preferences, k));
}

export function hiddenCount(preferences, groupId) { return hiddenLayers(preferences, groupId).length; }

/** "Objects · 2 hidden" / "Objects" */
export function groupCaption(groupId, count) {
  const group = VIS_GROUPS.find(g => g.id === groupId);
  return count > 0 ? `${group.label} · ${count} hidden` : group.label;
}

/**
 * How many things a layer controls right now, so the menu can dim a switch that has nothing to act on.
 * Returns null when the count is not meaningful (grid, text, ...).
 */
export function layerContentCount(state, key) {
  const doc = state?.document;
  if (!doc) return null;
  switch (key) {
    case 'sources': return (doc.sources || []).length;
    case 'paths': return (doc.paths || []).filter(p => p?.points?.length >= 2).length;
    case 'zones': return (doc.zones || []).length;
    case 'clutter': return doc.scene?.clutter?.count || 0;
    case 'portals': return (doc.portals || []).length;
    case 'stateLabels':
    case 'stateTint': return (doc.scene?.stateAxes || []).reduce((n, a) => n + (a.keys || []).reduce((m, k) => m + (k.overrides?.length || 0), 0), 0);
    default: return null;
  }
}
