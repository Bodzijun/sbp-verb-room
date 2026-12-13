import { button, element, note, row, unavailable } from './dom.js';
import { slider } from './slider.js';
import {
  DEFAULT_STATE_LIMITS,
  OVERRIDE_TARGET_HINT,
  evaluateStateAxis,
  findStateKey,
  hasBakedTable,
  humanizeSceneStatesReason,
  mapSceneStatesStatus,
  materialDisplayName,
  readSceneStateX,
  sceneStateAxis,
  sceneStatesCapability,
  sortedStateKeys,
  stateKeyColour,
  suggestNewKeyPosition
} from '../state/scene-states.js';

// Shared bidirectional Scene State 1 (x) slider used in both Edit room and Main window.
// Writes st1 via sceneStates.audition (no Undo), previews live via store.previewSceneState,
// and stays synced with host automation and the companion slider copy.
export function createSceneStateSlider({ store, axis, variant = 'edit' }) {
  const isMain = variant === 'main';
  const keys = sortedStateKeys(axis);

  const effEl = element('span', {
    className: 'state-audition-eff',
    hidden: true,
    ...(isMain ? { 'data-main-state-eff': 'true' } : {}),
    title: 'Effective Scene State 1 value after modulation / slew'
  });
  const numInput = element('input', {
    type: 'text',
    className: 'readout state-audition-readout',
    inputMode: 'decimal',
    'aria-label': isMain ? 'Scene State 1 value' : 'Audition value',
    'data-focus-key': isMain ? 'main-scene-state-num' : 'scene-state-audition-num',
    ...(isMain ? { 'data-main-state-num': 'true' } : {}),
    title: 'Scene State 1 value (0.00–1.00, writes st1 without Undo)'
  });
  const fillEl = element('div', { className: 'state-audition-fill' });
  const thumbEl = element('div', { className: 'state-audition-thumb' });
  const tickEls = keys.map(k => element('i', {
    className: 'state-audition-tick',
    style: `left:${(k.pos * 100).toFixed(2)}%;--tick-col:${stateKeyColour(k.index)}`,
    'aria-hidden': 'true',
    'data-audition-tick': String(k.index)
  }));
  const trackEl = element('div', {
    className: `state-audition-track${isMain ? ' main-state-track' : ''}`,
    role: 'slider',
    tabIndex: 0,
    'aria-label': isMain ? `Scene State 1: ${axis.name}` : 'Audition Scene State 1',
    'aria-valuemin': '0',
    'aria-valuemax': '1',
    'aria-valuenow': '0',
    ...(isMain ? { 'data-main-state-track': 'true' } : { 'data-state-audition-track': 'true' }),
    title: 'Drag to change Scene State 1 (writes st1 without Undo)'
  }, [fillEl, ...tickEls, thumbEl]);

  const keyLabelBtns = new Map();
  const keyLabelsRow = element('div', {
    className: `state-key-ticks-row${isMain ? ' main-state-key-ticks' : ''}`,
    'data-state-key-ticks': variant
  }, keys.map((k, idx) => {
    const col = stateKeyColour(k.index);
    const align = idx === 0 ? 'start' : idx === keys.length - 1 ? 'end' : 'center';
    const btn = element('button', {
      type: 'button',
      className: `state-key-tick-btn align-${align}`,
      'data-state-tick-key': String(k.index),
      title: `Jump to "${k.name}" (k = ${k.pos.toFixed(2)})`,
      onclick: () => commit(k.pos)
    }, [
      element('i', { className: 'state-key-tick-dot', style: `background:${col}`, 'aria-hidden': 'true' }),
      element('span', { className: 'state-key-tick-name', text: k.name })
    ]);
    keyLabelBtns.set(k.index, btn);
    return btn;
  }));

  let dragging = false;
  let lastSentAt = 0;
  let lastSentVal = null;
  let pendingVal = null;
  let throttleTimer = null;
  let currentVal = readSceneStateX(store.state, store.telemetry).value;

  const paint = (val, eff = val) => {
    const clamped = Math.max(0, Math.min(1, Number(val) || 0));
    const effClamped = Math.max(0, Math.min(1, Number(eff) || clamped));
    currentVal = clamped;
    fillEl.style.width = `${(clamped * 100).toFixed(2)}%`;
    thumbEl.style.left = `${(clamped * 100).toFixed(2)}%`;
    trackEl.setAttribute('aria-valuenow', clamped.toFixed(2));
    trackEl.dataset.value = clamped.toFixed(3);
    if (document.activeElement !== numInput) numInput.value = clamped.toFixed(2);
    const showEff = Math.abs(effClamped - clamped) > 0.005;
    effEl.hidden = !showEff;
    effEl.textContent = showEff ? `eff ${effClamped.toFixed(2)}` : '';

    const ev = evaluateStateAxis(axis, effClamped);
    const activeIdx = ev?.dominantKey?.index ?? null;
    for (const [kIdx, btn] of keyLabelBtns) {
      btn.classList.toggle('is-active', kIdx === activeIdx);
    }
  };

  const sendNow = x => {
    const clean = Number(Math.max(0, Math.min(1, x)).toFixed(4));
    if (lastSentVal === clean) return;
    lastSentVal = clean;
    lastSentAt = performance.now();
    store.command({ op: 'sceneStates.audition', x: clean });
  };

  const queue = (x, immediate = false) => {
    const clean = Number(Math.max(0, Math.min(1, x)).toFixed(4));
    paint(clean, clean);
    store.previewSceneState(clean);
    if (immediate) {
      clearTimeout(throttleTimer);
      throttleTimer = null;
      pendingVal = null;
      sendNow(clean);
      return;
    }
    pendingVal = clean;
    const elapsed = performance.now() - lastSentAt;
    if (elapsed >= 40) {
      clearTimeout(throttleTimer);
      throttleTimer = null;
      const v = pendingVal;
      pendingVal = null;
      sendNow(v);
    } else if (!throttleTimer) {
      throttleTimer = setTimeout(() => {
        throttleTimer = null;
        if (pendingVal !== null) {
          const v = pendingVal;
          pendingVal = null;
          sendNow(v);
        }
      }, Math.max(10, 40 - elapsed));
    }
  };

  const commit = x => {
    const clamped = Math.max(0, Math.min(1, Number(x) || 0));
    lastSentVal = null;
    queue(clamped, true);
  };

  const xFromPointer = e => {
    const rect = trackEl.getBoundingClientRect();
    if (!rect.width) return currentVal;
    return Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
  };

  trackEl.addEventListener('pointerdown', e => {
    if (e.button !== 0) return;
    e.preventDefault();
    dragging = true;
    trackEl.dataset.gestureActive = 'true';
    trackEl.setPointerCapture?.(e.pointerId);
    queue(xFromPointer(e), false);
  });
  trackEl.addEventListener('pointermove', e => {
    if (!dragging) return;
    queue(xFromPointer(e), false);
  });
  const endDrag = e => {
    if (!dragging) return;
    dragging = false;
    delete trackEl.dataset.gestureActive;
    const finalX = e.type === 'pointerup' ? xFromPointer(e) : currentVal;
    clearTimeout(throttleTimer);
    throttleTimer = null;
    pendingVal = null;
    lastSentVal = null;
    queue(finalX, true);
    window.dispatchEvent(new CustomEvent('verb-control-end'));
  };
  trackEl.addEventListener('pointerup', endDrag);
  trackEl.addEventListener('pointercancel', endDrag);
  trackEl.addEventListener('keydown', e => {
    const step = e.shiftKey ? 0.1 : 0.01;
    if (e.key === 'ArrowLeft' || e.key === 'ArrowDown') { e.preventDefault(); commit(currentVal - step); }
    else if (e.key === 'ArrowRight' || e.key === 'ArrowUp') { e.preventDefault(); commit(currentVal + step); }
    else if (e.key === 'Home') { e.preventDefault(); commit(0); }
    else if (e.key === 'End') { e.preventDefault(); commit(1); }
  });
  numInput.addEventListener('change', () => {
    const n = Number(numInput.value.replace(',', '.'));
    if (Number.isFinite(n)) commit(n);
    else numInput.value = currentVal.toFixed(2);
  });
  numInput.addEventListener('keydown', e => {
    if (e.key === 'Enter') { e.preventDefault(); numInput.blur(); }
    else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); numInput.value = currentVal.toFixed(2); numInput.blur(); }
  });

  const syncFromStore = () => {
    if (dragging) return;
    const liveX = readSceneStateX(store.state, store.telemetry);
    paint(liveX.value, liveX.effective);
  };
  syncFromStore();

  return {
    effEl,
    numInput,
    trackEl,
    keyLabelsRow,
    syncFromStore,
    isDragging: () => dragging,
    dispose: () => {
      clearTimeout(throttleTimer);
      throttleTimer = null;
    }
  };
}

