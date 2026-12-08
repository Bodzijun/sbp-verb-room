import { element, row } from './dom.js';
import { displayNumber } from '../bridge/parameters.js';
import { valueField } from './value-field.js';
export function numericField(label,value,min,max,step,commit) {
  let current=value;
  const input=element('input',{type:'text',className:'readout','aria-label':label,'data-focus-key':label});
  const submit=()=>{const n=Number(input.value);if(input.value.trim()&&Number.isFinite(n)&&n>=min&&n<=max){current=n;input.setCustomValidity('');commit(n);}else{input.setCustomValidity(`Enter ${min}…${max}`);input.reportValidity();}};
  input.addEventListener('change',submit);
  input.addEventListener('keydown',e=>{if(e.key==='Enter'){submit();input.blur();}if(e.key==='Escape'){input.value=String(current);input.blur();}});
  input.dispose=valueField(input,{get:()=>current,min,max,step,display:n=>String(Number(n.toFixed(3))),commit:n=>{current=n;commit(n);}});
  return input;
}
// Structural numeric controls submit on commit; ranges are from command schemas.
// Custom track (no native <input type=range>) so every slider shares the instrument look.
// `log: true` maps the track logarithmically (min > 0): drag, click and arrows work in log space; typed values stay in units.
export function slider(label, value, min, max, step, commit, unit = '', {live=false,locked=false,reason='',log=false,resetValue}={}) {
  let current = value;
  const track = element('div', { className: 'track', role: 'slider', tabIndex: locked ? -1 : 0, 'aria-label': label, 'aria-valuemin': min, 'aria-valuemax': max, 'aria-valuenow': value, ...(locked ? { 'aria-disabled': 'true' } : {}) }, element('i'));
  const text = element('input', { type: 'text', className: 'readout', value: displayNumber(value, ''), 'aria-label': `${label} value`, 'data-focus-key': label, disabled: locked });
  const logged = log && min > 0 && max > min;
  const norm = v => max > min ? Math.max(0, Math.min(1, logged ? Math.log(Math.max(min, v) / min) / Math.log(max / min) : (v - min) / (max - min))) : 0;
  const denorm = t => logged ? min * Math.pow(max / min, t) : min + t * (max - min);
  const snap = v => Number((Math.round((Math.max(min, Math.min(max, v)) - min) / step) * step + min).toFixed(6));
  const paint = v => { track.style.setProperty('--normal', norm(v)); track.setAttribute('aria-valuenow', v); };
  paint(value);
  const submit = raw => {
    if (locked) return;
    const n = Number(raw); if (!String(raw).trim() || !Number.isFinite(n) || n < min || n > max) { text.setCustomValidity(`Enter ${min}…${max}`); text.reportValidity(); return; }
    text.setCustomValidity(''); current = snap(n); paint(current); commit(current);
  };
  let pointer = null, preview = value,lastPreview=0,fine=null;
  let startX, dragged, clickTimer;
  const canReset = resetValue !== undefined;
  const release = () => { track.removeAttribute('data-gesture-active'); window.dispatchEvent(new Event('verb-control-end')); };
  // Log tracks: Shift while dragging moves at 1/10 speed from where Shift was pressed.
  const fromEvent = e => { const r = track.getBoundingClientRect(); let t = (e.clientX - r.left) / Math.max(1, r.width);
    if (logged && e.shiftKey) { if (!fine) fine = { x: e.clientX, t: norm(preview) }; t = fine.t + (e.clientX - fine.x) / Math.max(1, r.width) / 10; } else fine = null;
    return snap(denorm(Math.max(0, Math.min(1, t)))); };
  track.addEventListener('pointerdown', e => { if (locked || e.button !== 0) return; e.preventDefault(); if (live || canReset) track.setAttribute('data-gesture-active', 'true'); clearTimeout(clickTimer); startX = e.clientX; dragged = false; track.focus(); pointer = e.pointerId; track.setPointerCapture(pointer); fine = null; preview = current; preview = fromEvent(e); paint(preview); text.value = displayNumber(preview, ''); });
  track.addEventListener('pointermove', e => { if (e.pointerId !== pointer) return; dragged ||= Math.abs(e.clientX - startX) > 3; preview = fromEvent(e); paint(preview); text.value = displayNumber(preview, '');if(live&&performance.now()-lastPreview>=50){lastPreview=performance.now();commit(preview);} });
  const done = e => {
    if (e.pointerId !== pointer) return;
    pointer = null;
    const finish = () => { submit(preview); release(); };
    // Give a double-click time to replace a track click with one reset edit.
    if (canReset && !dragged) clickTimer = setTimeout(finish, 300);
    else finish();
  };
  track.addEventListener('pointerup', done);
  track.addEventListener('pointercancel', () => { pointer = null; clearTimeout(clickTimer); paint(current); text.value = displayNumber(current, ''); release(); });
  if (canReset) {
    track.title = 'Double-click the track to reset';
    track.addEventListener('dblclick', () => {
      if (locked) return;
      clearTimeout(clickTimer);
      text.value = displayNumber(resetValue, '');
      submit(resetValue);
      release();
    });
    track.dispose = () => clearTimeout(clickTimer);
  }
  track.addEventListener('keydown', e => {
    if (locked) return;
    const dir = ['ArrowRight', 'ArrowUp'].includes(e.key) ? 1 : ['ArrowLeft', 'ArrowDown'].includes(e.key) ? -1 : 0;
    if (dir) { e.preventDefault(); const n = logged ? snap(Math.max(min, Math.min(max, denorm(norm(current) + dir * (e.shiftKey ? 0.002 : 0.02))))) : snap(current + dir * step * (e.shiftKey ? 1 : 10)); text.value = displayNumber(n, ''); submit(n); }
  });
  text.addEventListener('change', () => submit(text.value));
  text.addEventListener('keydown', e => { if (e.key === 'Enter') { submit(text.value); text.blur(); } if (e.key === 'Escape') { text.value = displayNumber(current, ''); text.blur(); } });
  text.dispose = valueField(text, { get: () => current, min, max, step, display: n => displayNumber(n, ''), commit: n => { current = n; paint(n); submit(n); } });
  const root = row(unit ? `${label}, ${unit}` : label, element('div', { className: 'numeric' }, [track, text]));
  root.classList.add('value-slider');
  if (locked) {
    root.classList.add('locked');
    root.dataset.lockReason = reason;
    if (reason) {
      root.firstElementChild.append(element('small', { className: 'lock-reason', text: reason }));
      root.title = `${label} · ${displayNumber(value, unit)} · Locked (${reason}); stored value is preserved`;
      track.title = root.title;
      text.title = root.title;
    }
  }
  return root;
}
