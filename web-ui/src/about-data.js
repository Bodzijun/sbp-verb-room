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

export const WHATS_NEW_VERSION = '0.7.0';

export const WHATS_NEW = [
  'Scene States (Preview): morph or switch up to 3 room material states with Scene State 1 (main-window slider synced with Edit room, live 3D/Plan surface feedback and badges, smooth tail blending with 100 ms collapse to 1x CPU, and Group/Material overrides).',
  'Built-in Studio door (Scene States, Preview) demo room, plus Open aperture and opaque wall curtain presets ready to audition out of the box.',
  'Automatable Scene State 1–4 (st1–st4) host parameters work in both Physical and Creative modes (VST3 Bypass moves to index 303).',
  'New global Creative modulation target Scene state Δ lets movement, Path LFO, or trigger zones drive Scene State 1.',
  'Material overrides pause Bake (Bake paused: Scene States) while preserving existing baked tables until overrides are removed.',
  'Preview visibility: the toolbar buttons are grouped into Navigation, Helpers and Objects menus, and you can now also hide the grid, scale bar, names, orientation marks, Scene State labels and more (display only; selected items always stay visible).',
];

export const TIPS = [
  'Switch to Creative mode in the header when using modulation routes or filter and gain overrides.',
  'Before drawing host automation, set Edit room \u2192 Scene \u2192 Automation range \u2192 Fit to scene.',
  'Finish room geometry and path edits before Bake path: a later change to the room or path makes the bake outdated.',
  'If the motion comes from host automation, press Capture DAW pass for Bake, play it once, press Stop, then Bake path.',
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