// Compact fixed-height Main window Scene State 1 bar (placed beneath the viewport on Main).
// Reserves constant height whether states exist or not so nothing in Main shifts.
export function mainSceneStateBar({ store }) {
  const state = store.state;
  const cap = sceneStatesCapability(state);
  const axis = cap.available ? sceneStateAxis(state) : null;

  if (!axis) {
    const inactiveText = cap.available ? 'No states · Edit room → Scene' : 'Unavailable';
    const inactiveTitle = cap.available
      ? 'Add Scene States in Edit room → Scene → Scene States (Preview)'
      : 'Scene States (Preview) require WebView contract 1.6 or newer.';
    return element('section', {
      className: 'main-scene-state-bar panel is-inactive',
      'data-main-scene-state': 'inactive',
      'aria-label': 'Scene State 1',
      title: inactiveTitle
    }, [
      element('div', { className: 'main-state-inactive-row' }, [
        element('span', { className: 'main-state-title', text: 'Scene State 1' }),
        element('span', { className: 'main-state-empty-note', text: inactiveText, title: inactiveTitle })
      ])
    ]);
  }

  const sliderCtrl = createSceneStateSlider({ store, axis, variant: 'main' });
  const phasePill = element('span', {
    className: 'state-phase-pill main-state-phase',
    'data-main-state-phase': 'ready'
  });

  const syncLive = () => {
    const st = mapSceneStatesStatus(store.state, store.telemetry);
    phasePill.textContent = st.phaseLabel;
    phasePill.dataset.mainStatePhase = st.phase;
    phasePill.dataset.tone = st.phaseTone;
    phasePill.title = st.statusTitle || `Scene States status: ${st.phaseLabel}`;
    sliderCtrl.syncFromStore();
  };
  syncLive();

  const titleText = `Scene State 1 · ${axis.name}`;
  const root = element('section', {
    className: 'main-scene-state-bar panel is-active',
    'data-main-scene-state': 'active',
    'aria-label': `Scene State 1 (${axis.name})`
  }, [
    element('div', { className: 'main-state-head' }, [
      element('span', { className: 'main-state-title', text: titleText, title: titleText }),
      phasePill,
      sliderCtrl.effEl,
      sliderCtrl.numInput
    ]),
    sliderCtrl.trackEl,
    sliderCtrl.keyLabelsRow
  ]);

  const off = store.subscribe(({ reason }) => {
    if (['status.load', 'snapshot', 'patch', 'sceneState'].includes(reason)) syncLive();
  });
  root.dispose = () => {
    sliderCtrl.dispose();
    off();
  };
  return root;
}

