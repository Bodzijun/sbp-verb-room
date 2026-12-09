// R061: entering Look at / Along path (or choosing a Look at target) in the inspector zeroes the object's Azimuth / Yaw.
// The host parameter is the one azimuth offset the UI shows; a residual manual value would otherwise be added on top of
// the target bearing or path heading and the object would not face where the user asked.
// The reset is a user action only: loading a state never comes through here.
//
// R062: the reset lives in the plug-in. `path.setFlags` carries `resetAzimuth: true` (capability `orientation.resetAzimuth`,
// contract 1.5); the plug-in sets the Azimuth / Yaw parameter through an ordinary host gesture (Touch / Latch behave as for a
// knob) and stores the old and new values in the SAME undo step as the path flags. Undo / Redo therefore restore the parameter
// from anywhere: this page, the native editor or the host. The WebView-side companion of 0.6.1 is gone.
import { orientationMode } from '../viewport/movement-path.js';

export const azimuthParamId = object => object === 32 ? 'laz' : `s${object + 1}az`;

export function hasLookTarget(p, object, nSources) {
  if (Array.isArray(p?.lookPos)) return true;
  return Number.isInteger(p?.lookTarget) && p.lookTarget !== object && (p.lookTarget === 32 || p.lookTarget < nSources);
}

export const supportsAzimuthReset = store => store.state?.capabilities?.features?.['orientation.resetAzimuth']?.available === true;

// Sends one path.setFlags step. resetAzimuth: zero the host Azimuth / Yaw (and a legacy orientOffset) with it.
export async function applyOrientation(ctx, object, patch, { resetAzimuth = false } = {}) {
  const { store } = ctx;
  if (!resetAzimuth) return store.command({ op: 'path.setFlags', object, ...patch });
  if (supportsAzimuthReset(store)) return store.command({ op: 'path.setFlags', object, ...patch, resetAzimuth: true });
  // A plug-in without contract 1.5 cannot pair the azimuth with the step: only the legacy offset is reset, as before 0.6.1.
  const p = store.state.document.paths?.[object];
  const full = Number(p?.orientOffset || 0) !== 0 ? { ...patch, orientOffset: 0 } : patch;
  return store.command({ op: 'path.setFlags', object, ...full });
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
