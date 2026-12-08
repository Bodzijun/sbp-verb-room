export const PORTAL_MODULE_ORDER = Object.freeze(['echo', 'dispersion']);

export const DISPERSION_DEFAULTS = Object.freeze({
  enabled: false, lengthMs: 15, centreHz: 1000, widthOct: 3, direction: 'down', buildUp: false
});

// Keep the first occurrence of each known module, then append any missing modules.
export function portalModuleOrder(order = []) {
  return [...new Set([...order.filter(id => PORTAL_MODULE_ORDER.includes(id)), ...PORTAL_MODULE_ORDER])];
}
