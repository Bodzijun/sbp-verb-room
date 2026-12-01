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

export const WHATS_NEW_VERSION = '0.5.0';

export const WHATS_NEW = [
  'Four output stem buses (Out 1\u20134) with matching layout, exact stem sum (shared Duck, Motion-EQ, and Freeze), and automatic fallback to Out 1 when an auxiliary output is off in the host.',
  'Up to 32 auxiliary input buses (Sources\u2013Sources 32) within the 64-channel input budget for flexible stereo and multichannel routing.',
  'Dry Fold down mode mixes each source\u2019s dry signal into the active output layout with a 10 ms crossfade; older projects keep Pass-through bit-identically.',
  'Redesigned Sources mixer with Rows and Strips views, dB-scaled Gain faders, wide stereo L/R peak meters with peak-hold and CLIP reset, colour-coded OUT 1\u20134 selectors (with batch assign), and always-visible OUT 1\u20134 bus meters.',
  'Unified Positioned / Fold down / Pass-through Dry control synced between Sources and Mix \u2192 Output, with long descriptions moved to tooltips.',
  'Built-in update notifications: warm amber About indicator and an Updates section inside About with manual check and automatic opt-out.',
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
