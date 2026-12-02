import { button, element } from './dom.js';
import { toNormalised } from '../bridge/parameters.js';
export function meters(store) {
  const root = element('div', { className: 'meters', 'aria-label': `Input meters.${store.mode === 'mock' ? ' Synthetic mock telemetry.' : ''}` });
  let levels = [], holds = [], last = performance.now();
  const update = ({ reason }) => {
    if (reason !== 'meters.input') return;
    const event = store.telemetry['meters.input']; if (!event) return;
    const dt = performance.now() - last; last = performance.now();
    if (root.children.length !== event.peaks.length) { root.replaceChildren(...event.peaks.map((_, i) => element('div', { className: 'meter', title: `Input ${i + 1}` }, [element('i'), element('b')]))); levels = []; holds = []; }
    event.peaks.forEach((peak, i) => {
      levels[i] = Math.max(peak, (levels[i] || 0) * Math.pow(0.88, dt / 100)); holds[i] = Math.max(peak, (holds[i] || 0) * Math.pow(0.99, dt / 100));
      root.children[i].firstChild.style.height = `${Math.max(0, (20 * Math.log10(Math.max(1e-9, levels[i])) + 60) / 60) * 100}%`;
      root.children[i].lastChild.style.bottom = `${Math.max(0, (20 * Math.log10(Math.max(1e-9, holds[i])) + 60) / 60) * 100}%`;
    });
  };
  const off = store.subscribe(update); root.dispose = off; return root;
}
const dbFill = v => `${Math.max(0, Math.min(1, (20 * Math.log10(Math.max(1e-9, v)) + 60) / 60)) * 100}%`;

export const outName = bus => `OUT ${bus + 1}`;
export const outColour = bus => `--out-colour:var(--out-${bus + 1})`;
const mixerTicks = [-60, -48, -36, -24, -18, -12, -6, -3, 0, 6, 12];
const dbLabel = db => db < 0 ? `−${-db}` : db > 0 ? `+${db}` : '0';
const meterPosition = db => Math.max(0, Math.min(1, (db + 60) / 72));
const peakPosition = peak => `${100 * meterPosition(20 * Math.log10(peak))}%`;
const peakLabel = peak => {
  if (peak <= 0) return '−∞';
  const db = (20 * Math.log10(peak)).toFixed(1);
  return Number(db) > 0 ? `+${db}` : db.replace(/^-/,'−');
};

export function mixerScale(vertical, descriptor, name = descriptor ? 'Gain scale in dB' : 'Peak scale in dBFS') {
  return element('div', {
    className: `mixer-scale ${vertical ? 'vertical' : 'horizontal'}`,
    title: `${name} · ${mixerTicks.map(dbLabel).join(' / ')}`,
    'aria-hidden': 'true'
  }, mixerTicks.map(db => {
    const position = descriptor ? toNormalised(descriptor, db) : meterPosition(db);
    return element('span', { className: db === 0 ? 'unity' : '', 'data-db': db,
      style: `--tick:${position * 100}%`, text: dbLabel(db) });
  }));
}

