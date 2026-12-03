// Edit SPONSORS to update the thank-you list shown in the About dialog.
// Keep this array empty ([]) when no supporters are listed: the UI hides
// the entire thank-you sentence automatically.
export const SPONSORS = [
  'smandrap',
  'Teniente Powell',
];

export const PLUGIN_INFO = {
  name: 'Verb Room',
  tagline: 'Physically based room reverb for moving sources and listener',
  license: 'AGPLv3 \u00b7 Built with JUCE',
};

export const WHATS_NEW_VERSION = '0.5.2';

export const WHATS_NEW = [
  'Added Portals (Preview) in the WebView scene inspector, with directional Echo portals and Plan / 3D editing. Both Forest presets include an Echo portal.',
  'Added Decca Tree (LRC, 3 ch) and Stereo (Spaced AB, 2 ch) orchestral microphone arrays with L\u2013R spacing, Center forward, Center trim (synced with Dry Fold down C), Fit to scene footprint expansion, and controls in both WebView and Classic UI.',
  'Improved outdoor and forest workflows with a dedicated Tree bark (Tree_bark) clutter material, expanded clutter ranges (Count 0\u2013100, heights up to 20/25 m), optional .txt clutter [materialName] token, and built-in Forest (open clearing) and Forest (dense canopy) presets.',
  'Added session-only header A/B compare ([ A | B ] and A\u2192B / B\u2192A copy) preserving local editor flags across switches and room preset loads.',
  'Added Per-Stem IR Export (Out 1\u20134) in WebView and Classic UI with Per point (flat), Per point by stem folders (Out 1\u20134), and linear Per stem mix WAV (Out 1\u20134) modes plus All / Out 1\u20134 filtering.',
  'Improved cross-platform CI parity and stability: widened non-Windows XML structural tolerances (2e-5 and CRLF normalization in ST-S1/ST-S5) and made idle invalidation in Engine::bakeStats() atomic to eliminate the testP4Undo timing race.',
  'Four output stem buses (Out 1\u20134), up to 32 auxiliary input buses (Sources\u2013Sources 32), Dry Fold down, redesigned Sources mixer (Rows | Strips, L/R peak meters), and built-in update notifications.',
];

export const TIPS = [
  'Switch to Creative mode in the header when using modulation routes or filter and gain overrides.',
  'Before drawing host automation, set Edit room \u2192 Scene \u2192 Automation range \u2192 Fit to scene.',
  'Finish room geometry and path edits before Bake path: a later change to the room or path makes the bake outdated.',
  'If the motion comes from host automation, press Record automation, play it once, press Stop, then Bake path.',
  'Open Edit room \u2192 Scene for room-wide surface materials, damping, and automation range settings.',
  'See the Manual link below for ray-tracing order, surround routing, and parameter details.',
];

export const SUPPORT = {
  intro: 'Verb Room is free to download and use under AGPLv3. Voluntary support helps fund continued development:',
  kofi: {
    label: 'Support the project',
    platform: 'Ko-fi',
    url: 'https://ko-fi.com/s/405ebacfcc',
  },
  monobank: {
    label: 'Monobank jar',
    note: 'Ukrainian page, amounts in UAH (~45 UAH per 1 USD)',
    url: 'https://send.monobank.ua/jar/7uwNLVbptd',
  },
  paypal: {
    label: 'PayPal',
    email: 'bodzik@gmail.com',
  },
  contact: {
    label: 'Contact',
    email: 'bodzik@gmail.com',
  },
};

export const LINKS = [
  {
    id: 'manual',
    label: 'Manual',
    url: 'https://github.com/Bodzijun/sbp-verb-room/blob/main/docs/Manual_en.md',
  },
  {
    id: 'project',
    label: 'Project page',
    url: 'https://bodzijun.github.io/sbp-verb-room/',
  },
  {
    id: 'source',
    label: 'Source',
    url: 'https://github.com/Bodzijun/sbp-verb-room',
  },
];

export const ALLOWED_EXTERNAL_HOSTS = new Set([
  'ko-fi.com',
  'send.monobank.ua',
  'github.com',
  'bodzijun.github.io',
]);

export const DEFAULT_RELEASES_URL = 'https://bodzijun.github.io/sbp-verb-room/#download';