export function sceneStatesPanel({ store }) {
  const state = store.state;
  const cap = sceneStatesCapability(state);
  const axis = sceneStateAxis(state);
  const limits = { ...DEFAULT_STATE_LIMITS, ...(cap.limits || {}) };

  if (!cap.available) {
    const mapped = mapSceneStatesStatus(state, store.telemetry);
    return {
      hint: 'unavailable',
      nodes: [element('div', { className: 'scene-states-panel stack', 'data-scene-states': 'unavailable' }, [
        unavailable(state, 'scene.states', 'Scene States (Preview)'),
        note(mapped.statusTitle || mapped.reasonText || 'Scene States (Preview) require WebView contract 1.6 or newer.')
      ])]
    };
  }

  if (!axis) {
    const confirmBox = element('div', { className: 'state-confirm-box stack', hidden: true, 'data-state-bake-confirm-box': 'true' });
    const confirmText = element('small', {
      className: 'note',
      text: 'This scene has a baked path table. Defining Scene States pauses Bake while overrides exist (the saved table is kept).'
    });
    const confirmActions = element('div', { className: 'state-confirm-actions' }, [
      button('Add states anyway', async () => {
        confirmBox.hidden = true;
        store.view.stateBakeWarnAck = true;
        await store.command({ op: 'sceneStates.setAxis' });
      }, { className: 'primary', 'data-state-bake-confirm': 'true' }),
      button('Cancel', () => { confirmBox.hidden = true; }, { 'data-state-bake-cancel': 'true' })
    ]);
    confirmBox.append(confirmText, confirmActions);

    const addBtn = button('Add states', async () => {
      if (hasBakedTable(store.state, store.telemetry) && !store.view.stateBakeWarnAck) {
        confirmBox.hidden = false;
        return;
      }
      await store.command({ op: 'sceneStates.setAxis' });
    }, {
      className: 'primary',
      disabled: !store.ready,
      'data-state-add-axis': 'true',
      title: 'Create Scene State 1 with Key 0 (Base) and State 2'
    });

    return {
      hint: 'No states',
      nodes: [element('div', { className: 'scene-states-panel stack', 'data-scene-states': 'empty' }, [
        note('No states. Add Scene States to morph or switch room surface materials with Scene State 1.'),
        element('div', { className: 'state-empty-actions' }, [addBtn]),
        confirmBox
      ])]
    };
  }

  const keys = sortedStateKeys(axis);
  const editKeyIndex = store.view.page === 'edit' ? store.view.stateKeyEdit : null;
  const editKey = editKeyIndex ? findStateKey(axis, editKeyIndex) : null;
  const initialStatus = mapSceneStatesStatus(state, store.telemetry);
  const hintEl = element('small', { 'data-state-section-hint': 'true' });
  let lastHintText = '';
  const syncHint = (st = mapSceneStatesStatus(store.state, store.telemetry)) => {
    const liveAxis = sceneStateAxis(store.state);
    const liveCount = liveAxis ? sortedStateKeys(liveAxis).length : keys.length;
    const nextHint = `${liveCount} / ${limits.keys} · ${st.phaseLabel}`;
    if (nextHint !== lastHintText) {
      lastHintText = nextHint;
      hintEl.textContent = nextHint;
    }
  };
  syncHint(initialStatus);
  hintEl.dispose = store.subscribe(({ reason }) => {
    if (['status.load', 'snapshot', 'patch', 'sceneState'].includes(reason)) syncHint();
  });

  // ── Fixed-height status & telemetry slot (never collapses/expands on phase changes) ──
  const phasePill = element('span', { className: 'state-phase-pill', 'data-state-phase': initialStatus.phase });
  const memoryEl = element('span', { className: 'state-memory', 'data-state-memory': 'true', title: `State tail memory budget (${limits.stateMemoryMB} MB max)` });
  const statusBar = element('div', { className: 'state-status-bar' }, [phasePill, memoryEl]);
  const reasonNote = element('small', { className: 'note state-reason-note', 'data-state-reason-note': 'true' });
  const statusSlot = element('div', { className: 'state-status-slot', 'data-state-status-slot': 'true' }, [statusBar, reasonNote]);
  const badgesRow = element('div', { className: 'state-badges', hidden: true });

  // ── State control settings ──────────────────────────────────────────────────
  const nameInput = element('input', {
    type: 'text',
    value: axis.name,
    maxLength: 64,
    'aria-label': 'State control name',
    'data-focus-key': 'scene-state-axis-name',
    title: 'Scene State 1 control name (1–64 characters)'
  });
  const commitName = () => {
    const trimmed = nameInput.value.trim();
    if (!trimmed) { nameInput.value = axis.name; return; }
    if (trimmed !== axis.name) store.command({ op: 'sceneStates.setAxis', name: trimmed });
  };
  nameInput.addEventListener('change', commitName);
  nameInput.addEventListener('keydown', e => {
    if (e.key === 'Enter') { e.preventDefault(); nameInput.blur(); }
    else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); nameInput.value = axis.name; nameInput.blur(); }
  });

  const interpSeg = element('div', {
    className: 'path-shape-seg state-interp-seg',
    role: 'group',
    'aria-label': 'State interpolation'
  }, [
    ['linear', 'Linear', 'Linear blend between neighbouring keys'],
    ['smooth', 'Smooth', 'Smoothstep curve between neighbouring keys']
  ].map(([id, label, title]) => button(label, () => {
    if (axis.interp !== id) store.command({ op: 'sceneStates.setAxis', interp: id });
  }, {
    className: axis.interp === id ? 'active' : '',
    'aria-pressed': String(axis.interp === id),
    'data-state-interp': id,
    title
  })));

  const minMsSlider = slider(
    'Min transition',
    axis.minMs ?? 50,
    0,
    2000,
    1,
    minMs => store.command({ op: 'sceneStates.setAxis', minMs }),
    'ms',
    { resetValue: 50 }
  );
  minMsSlider.classList.add('state-minms-slider');
  minMsSlider.title = 'Minimum transition slew time (0–2000 ms, default 50 ms)';

  // ── Audition slider (shared engine, bidirectionally synced with Main & st1) ─
  const auditionCtrl = createSceneStateSlider({ store, axis, variant: 'edit' });
  const auditionBox = element('div', { className: 'state-audition-section' }, [
    element('div', { className: 'state-audition-head' }, [
      element('span', { className: 'state-subhead', text: 'Audition' }),
      auditionCtrl.effEl,
      auditionCtrl.numInput
    ]),
    auditionCtrl.trackEl,
    auditionCtrl.keyLabelsRow
  ]);

  // ── Keys list + inline "+ Add key" form ─────────────────────────────────────
  const canAddKey = keys.length < limits.keys;
  const addError = element('small', { className: 'note state-inline-error', hidden: true });
  const addNameInput = element('input', {
    type: 'text',
    value: `State ${keys.length + 1}`,
    maxLength: 64,
    'aria-label': 'New key name',
    placeholder: 'Key name',
    'data-state-new-key-name': 'true'
  });
  const addPosInput = element('input', {
    type: 'text',
    className: 'readout',
    inputMode: 'decimal',
    value: suggestNewKeyPosition(axis).toFixed(2),
    'aria-label': 'New key position',
    title: 'Key position k along Scene State 1 (0.01–1.00)',
    'data-state-new-key-pos': 'true'
  });
  let addFrom = 'base';
  const fromButtons = {};
  const fromSeg = element('div', {
    className: 'path-shape-seg state-from-seg',
    role: 'group',
    'aria-label': 'Initial overrides source'
  }, [
    ['base', 'Base', 'Start with base scene materials (no overrides)'],
    ['current', 'Current', 'Copy overrides from the nearest key at current Audition position']
  ].map(([id, label, title]) => {
    const b = button(label, () => {
      addFrom = id;
      for (const [k, btn] of Object.entries(fromButtons)) {
        btn.classList.toggle('active', k === id);
        btn.setAttribute('aria-pressed', String(k === id));
      }
    }, {
      className: addFrom === id ? 'active' : '',
      'aria-pressed': String(addFrom === id),
      'data-state-new-key-from': id,
      title
    });
    fromButtons[id] = b;
    return b;
  }));

  const addForm = element('div', { className: 'state-add-form stack', hidden: true, 'data-state-add-key-form': 'true' });
  const submitAddKey = async () => {
    const trimmed = addNameInput.value.trim();
    const pos = Number(addPosInput.value.replace(',', '.'));
    if (!trimmed) {
      addError.textContent = 'Enter a key name (1–64 characters).';
      addError.hidden = false;
      return;
    }
    if (!Number.isFinite(pos) || pos <= 0 || pos > 1) {
      addError.textContent = 'Position k must be between 0.01 and 1.00.';
      addError.hidden = false;
      return;
    }
    if (keys.some(k => Math.abs(k.pos - pos) <= 1e-4)) {
      addError.textContent = 'Another key already exists at this position.';
      addError.hidden = false;
      return;
    }
    addError.hidden = true;
    const reply = await store.command({ op: 'sceneStates.addKey', pos, name: trimmed, from: addFrom });
    if (reply?.kind === 'ack') {
      addForm.hidden = true;
      const created = reply.payload?.details?.key;
      if (Number.isInteger(created) && created > 0) {
        store.setView({ stateKeyEdit: created }, false);
      }
    } else if (reply?.payload?.message) {
      addError.textContent = reply.payload.message;
      addError.hidden = false;
    }
  };
  const onAddFormKeydown = e => {
    if (e.key === 'Enter') { e.preventDefault(); submitAddKey(); }
    else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); addForm.hidden = true; addError.hidden = true; }
  };
  addNameInput.addEventListener('keydown', onAddFormKeydown);
  addPosInput.addEventListener('keydown', onAddFormKeydown);
  addForm.append(
    row('Name', addNameInput),
    row('Position k', addPosInput),
    row('From', fromSeg),
    addError,
    element('div', { className: 'state-confirm-actions' }, [
      button('Add', submitAddKey, { className: 'primary', 'data-state-add-key-submit': 'true' }),
      button('Cancel', () => { addForm.hidden = true; addError.hidden = true; }, { 'data-state-add-key-cancel': 'true' })
    ])
  );

  const addKeyToggle = button('+ Add key', () => {
    addForm.hidden = !addForm.hidden;
    if (!addForm.hidden) {
      addNameInput.value = `State ${keys.length + 1}`;
      addPosInput.value = suggestNewKeyPosition(axis).toFixed(2);
      addError.hidden = true;
      addNameInput.focus();
      addNameInput.select?.();
    }
  }, {
    disabled: !canAddKey || !store.ready,
    'data-state-add-key-toggle': 'true',
    title: canAddKey ? 'Add a new state key (up to 3 keys in Preview)' : `Maximum of ${limits.keys} keys reached in Preview`
  });

  const keyReadyDots = new Map();
  const keyRowEls = new Map();
  const keySoundingEls = new Map();
  const keyRows = keys.map(k => {
    const isBase = k.index === 0;
    const isEditing = !isBase && editKeyIndex === k.index;
    const readyDot = element('i', { className: 'state-key-ready', 'data-key-state': 'ready', 'aria-hidden': 'true' });
    keyReadyDots.set(k.index, readyDot);
    const soundingBadge = element('span', {
      className: 'state-key-sounding',
      text: 'Live',
      hidden: true,
      'data-state-key-sounding': String(k.index),
      title: 'Currently sounding state key'
    });
    keySoundingEls.set(k.index, soundingBadge);
    const col = stateKeyColour(k.index);
    const labelText = isBase ? `Key 0 · ${k.name} (base)` : k.name;
    const metaText = isBase ? `k=${k.pos.toFixed(2)}` : `k=${k.pos.toFixed(2)} · ${k.overrides?.length || 0} ov`;
    const mainBtn = element('button', {
      type: 'button',
      className: `state-key-btn${isEditing ? ' active' : ''}`,
      'aria-pressed': String(isEditing),
      'data-state-key-select': String(k.index),
      title: isBase
        ? 'Base key 0 uses the scene base materials (click to exit key edit mode)'
        : (isEditing ? `Exit key edit mode for ${k.name}` : `Edit material overrides for ${k.name}`),
      onclick: () => {
        if (isBase) {
          if (store.view.stateKeyEdit != null) store.setView({ stateKeyEdit: null }, false);
        } else {
          store.setView({ stateKeyEdit: isEditing ? null : k.index }, false);
        }
      }
    }, [
      element('i', { className: 'state-key-dot', style: `background:${col}`, 'aria-hidden': 'true' }),
      element('span', { className: 'state-key-name', text: labelText }),
      element('span', { className: 'state-key-meta', text: metaText }),
      soundingBadge,
      readyDot
    ]);
    const canDelete = !isBase && keys.length > 2;
    const delBtn = isBase ? null : button('×', () => {
      if (store.view.stateKeyEdit === k.index) store.setView({ stateKeyEdit: null }, false);
      store.command({ op: 'sceneStates.removeKey', key: k.index });
    }, {
      className: 'state-key-del',
      disabled: !canDelete || !store.ready,
      'aria-label': `Remove key ${k.name}`,
      'data-state-remove-key': String(k.index),
      title: canDelete ? `Remove key ${k.name}` : 'At least 2 keys are required; use Remove states to clear Scene States.'
    });
    const headRow = element('div', { className: 'state-key-head' }, [mainBtn, delBtn]);

    let editRow = null;
    let keyError = null;
    if (!isBase) {
      keyError = element('small', {
        className: 'note state-inline-error state-key-error',
        hidden: true,
        'data-state-key-error': String(k.index)
      });
      const keyNameInput = element('input', {
        type: 'text',
        className: 'state-key-name-input',
        value: k.name,
        maxLength: 64,
        placeholder: 'Key name',
        'aria-label': `Key ${k.index} name`,
        'data-state-key-name': String(k.index),
        'data-focus-key': `scene-state-key-name-${k.index}`,
        title: 'Rename this state key (1–64 characters; Enter to apply, Esc to cancel)'
      });
      const keyPosInput = element('input', {
        type: 'text',
        className: 'readout state-key-pos-input',
        inputMode: 'decimal',
        value: k.pos.toFixed(2),
        'aria-label': `Key ${k.index} position`,
        'data-state-key-pos': String(k.index),
        'data-focus-key': `scene-state-key-pos-${k.index}`,
        title: 'Move this state key along Scene State 1 (0.01–1.00; Enter to apply, Esc to cancel)'
      });

      const showKeyError = msg => {
        keyError.textContent = msg;
        keyError.hidden = false;
      };
      let skipNameChange = false;
      const commitKeyName = async () => {
        const trimmed = keyNameInput.value.trim();
        if (!trimmed) {
          showKeyError('Enter a key name (1–64 characters).');
          return;
        }
        if (trimmed === k.name) {
          keyNameInput.value = k.name;
          keyError.hidden = true;
          return;
        }
        keyError.hidden = true;
        const reply = await store.command({ op: 'sceneStates.setKey', key: k.index, name: trimmed });
        if (reply?.kind === 'error') {
          showKeyError(reply.payload?.message || humanizeSceneStatesReason(reply.payload?.reasonCode) || 'Could not rename key.');
          return false;
        }
        return true;
      };
      keyNameInput.addEventListener('change', () => { if (!skipNameChange) commitKeyName(); });
      keyNameInput.addEventListener('keydown', e => {
        if (e.key === 'Enter') {
          e.preventDefault();
          skipNameChange = true;
          commitKeyName().then(ok => {
            if (ok && document.activeElement?.dataset?.focusKey === `scene-state-key-name-${k.index}`) {
              document.activeElement.blur();
            }
          }).finally(() => { skipNameChange = false; });
        } else if (e.key === 'Escape') {
          e.preventDefault();
          e.stopPropagation();
          skipNameChange = true;
          keyNameInput.value = k.name;
          keyError.hidden = true;
          keyNameInput.blur();
          skipNameChange = false;
        }
      });

      let skipPosChange = false;
      const commitKeyPos = async () => {
        const pos = Number(keyPosInput.value.replace(',', '.'));
        if (!Number.isFinite(pos) || pos <= 0 || pos > 1) {
          showKeyError('Position k must be between 0.01 and 1.00.');
          return;
        }
        if (Math.abs(pos - k.pos) <= 1e-6) {
          keyPosInput.value = k.pos.toFixed(2);
          keyError.hidden = true;
          return;
        }
        keyError.hidden = true;
        const reply = await store.command({ op: 'sceneStates.setKey', key: k.index, pos });
        if (reply?.kind === 'error') {
          showKeyError(reply.payload?.message || humanizeSceneStatesReason(reply.payload?.reasonCode) || 'Could not move key.');
          return false;
        }
        return true;
      };
      keyPosInput.addEventListener('change', () => { if (!skipPosChange) commitKeyPos(); });
      keyPosInput.addEventListener('keydown', e => {
        if (e.key === 'Enter') {
          e.preventDefault();
          skipPosChange = true;
          commitKeyPos().then(ok => {
            if (ok && document.activeElement?.dataset?.focusKey === `scene-state-key-pos-${k.index}`) {
              document.activeElement.blur();
            }
          }).finally(() => { skipPosChange = false; });
        } else if (e.key === 'Escape') {
          e.preventDefault();
          e.stopPropagation();
          skipPosChange = true;
          keyPosInput.value = k.pos.toFixed(2);
          keyError.hidden = true;
          keyPosInput.blur();
          skipPosChange = false;
        }
      });

      editRow = element('div', { className: 'state-key-edit-row' }, [
        keyNameInput,
        element('span', { className: 'state-key-pos-label', text: 'k' }),
        keyPosInput
      ]);
    }

    const rowEl = element('div', {
      className: `state-key-row${isEditing ? ' is-editing' : ''}${isBase ? ' is-base' : ''}`,
      'data-state-key-index': String(k.index),
      'data-sounding': 'false'
    }, [headRow, editRow, keyError]);
    keyRowEls.set(k.index, rowEl);
    return rowEl;
  });

  // ── Active key overrides list ───────────────────────────────────────────────
  const scene = state.document.scene;
  let editSummary = null;
  if (editKey) {
    const ovs = editKey.overrides || [];
    const ovItems = ovs.length
      ? ovs.map(ov => {
          const isGroup = 'group' in ov.target;
          const targetLabel = isGroup
            ? `Group: ${ov.target.group}`
            : `Material: ${materialDisplayName(scene.materials?.[ov.target.material]?.name || `#${ov.target.material}`)}`;
          const replLabel = materialDisplayName(scene.materials?.[ov.material]?.name || `#${ov.material}`);
          return element('div', { className: 'state-ov-item', 'data-state-ov-item': 'true' }, [
            element('span', {
              className: 'state-ov-text',
              text: `${targetLabel} → ${replLabel}`,
              title: `${targetLabel} → ${replLabel}. ${OVERRIDE_TARGET_HINT}`
            }),
            button('×', () => store.command({
              op: 'sceneStates.setOverride',
              key: editKey.index,
              target: ov.target,
              material: null
            }), {
              className: 'state-ov-clear',
              'aria-label': `Clear override for ${targetLabel}`,
              title: 'Remove this override'
            })
          ]);
        })
      : [element('p', {
          className: 'note',
          text: `Select a surface or group and pick a material in Selected → Material to override it for ${editKey.name}.`,
          title: OVERRIDE_TARGET_HINT
        })];
    editSummary = element('div', {
      className: 'state-edit-summary stack',
      style: `--state-key-col:${stateKeyColour(editKey.index)}`,
      'data-state-edit-summary': String(editKey.index)
    }, [
      element('div', { className: 'state-edit-summary-head' }, [
        element('span', { text: `Editing: ${editKey.name} (${ovs.length}/${limits.overrides})`, title: OVERRIDE_TARGET_HINT }),
        button('Done', () => store.setView({ stateKeyEdit: null }, false), {
          className: 'state-edit-done',
          title: 'Exit key edit mode (Esc)'
        })
      ]),
      ...ovItems,
      element('small', {
        className: 'note state-target-tip',
        'data-state-target-tip': 'true',
        text: OVERRIDE_TARGET_HINT,
        title: OVERRIDE_TARGET_HINT
      })
    ]);
  }

  // ── Remove states (with inline confirmation) ────────────────────────────────
  const removeConfirmBox = element('div', { className: 'state-confirm-box stack', hidden: true, 'data-state-remove-confirm-box': 'true' }, [
    element('small', { className: 'note', text: `Remove "${axis.name}" and all key overrides? This action can be undone.` }),
    element('div', { className: 'state-confirm-actions' }, [
      button('Remove', async () => {
        removeConfirmBox.hidden = true;
        if (store.view.stateKeyEdit != null) store.setView({ stateKeyEdit: null }, false);
        await store.command({ op: 'sceneStates.removeAxis' });
      }, { className: 'danger', 'data-state-remove-confirm': 'true' }),
      button('Cancel', () => { removeConfirmBox.hidden = true; }, { 'data-state-remove-cancel': 'true' })
    ])
  ]);
  const removeBtn = button('Remove states', () => {
    removeConfirmBox.hidden = !removeConfirmBox.hidden;
  }, {
    className: 'danger state-remove-btn',
    disabled: !store.ready,
    'data-state-remove-axis': 'true',
    title: 'Remove Scene State 1 and all its keys'
  });

  // ── Reactive telemetry sync ─────────────────────────────────────────────────
  const syncLive = () => {
    const st = mapSceneStatesStatus(store.state, store.telemetry);
    syncHint(st);
    phasePill.textContent = st.phaseLabel;
    phasePill.dataset.statePhase = st.phase;
    phasePill.dataset.tone = st.phaseTone;
    phasePill.title = st.statusTitle || `Scene States status: ${st.phaseLabel}`;
    memoryEl.textContent = st.memoryText;
    memoryEl.classList.toggle('warn', st.memoryWarn);

    // Fixed-height status note: never hidden, only text/tone/title change.
    reasonNote.textContent = st.statusNote;
    reasonNote.dataset.tone = st.reasonText ? st.phaseTone : 'muted';
    reasonNote.title = st.statusTitle;

    badgesRow.hidden = st.badges.length === 0;
    badgesRow.replaceChildren(...st.badges.map(b => element('span', {
      className: `state-badge state-badge-${b.tone}`,
      'data-state-badge': b.id,
      title: b.title,
      text: b.text
    })));

    for (const [kIdx, dot] of keyReadyDots) {
      const ks = st.keyStates.get(kIdx);
      const ksState = ks?.state || (st.phase === 'unavailable' ? 'unavailable' : 'ready');
      dot.dataset.keyState = ksState;
      dot.title = ks?.error ? `${ksState}: ${ks.error}` : `Key ${kIdx}: ${ksState}`;
    }

    const soundingIdx = st.soundingKey;
    for (const [kIdx, rowEl] of keyRowEls) {
      const isSounding = soundingIdx === kIdx;
      rowEl.classList.toggle('is-sounding', isSounding);
      rowEl.dataset.sounding = isSounding ? 'true' : 'false';
      const badge = keySoundingEls.get(kIdx);
      if (badge) badge.hidden = !isSounding;
    }

    auditionCtrl.syncFromStore();
  };
  syncLive();

  const root = element('div', { className: 'scene-states-panel stack', 'data-scene-states': 'active' }, [
    statusSlot,
    element('div', { className: 'state-axis-section stack' }, [
      row('State control name', nameInput),
      row('Interp', interpSeg),
      minMsSlider
    ]),
    auditionBox,
    element('div', { className: 'state-keys-section stack' }, [
      element('div', { className: 'state-keys-head' }, [
        element('span', { className: 'state-subhead', text: `Keys (${keys.length} / ${limits.keys})` }),
        addKeyToggle
      ]),
      element('div', { className: 'state-keys-list stack', role: 'group', 'aria-label': 'Scene state keys' }, keyRows),
      addForm,
      editSummary
    ]),
    element('div', { className: 'state-remove-wrap stack' }, [
      removeBtn,
      removeConfirmBox
    ]),
    badgesRow
  ]);

  const off = store.subscribe(({ reason }) => {
    if (['status.load', 'snapshot', 'patch', 'sceneState'].includes(reason)) syncLive();
  });
  root.dispose = () => {
    auditionCtrl.dispose();
    off();
  };

  return {
    hint: hintEl,
    nodes: [root]
  };
}