export function sourceIsGated(values, count, index) {
  const on = (i, flag) => Number(values?.[`s${i + 1}${flag}`]) >= 0.5;
  if (on(index, 'mute')) return true;
  if (on(index, 'solo')) return false;
  for (let i = 0; i < count; i++) if (on(i, 'solo')) return true;
  return false;
}
export function sourcePostGain(values, count, index) {
  if (sourceIsGated(values, count, index)) return 0;
  const db = Number(values?.[`s${index + 1}g`] ?? 0);
  return db > -60 ? Math.pow(10, db / 20) : 0;
}
// Source meter modes: 'peak' = instant attack, fast fall (~26 dB/s), hold marker 1.2 s then slow fall;
// 'smooth' = the previous slow ballistics (~11 dB/s fall, slow hold).
export const METER_MODES = { peak: { label: 'Peak', fall: 0.74, holdMs: 1200, holdFall: 0.96 }, smooth: { label: 'Smooth', fall: 0.88, holdMs: 0, holdFall: 0.985 } };
const MODE_KEY = 'verbroom.meterMode';
let meterMode = 'peak';
try { const saved = globalThis.localStorage?.getItem(MODE_KEY); if (saved && METER_MODES[saved]) meterMode = saved; } catch { /* storage unavailable */ }
export function getMeterMode() { return meterMode; }
export function setMeterMode(mode) { if (!METER_MODES[mode]) return; meterMode = mode; try { globalThis.localStorage?.setItem(MODE_KEY, mode); } catch { /* ignore */ } }
export function stepSourceMeter(n, peak, dt, now, mode = meterMode) {
  const m = METER_MODES[mode] || METER_MODES.peak, k = dt / 100;
  n.level = Math.max(peak, n.level * Math.pow(m.fall, k));
  if (peak >= n.hold) { n.hold = peak; n.holdAt = now; }
  else if (!m.holdMs || now - (n.holdAt || 0) >= m.holdMs) n.hold = Math.max(peak, n.hold * Math.pow(m.holdFall, k));
}
const meterMemory = new WeakMap();
function mixerMeter(store, key, signature, name, count, vertical, enabled = true) {
  const memory = meterMemory.get(store) ?? new Map();
  meterMemory.set(store, memory);
  let frame = memory.get(key);
  if (frame?.signature !== signature) {
    frame = { signature, last: performance.now(), sample: null, gain: null, clipped: false,
      channels: Array.from({ length: count }, () => ({ level: 0, hold: 0, holdAt: 0 })) };
    memory.set(key, frame);
  }

  const bars = frame.channels.map((_, i) => {
    const mask = element('i'), hold = element('b');
    const channel = count === 2 ? ['L', 'R'][i] : '';
    const node = element('div', { className: 'hmeter', 'data-channel': channel,
      title: `${name}${channel ? ` · ${channel}` : ''} · dBFS` }, [mask, hold]);
    return { node, mask, hold };
  });
  const readout = element('span', { className: 'mixer-peak', 'aria-label': `${name} peak dBFS` });
  const reset = button('CLIP', () => {
    frame.clipped = false;
    frame.channels.forEach(channel => { channel.hold = 0; channel.holdAt = 0; });
    paint();
  }, { className: 'mixer-clip', disabled: !enabled, 'aria-label': `${name} reset clip and peak hold`,
    'data-focus-key': `clip-${key}`, title: 'Click to reset clip and peak hold. Clip lights at 0 dBFS.' });
  const channelLabel = count === 2 ? 'L / R' : 'Peak';
  const root = element('div', { className: `mixer-meter ${vertical ? 'vertical' : 'horizontal'}`,
    title: `${name} · ${channelLabel} · dBFS${store.mode === 'mock' ? ' (synthetic)' : ''}` }, [
    element('div', { className: 'mixer-meter-tracks', 'aria-hidden': 'true' }, bars.map(bar => bar.node)),
    element('div', { className: 'mixer-meter-footer' }, [readout, reset])
  ]);
  function paint() {
    const axis = vertical ? 'bottom' : 'left';
    bars.forEach(({ mask, hold }, i) => {
      mask.style[axis] = peakPosition(frame.channels[i].level);
      hold.style[axis] = peakPosition(frame.channels[i].hold);
      hold.hidden = frame.channels[i].hold < 0.001;
    });
    readout.textContent = enabled ? peakLabel(Math.max(...frame.channels.map(channel => channel.hold))) : '—';
    reset.setAttribute('aria-pressed', String(frame.clipped));
  }
  function update(peaks, sample, gain = 1) {
    if (!enabled || !sample || (frame.sample === sample && frame.gain === gain)) return;
    const now = performance.now(), dt = Math.max(0, now - frame.last);
    frame.channels.forEach((channel, i) => {
      const peak = (peaks[i] || 0) * gain;
      if (gain < frame.gain) {
        const ratio = gain / frame.gain;
        channel.level *= ratio;
        channel.hold *= ratio;
      }
      stepSourceMeter(channel, peak, dt, now);
      if (peak >= 1) frame.clipped = true;
    });
    frame.sample = sample;
    frame.gain = gain;
    frame.last = now;
    paint();
  }
  paint();
  return { root, update };
}

