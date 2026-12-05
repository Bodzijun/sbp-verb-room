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

export const WHATS_NEW_VERSION = '0.6.0';

export const WHATS_NEW = [
  'Drive Creative modulation with height above floor, angle off-axis, source-to-source distance, or direct occlusion.',
  'Set a Reference source for distance-based modulation between two sources.',
  'Route curves to Portal level, Out bus level, or Directivity amount to shape the rendered sound.',
  'The WebView 1.3 contract exposes spatial routes for audio, Mod Out, and MIDI.',
  'Static Motion poses reuse acoustic calculations. Early-path processing and input gathering do less repeated work.',
  'Convert directivity profiles on Windows, macOS, and Linux with the tools in each package.',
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
