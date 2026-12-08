// R061: entering Look at / Along path (or choosing a Look at target) in the inspector zeroes the object's Azimuth / Yaw.
// The host parameter is the one azimuth offset the UI shows; a residual manual value would otherwise be added on top of
// the target bearing or path heading and the object would not face where the user asked.
// The reset is a user action only: loading a state never comes through here.
//
// Contract note: the azimuth is a host parameter, not part of the plugin document, so no command can change it inside
// the plugin's undo step. The parameter is set through an ordinary begin / change / end gesture (the same path as the
// viewport's face-cursor drag, so Touch / Latch automation behaves as for any knob), and a small companion keeps
// Undo / Redo of that orientation step paired with the azimuth: Undo restores the old value, Redo zeroes it again.
import { orientationMode } from '../viewport/movement-path.js';

const books = new WeakMap();
const book = store => {
  let b = books.get(store);
  if (!b) { b = { undo: [], redo: [] }; books.set(store, b); }
  return b;
};
const MAX_MEMOS = 16;

export const azimuthParamId = object => object === 32 ? 'laz' : `s${object + 1}az`;
// Orientation fields only (a missing path and a default empty path compare equal).
const pathJson = (store, object) => {
  const p = store.state?.document?.paths?.[object];
  return JSON.stringify([!!p?.lookAt, !!p?.orient, Number.isInteger(p?.lookTarget) ? p.lookTarget : null, Array.isArray(p?.lookPos) ? p.lookPos : null, Number(p?.orientOffset || 0)]);
};

export function hasLookTarget(p, object, nSources) {
  if (Array.isArray(p?.lookPos)) return true;
  return Number.isInteger(p?.lookTarget) && p.lookTarget !== object && (p.lookTarget === 32 || p.lookTarget < nSources);
}

function setParameter(bridge, id, value) {
  if (bridge.parameters.isActive?.(id)) return false;  // the user holds this control right now: leave it alone
  try { bridge.parameters.begin(id); } catch { return false; }  // a gesture on this parameter is already open
  try { bridge.parameters.change(id, value); } finally { bridge.parameters.end(id); }
  return true;
}

function waitFor(store, pred, ms = 2500) {
  return new Promise(resolve => {
    if (pred()) { resolve(true); return; }
    let done = false;
    const finish = ok => { if (done) return; done = true; off(); clearTimeout(timer); resolve(ok); };
    const off = store.subscribe(() => { if (pred()) finish(true); });
    const timer = setTimeout(() => finish(pred()), ms);
  });
}

function install(store, bridge) {
  if (store.__orientationHistory) return;
  store.__orientationHistory = true;
  const base = store.command;
  store.command = function command(payload, transactionId) {
    const op = payload?.op;
    if (op !== 'history.undo' && op !== 'history.redo') return base.call(store, payload, transactionId);
    const b = book(store), undo = op === 'history.undo';
    const memo = (undo ? b.undo : b.redo).at(-1);
    if (!memo) return base.call(store, payload, transactionId);
    const current = pathJson(store, memo.object);
    const result = base.call(store, payload, transactionId);
    result.then(async reply => {
      if (reply?.kind !== 'ack') return;
      const target = undo ? memo.pathBefore : memo.pathAfter;
      if (target === current) return;  // this undo / redo step is not the orientation step
      const reached = await waitFor(store, () => store.ready && pathJson(store, memo.object) === target);
      const stack = undo ? b.undo : b.redo;
      if (!reached || stack.at(-1) !== memo) return;
      stack.pop();
      if (undo) memo.pathAfter = current;
      (undo ? b.redo : b.undo).push(memo);
      setParameter(bridge, memo.id, undo ? memo.prevAz : memo.newAz);
    }, () => {});
    return result;
  };
}

// Sends one path.setFlags step. resetAzimuth: zero the host Azimuth / Yaw (and a legacy orientOffset) with it.
export async function applyOrientation(ctx, object, patch, { resetAzimuth = false } = {}) {
  const { store, bridge } = ctx;
  if (resetAzimuth && bridge?.parameters) install(store, bridge);
  const p = store.state.document.paths?.[object];
  const id = azimuthParamId(object);
  const prevAz = store.state.parameters.values[id] ?? 0;
  const before = pathJson(store, object);
  const full = resetAzimuth && Number(p?.orientOffset || 0) !== 0 ? { ...patch, orientOffset: 0 } : patch;
  const reply = await store.command({ op: 'path.setFlags', object, ...full });
  if (!resetAzimuth || reply?.kind !== 'ack' || !bridge?.parameters) return reply;
  if (Math.abs(prevAz) > 1e-9 && setParameter(bridge, id, 0)) {
    const b = book(store);
    b.undo.push({ object, id, prevAz, newAz: 0, pathBefore: before, pathAfter: null });
    if (b.undo.length > MAX_MEMOS) b.undo.shift();
    b.redo.length = 0;
  }
  return reply;
}

// Look at chosen while no target is set: the inspector shows the target picker ("Choose target…") but nothing is sent
// yet; the first target choice sends mode + target + azimuth reset as one step, so one Undo returns to the old mode
// and the old azimuth.
export const lookAtPending = (store, object) => store.view.orientLookPending === object;

// Mode select: Along path always resets; Look at resets at once when a target is already set, otherwise on first target choice.
export function orientationModeChange(ctx, object, mode) {
  const { store } = ctx;
  const p = store.state.document.paths?.[object] || {};
  const was = orientationMode(p);
  const ns = store.state.document.sources?.length ?? 32;
  const pending = lookAtPending(store, object);
  if (mode === 'lookAt' && was !== 'lookAt' && !hasLookTarget(p, object, ns)) {
    store.setView({ orientLookPending: object }, false);
    return Promise.resolve(null);
  }
  if (pending) store.setView({ orientLookPending: null }, false);
  if (mode === was) return Promise.resolve(null);
  const resetAzimuth = mode === 'along' || mode === 'lookAt';
  return applyOrientation(ctx, object, { orientMode: mode }, { resetAzimuth });
}

// Target select (object or Point…): every new choice faces the target exactly.
export function lookTargetChange(ctx, object, patch) {
  if (lookAtPending(ctx.store, object)) ctx.store.setView({ orientLookPending: null }, false);
  return applyOrientation(ctx, object, { orientMode: 'lookAt', ...patch }, { resetAzimuth: true });
}