export function sourceMeters(store, ranges, vertical = false) {
  const entries = ranges.map(([first, count], index) => {
    const { inputBusWidth, inputBuses } = store.state.host;
    const live = Array.from({ length: count }, (_, i) =>
      inputBuses?.[Math.floor((first + i) / inputBusWidth)] ?? first + i < store.state.host.inputChannels);
    const meter = mixerMeter(store, `source-${index}`, `${first}:${count}:${live}`,
      `Source ${index + 1} post-gain peak`, count === 2 ? 2 : 1, vertical);
    return { first, count, live, ...meter };
  });
  const update = ({ reason }) => {
    if (!['meters.input', 'parameters', 'patch', 'snapshot'].includes(reason)) return;
    const event = store.telemetry['meters.input'];
    if (!event) return;
    entries.forEach((entry, index) => {
      const peaks = entry.live.map((active, i) => active ? event.peaks[entry.first + i] || 0 : 0);
      entry.update(entry.count === 2 ? peaks : [Math.max(...peaks)], event,
        sourcePostGain(store.state.parameters.values, entries.length, index));
    });
  };
  const off = store.subscribe(update);
  update({ reason: 'meters.input' });
  return { nodes: entries.map(entry => entry.root), dispose: off };
}

export function stemMeters(store, vertical = false) {
  const { host } = store.state;
  const entries = Array.from({ length: 4 }, (_, bus) => {
    const enabled = host.stemBuses?.[bus] ?? bus === 0;
    const name = outName(bus), count = host.outputChannels === 2 ? 2 : 1;
    const meter = mixerMeter(store, `out-${bus}`, `${host.outputChannels}:${enabled}`, name, count, vertical, enabled);
    const status = enabled ? `on · ${host.outputChannels} ch` : 'off in host';
    const note = enabled ? status : `${name} is disabled in host (enable aux outputs, e.g. REAPER Pin Connector) — assigned sources play through OUT 1.`;
    const node = element('div', { className: `stem-meter-channel${enabled ? '' : ' stem-off'}`, style: outColour(bus) }, [
      element('span', { className: 'stem-name', text: name }),
      element('span', { className: 'stem-status', text: vertical ? enabled ? `${host.outputChannels} ch` : 'off' : status, title: note, 'aria-label': note }),
      meter.root
    ]);
    return { node, count, update: meter.update };
  });
  const paint = data => entries.forEach(({ count, update }, bus) => {
    const peak = data.stemPeaks?.[bus] ?? 0;
    update(count === 2 ? data.stemChannelPeaks?.[bus] ?? [peak, peak] : [peak], data);
  });
  paint(store.telemetry['meters.output'] ?? store.state);
  const root = element('div', { className: 'stem-meters', role: 'group', 'aria-label': 'Output bus meters' }, [
    ...(vertical ? [mixerScale(true)] : []), ...entries.map(entry => entry.node)
  ]);
  root.dispose = store.subscribe(({ reason }) => {
    if (reason === 'meters.output') paint(store.telemetry['meters.output']);
    else if (reason === 'snapshot' && !store.telemetry['meters.output']) paint(store.state);
  });
  return root;
}

export function outputMeterFrame(previous,event,now) {
 return event.peaks.map((peak,i)=>{const old=previous[i]||{hold:0,until:0};const hold=peak>=old.hold||now>=old.until?peak:old.hold;return {peak,rms:event.rms[i]||0,clip:!!event.clips[i],hold,until:peak>=old.hold||now>=old.until?now+1500:old.until};});
}
export function outputMeters(store) {
 const root=element('div',{className:'output-meters','aria-label':'Output meters'});let frames=[];
 root.append(element('small',{text:'Output peak / RMS - dBFS -60 ... 0'}));const rows=element('div');root.append(rows);
 const off=store.subscribe(({reason})=>{if(reason!=='meters.output')return;const e=store.telemetry['meters.output'];frames=outputMeterFrame(frames,e,performance.now());
  if(rows.children.length!==frames.length)rows.replaceChildren(...frames.map((_,i)=>element('div',{className:'output-meter-row'},[element('small',{text:String(i+1)}),element('div',{className:'output-meter-bar'},[element('i'),element('b'),element('em')]),element('small',{className:'output-meter-readout'}),element('button',{type:'button',text:'CLIP','aria-label':`Clear output ${i+1} clip`,onclick:()=>store.command({op:'output.resetClip',channel:i})})])));
  frames.forEach((f,i)=>{const row=rows.children[i],bar=row.children[1];bar.children[0].style.width=dbFill(f.rms);bar.children[1].style.left=dbFill(f.peak);bar.children[2].style.left=dbFill(f.hold);row.children[2].textContent=`${(20*Math.log10(Math.max(1e-3,f.peak))).toFixed(1)} / ${(20*Math.log10(Math.max(1e-3,f.rms))).toFixed(1)}`;row.lastChild.classList.toggle('lit',f.clip);row.lastChild.setAttribute('aria-pressed',String(f.clip));});
 });root.dispose=off;return root;
}
