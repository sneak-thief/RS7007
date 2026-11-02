'use strict';
/* RS7000 front panel: the Piano Roll window.
 *
 * While the Piano Roll button is on, the emulator watches the OS: when the OS edits the events of the current
 * pattern's track (EDIT in pattern mode), it sends that track's phrase as {"t":"proll", ...} and this window opens.
 * Notes, control changes, pitch bend, channel aftertouch and polyphonic aftertouch are shown and can be edited with
 * the mouse; every finished edit goes back as {"t":"proll_edit", ...} with the complete list of those events, and the
 * emulator writes the phrase into the OS's memory (it keeps the events that are not shown here: program changes,
 * system exclusive, RPN / NRPN, tempo).  ui/README.md has the messages, docs/PIANO_ROLL.md how it works.
 *
 * Mouse, in the note area:
 *   double-click empty space = new note (the length of the last note drawn or touched) - drag a note = move it (time
 *   and pitch, snapped) - drag its right end = length - click = select (Shift/Ctrl adds) - drag on empty space =
 *   select a rectangle - right-click a note, or Delete = remove - Alt+drag = copy.
 * In a controller lane: click or drag = draw values (snapped in time; they replace every value of the lane in the
 *   snap cells the pointer crosses) -
 *   right-click or Alt+drag = erase.  Velocity lane: drag a stem.
 * Wheel = scroll (Shift = across), Ctrl+wheel = zoom.  Ctrl+Z / Ctrl+Y = undo / redo.  Clicking a key plays it.
 */
window.RS7000PianoRoll = function (api) {
  const $ = (s, r) => (r || document).querySelector(s);
  const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
  const noteName = (n) => NOTE_NAMES[n % 12] + (Math.floor(n / 12) - 2);    // Yamaha naming: note 60 = C3
  const css = (v) => getComputedStyle(document.documentElement).getPropertyValue(v).trim();
  const clamp = (v, a, b) => Math.max(a, Math.min(b, v));

  // ---------------------------------------------------------------------------------------------- state
  let enabled = false;
  try { enabled = localStorage.getItem('rs7000.pianoRoll') === '1'; } catch (e) { /* ignore */ }
  const S = {
    open: false, info: null, rev: 0,
    notes: [], ctl: [],                        // {t, n, v, g} / {t, k: 'c' | 'b' | 'a' | 'p', c, v}
    sel: new Set(),                            // selected notes (objects)
    ppx: 0.1,                                  // pixels per tick (CSS px)
    row: 12,                                   // pixels per note row
    snap: 120,                                 // ticks (0 = off)
    lastLen: 240,
    lanes: [],                                 // visible lanes: 'vel', 'c7', 'b', 'a', 'p', ...
    undo: [], redo: [],
  };
  try { const l = JSON.parse(localStorage.getItem('rs7000.prLanes') || 'null'); if (Array.isArray(l)) S.lanes = l; } catch (e) { /* ignore */ }
  try { const s = +localStorage.getItem('rs7000.prSnap'); if (localStorage.getItem('rs7000.prSnap') !== null && s >= 0) S.snap = s; } catch (e) { /* ignore */ }

  // ---------------------------------------------------------------------------------------------- the window
  const win = document.createElement('div');
  win.className = 'pr-win'; win.id = 'pr-win'; win.hidden = true;
  win.setAttribute('role', 'dialog'); win.setAttribute('aria-label', 'Piano roll');
  win.innerHTML = `
    <div class="pr-head" id="pr-head">
      <span class="pr-title" id="pr-title">Piano Roll</span>
      <label class="pr-tool">Snap <select id="pr-snap">
        <option value="480">1/4</option><option value="240">1/8</option><option value="160">1/8T</option><option value="120">1/16</option>
        <option value="80">1/16T</option><option value="60">1/32</option><option value="30">1/64</option><option value="0">off</option></select></label>
      <span class="pr-tool"><button type="button" id="pr-zout" title="Zoom out (Ctrl+wheel)">&minus;</button><button type="button" id="pr-zin" title="Zoom in (Ctrl+wheel)">+</button></span>
      <span class="pr-tool"><button type="button" id="pr-undo" title="Undo (Ctrl+Z)">Undo</button><button type="button" id="pr-redo" title="Redo (Ctrl+Y)">Redo</button></span>
      <span class="pr-status" id="pr-status"></span>
      <button type="button" class="pr-close" id="pr-close" title="Close (turns the Piano Roll button off; turn it on to bring the window back)">&times;</button>
    </div>
    <div class="pr-body">
      <div class="pr-ruler-row"><div class="pr-corner"></div><canvas class="pr-ruler" id="pr-ruler"></canvas></div>
      <div class="pr-main">
        <canvas class="pr-keys" id="pr-keys"></canvas>
        <div class="pr-scroll" id="pr-scroll"><div class="pr-space" id="pr-space"></div><canvas class="pr-grid" id="pr-grid"></canvas></div>
      </div>
      <div class="pr-split" id="pr-split" title="Drag to share the height between notes and controllers"></div>
      <div class="pr-lanebar" id="pr-lanebar"></div>
      <div class="pr-lanes" id="pr-lanes"></div>
    </div>`;
  document.body.appendChild(win);
  const scroll = $('#pr-scroll', win), space = $('#pr-space', win), grid = $('#pr-grid', win), keys = $('#pr-keys', win);
  const ruler = $('#pr-ruler', win), lanesEl = $('#pr-lanes', win), laneBar = $('#pr-lanebar', win);
  const head = document.createElement('div'); head.className = 'pr-playhead'; head.hidden = true; $('.pr-body', win).appendChild(head);
  $('#pr-snap', win).value = String(S.snap);

  // geometry, remembered per browser
  const geo = { x: 60, y: 80, w: 900, h: 560, split: 0.66 };
  try { Object.assign(geo, JSON.parse(localStorage.getItem('rs7000.prWin') || '{}')); } catch (e) { /* ignore */ }
  function placeWin() {
    geo.w = clamp(geo.w, 420, Math.max(420, innerWidth)); geo.h = clamp(geo.h, 300, Math.max(300, innerHeight));
    geo.x = clamp(geo.x, -geo.w + 120, innerWidth - 60); geo.y = clamp(geo.y, 0, innerHeight - 40);
    Object.assign(win.style, { left: geo.x + 'px', top: geo.y + 'px', width: geo.w + 'px', height: geo.h + 'px' });
    win.style.setProperty('--pr-split', geo.split);
  }
  const saveGeo = () => { try { localStorage.setItem('rs7000.prWin', JSON.stringify(geo)); } catch (e) { /* ignore */ } };
  placeWin();
  // move by the title bar
  $('#pr-head', win).addEventListener('pointerdown', (e) => {
    if (e.target.closest('button, select, label')) return;
    const sx = e.clientX - geo.x, sy = e.clientY - geo.y;
    const mv = (ev) => { geo.x = ev.clientX - sx; geo.y = ev.clientY - sy; placeWin(); };
    const up = () => { removeEventListener('pointermove', mv); removeEventListener('pointerup', up); saveGeo(); };
    addEventListener('pointermove', mv); addEventListener('pointerup', up);
    e.preventDefault();
  });
  // resize from the edges and corners
  ['n', 's', 'e', 'w', 'ne', 'nw', 'se', 'sw'].forEach((d) => {
    const h = document.createElement('div'); h.className = 'pr-rs pr-rs-' + d; win.appendChild(h);
    h.addEventListener('pointerdown', (e) => {
      const g0 = { ...geo }, x0 = e.clientX, y0 = e.clientY;
      const mv = (ev) => {
        const dx = ev.clientX - x0, dy = ev.clientY - y0;
        if (d.includes('e')) geo.w = Math.max(420, g0.w + dx);
        if (d.includes('s')) geo.h = Math.max(300, g0.h + dy);
        if (d.includes('w')) { geo.w = Math.max(420, g0.w - dx); geo.x = g0.x + g0.w - geo.w; }
        if (d.includes('n')) { geo.h = Math.max(300, g0.h - dy); geo.y = g0.y + g0.h - geo.h; }
        placeWin();
      };
      const up = () => { removeEventListener('pointermove', mv); removeEventListener('pointerup', up); saveGeo(); };
      addEventListener('pointermove', mv); addEventListener('pointerup', up);
      e.preventDefault(); e.stopPropagation();
    });
  });
  // the split between notes and controller lanes
  $('#pr-split', win).addEventListener('pointerdown', (e) => {
    const body = $('.pr-body', win).getBoundingClientRect();
    const mv = (ev) => { geo.split = clamp((ev.clientY - body.top) / body.height, 0.2, 0.9); placeWin(); };
    const up = () => { removeEventListener('pointermove', mv); removeEventListener('pointerup', up); saveGeo(); };
    addEventListener('pointermove', mv); addEventListener('pointerup', up);
    e.preventDefault();
  });
  addEventListener('resize', () => { if (!win.hidden) placeWin(); });
  win.addEventListener('pointerdown', (e) => {
    win.classList.add('pr-front');
    // A tap does not focus the window on iPad as a click does on a desktop: without focus its keys (Cmd+Z, Delete,
    // Esc) would go to the panel.
    if (!e.target.closest('input, select, button') && !win.contains(document.activeElement)) win.focus({ preventScroll: true });
  });
  addEventListener('pointerdown', (e) => {            // and a tap outside it gives the keys back to the panel
    if (!win.contains(e.target) && win.contains(document.activeElement)) document.activeElement.blur();
  }, true);

  // ---------------------------------------------------------------------------------------------- helpers
  const len = () => (S.info ? S.info.len : 1920);
  const bar = () => (S.info ? S.info.bar : 1920);
  const beat = () => (S.info ? S.info.beat : 480);
  const snapT = (t, mode) => (S.snap ? (mode === 'floor' ? Math.floor(t / S.snap) : Math.round(t / S.snap)) * S.snap : Math.round(t));
  const colors = () => ({
    bg: css('--pr-bg') || '#1b1f28', bg2: css('--pr-bg2') || '#20252f', line: css('--pr-line') || '#2d333f', bar: css('--pr-bar') || '#62686F',
    note: css('--pr-note') || '#83F600', cc: css('--pr-cc') || '#FFDA00', pb: css('--pr-pb') || '#FF462A',
    cat: css('--pr-cat') || '#B7BD0D', pat: css('--pr-pat') || '#B0ACA3', text: css('--pr-text') || '#d8dbe0', sel: css('--pr-sel') || '#ffffff',
  });
  function sizeCanvas(cv, w, h) {
    const dpr = window.devicePixelRatio || 1;
    const W = Math.max(1, Math.round(w * dpr)), H = Math.max(1, Math.round(h * dpr));
    if (cv.width !== W || cv.height !== H) { cv.width = W; cv.height = H; }
    cv.style.width = w + 'px'; cv.style.height = h + 'px';
    const c = cv.getContext('2d'); c.setTransform(dpr, 0, 0, dpr, 0, 0);
    return c;
  }
  const xOf = (t) => t * S.ppx - scroll.scrollLeft;
  const tOf = (x) => (x + scroll.scrollLeft) / S.ppx;
  const yOf = (n) => (127 - n) * S.row - scroll.scrollTop;
  const nOf = (y) => 127 - Math.floor((y + scroll.scrollTop) / S.row);

  // lanes: id -> what it shows
  function laneDef(id) {
    if (id === 'vel') return { id, name: 'Velocity', kind: 'vel', max: 127, min: 1 };
    if (id === 'b') return { id, name: 'Pitch Bend', kind: 'b', max: 16383, min: 0, mid: 8192 };
    if (id === 'a') return { id, name: 'Channel AT', kind: 'a', max: 127, min: 0 };
    if (id === 'p') return { id, name: 'Poly AT', kind: 'p', max: 127, min: 0 };
    if (/^c\d+$/.test(id)) { const c = +id.slice(1); return { id, name: 'CC ' + c + (CC_NAMES[c] ? ' ' + CC_NAMES[c] : ''), kind: 'c', cc: c, max: 127, min: 0 }; }
    return null;
  }
  const CC_NAMES = { 1: 'Mod', 5: 'Porta', 7: 'Vol', 10: 'Pan', 11: 'Expr', 64: 'Sustain', 71: 'Reso', 72: 'Rel', 73: 'Atk', 74: 'Cutoff',
                     75: 'Dec', 76: 'LFO spd', 77: 'LFO dep', 91: 'Rev', 93: 'Cho', 94: 'Var' };
  const ctlMatch = (L, e) => (L.kind === 'c' ? e.k === 'c' && e.c === L.cc : e.k === L.kind);
  const laneColor = (L, C) => (L.kind === 'vel' ? C.note : L.kind === 'c' ? C.cc : L.kind === 'b' ? C.pb : L.kind === 'a' ? C.cat : C.pat);

  // ---------------------------------------------------------------------------------------------- lane bar (toggles)
  function lanesPresent() {
    const ids = new Set(['vel', 'b', 'a', 'p']);
    S.ctl.forEach((e) => ids.add(e.k === 'c' ? 'c' + e.c : e.k));
    S.lanes.forEach((l) => ids.add(l));
    const order = (id) => (id === 'vel' ? -3 : id === 'b' ? 200 : id === 'a' ? 201 : id === 'p' ? 202 : +id.slice(1));
    return [...ids].filter(laneDef).sort((a, b) => order(a) - order(b));
  }
  function renderLaneBar() {
    const C = colors();
    laneBar.innerHTML = '';
    lanesPresent().forEach((id) => {
      const L = laneDef(id), b = document.createElement('button');
      const n = L.kind === 'vel' ? S.notes.length : S.ctl.filter((e) => ctlMatch(L, e)).length;
      b.type = 'button'; b.className = 'pr-chip'; b.dataset.lane = id;
      b.setAttribute('aria-pressed', S.lanes.includes(id));
      b.style.setProperty('--chip', laneColor(L, C));
      b.textContent = L.name + (n ? ' (' + n + ')' : '');
      b.title = (S.lanes.includes(id) ? 'Hide' : 'Show') + ' the ' + L.name + ' lane';
      b.onclick = () => { toggleLane(id); };
      laneBar.appendChild(b);
    });
    const add = document.createElement('select');
    add.className = 'pr-addcc'; add.title = 'Show a lane for another controller';
    add.append(new Option('+ CC lane', ''));
    for (let c = 0; c < 128; c++) if (!lanesPresent().includes('c' + c)) add.append(new Option('CC ' + c + (CC_NAMES[c] ? ' ' + CC_NAMES[c] : ''), 'c' + c));
    add.onchange = () => { if (add.value) toggleLane(add.value, true); };
    laneBar.appendChild(add);
  }
  function toggleLane(id, on) {
    const i = S.lanes.indexOf(id);
    if (on === undefined) on = i < 0;
    if (on && i < 0) S.lanes.push(id);
    if (!on && i >= 0) S.lanes.splice(i, 1);
    try { localStorage.setItem('rs7000.prLanes', JSON.stringify(S.lanes)); } catch (e) { /* ignore */ }
    renderLaneBar(); buildLanes(); draw();
  }

  // ---------------------------------------------------------------------------------------------- lanes (bottom)
  let laneCanvases = [];
  function buildLanes() {
    lanesEl.innerHTML = '';
    laneCanvases = lanesPresent().filter((id) => S.lanes.includes(id)).map((id) => {
      const row = document.createElement('div'); row.className = 'pr-lane';
      const lab = document.createElement('div'); lab.className = 'pr-lane-label'; lab.textContent = laneDef(id).name;
      const cv = document.createElement('canvas'); cv.className = 'pr-lane-cv'; cv.dataset.lane = id;
      row.append(lab, cv); lanesEl.appendChild(row);
      laneEvents(cv, laneDef(id));
      return { cv, L: laneDef(id) };
    });
    lanesEl.classList.toggle('pr-empty', !laneCanvases.length);
  }

  // ---------------------------------------------------------------------------------------------- drawing
  function draw() {
    if (win.hidden) return;
    const C = colors();
    const vw = scroll.clientWidth, vh = scroll.clientHeight;
    space.style.width = Math.max(vw, Math.ceil((len() + bar()) * S.ppx)) + 'px';
    space.style.height = 128 * S.row + 'px';
    // grid + notes
    const g = sizeCanvas(grid, vw, vh);
    g.fillStyle = C.bg; g.fillRect(0, 0, vw, vh);
    const n0 = clamp(nOf(vh), 0, 127), n1 = clamp(nOf(0), 0, 127);
    for (let n = n0; n <= n1; n++) {
      if ([1, 3, 6, 8, 10].includes(n % 12)) { g.fillStyle = C.bg2; g.fillRect(0, yOf(n), vw, S.row); }
      if (n % 12 === 0) { g.fillStyle = C.line; g.fillRect(0, yOf(n) + S.row - 1, vw, 1); }
    }
    timeLines(g, vw, vh, C);
    g.fillStyle = 'rgba(0,0,0,0.35)';                                    // beyond the phrase end
    const xe = xOf(len()); if (xe < vw) g.fillRect(Math.max(0, xe), 0, vw - Math.max(0, xe), vh);
    const t0 = tOf(0), t1 = tOf(vw);
    S.notes.forEach((nt) => {
      if (nt.t > t1 || nt.t + nt.g < t0 || nt.n < n0 - 1 || nt.n > n1 + 1) return;
      const x = xOf(nt.t), y = yOf(nt.n), w = Math.max(3, nt.g * S.ppx);
      g.globalAlpha = 0.45 + 0.55 * nt.v / 127;
      g.fillStyle = C.note; g.fillRect(x, y + 1, w, S.row - 2);
      g.globalAlpha = 1;
      g.strokeStyle = S.sel.has(nt) ? C.sel : 'rgba(0,0,0,0.6)'; g.lineWidth = S.sel.has(nt) ? 2 : 1;
      g.strokeRect(x + 0.5, y + 1.5, w - 1, S.row - 3);
      if (w > 34 && S.row >= 10) { g.fillStyle = '#111'; g.font = '9px system-ui, sans-serif'; g.fillText(noteName(nt.n), x + 3, y + S.row - 3); }
    });
    // poly aftertouch marks on their notes' rows
    S.ctl.forEach((e) => {
      if (e.k !== 'p' || e.t < t0 || e.t > t1 || e.c < n0 || e.c > n1) return;
      const x = xOf(e.t), y = yOf(e.c);
      g.fillStyle = C.pat; g.fillRect(x - 1, y + S.row - 2 - (S.row - 3) * e.v / 127, 3, (S.row - 3) * e.v / 127);
    });
    if (rubber) { g.strokeStyle = C.sel; g.setLineDash([4, 3]); g.strokeRect(rubber.x + 0.5, rubber.y + 0.5, rubber.w, rubber.h); g.setLineDash([]); }
    // keyboard
    const kh = vh, kw = keys.clientWidth || 52;
    const k = sizeCanvas(keys, kw, kh);
    k.fillStyle = '#e9e9e4'; k.fillRect(0, 0, kw, kh);
    for (let n = n0; n <= n1; n++) {
      const y = yOf(n), black = [1, 3, 6, 8, 10].includes(n % 12);
      if (black) { k.fillStyle = '#242935'; k.fillRect(0, y, kw * 0.62, S.row); }
      k.fillStyle = '#9a9a96'; if (n % 12 === 0 || n % 12 === 5) k.fillRect(0, y + S.row - 1, kw, 1);
      if (n % 12 === 0 && S.row >= 8) { k.fillStyle = '#242935'; k.font = '9px system-ui, sans-serif'; k.fillText(noteName(n), kw - 24, y + S.row - 2); }
      if (playing === n) { k.fillStyle = C.note; k.fillRect(0, y, kw, S.row); }
    }
    // ruler
    const rw = ruler.clientWidth || vw, rh = ruler.clientHeight || 18;
    const r = sizeCanvas(ruler, rw, rh);
    r.fillStyle = '#2a2f3a'; r.fillRect(0, 0, rw, rh);
    r.fillStyle = C.text; r.font = '10px system-ui, sans-serif';
    for (let b = Math.floor(t0 / bar()); b * bar() <= Math.min(t1, len() + bar()); b++) {
      const x = xOf(b * bar()); r.fillRect(x, 4, 1, rh - 4); r.fillText(String(b + 1), x + 3, 12);
    }
    const xl = xOf(len()); r.fillStyle = C.pb; r.fillRect(xl - 1, 0, 2, rh);
    // controller lanes
    laneCanvases.forEach(({ cv, L }) => drawLane(cv, L, C));
    drawHead();
  }
  // ---------------------------------------------------------------------------------------------- play head
  // {"t":"proll_pos"} from the emulator: the sequencer's position (ticks from the top, the bar within the pattern),
  // whether it plays, its rate (ticks per second) and the sound queued in the emulator.  While playing the line moves
  // every frame from the last report; it stands where the sound being heard is (the emulator's and this page's
  // queued sound taken off), folded into the phrase (a phrase shorter than the pattern repeats in it).
  let P = null, headRaf = 0;
  function headTick() {
    if (!P || !S.info) return null;
    const b = bar(), L = len();
    let p = P.tick < 0 ? 0 : P.bar * b + (P.tick % b);
    if (P.play && P.rate > 0) {
      const ahead = Math.min(0.25, (performance.now() - P.at) / 1000);                  // (never far past the last report)
      p += P.rate * (ahead - P.delay - (api.audioDelay ? api.audioDelay() : 0));
    }
    return ((p % L) + L) % L;
  }
  function drawHead() {
    const t = win.hidden ? null : headTick();
    if (t === null) { head.hidden = true; return; }
    const x = xOf(t), kw = keys.offsetWidth || 52;
    head.hidden = x < 0 || x > scroll.clientWidth;
    head.style.left = (kw + x) + 'px';
  }
  function headLoop() {
    headRaf = 0;
    drawHead();
    if (P && P.play && !win.hidden) headRaf = requestAnimationFrame(headLoop);
  }
  function position(m) {
    P = { tick: m.tick, bar: m.bar || 0, play: !!m.play, rate: +m.rate || 0, delay: +m.delay || 0, at: performance.now() };
    if (!headRaf) headLoop();
  }
  function timeLines(g, w, h, C) {
    const t0 = tOf(0), t1 = tOf(w);
    const step = S.snap && S.snap * S.ppx >= 6 ? S.snap : beat() * S.ppx >= 6 ? beat() : bar();
    for (let t = Math.floor(t0 / step) * step; t <= t1; t += step) {
      const x = Math.round(xOf(t));
      g.fillStyle = t % bar() === 0 ? C.bar : t % beat() === 0 ? '#3a4150' : C.line;
      g.fillRect(x, 0, 1, h);
    }
  }
  function drawLane(cv, L, C) {
    const w = cv.clientWidth || scroll.clientWidth, h = cv.clientHeight || 60;
    const g = sizeCanvas(cv, w, h);
    g.fillStyle = C.bg; g.fillRect(0, 0, w, h);
    timeLines(g, w, h, C);
    const col = laneColor(L, C), vy = (v) => h - 2 - (h - 4) * (v - L.min) / (L.max - L.min);
    if (L.mid !== undefined) { g.fillStyle = C.line; g.fillRect(0, Math.round(vy(L.mid)), w, 1); }
    const xe = xOf(len()); if (xe < w) { g.fillStyle = 'rgba(0,0,0,0.35)'; g.fillRect(Math.max(0, xe), 0, w, h); }
    g.fillStyle = col; g.strokeStyle = col;
    if (L.kind === 'vel') {
      S.notes.forEach((nt) => {
        const x = Math.round(xOf(nt.t)); if (x < -4 || x > w + 4) return;
        const y = vy(nt.v);
        g.globalAlpha = S.sel.size && !S.sel.has(nt) ? 0.45 : 1;
        g.fillRect(x, y, 2, h - y); g.fillRect(x - 2, y - 1, 6, 3);
      });
      g.globalAlpha = 1;
      return;
    }
    const ev = S.ctl.filter((e) => ctlMatch(L, e)).sort((a, b) => a.t - b.t);
    if (L.kind === 'p') {                       // separate notes: stems with the note name
      ev.forEach((e) => { const x = Math.round(xOf(e.t)), y = vy(e.v); g.fillRect(x, y, 2, h - y); g.fillRect(x - 2, y - 1, 6, 3); });
      g.fillStyle = C.text; g.font = '9px system-ui, sans-serif';
      ev.forEach((e) => { const x = xOf(e.t); if (x > -20 && x < w) g.fillText(noteName(e.c), x + 4, Math.max(10, vy(e.v) + 2)); });
      return;
    }
    // a step line: the value holds until the next event
    g.globalAlpha = 0.28; g.beginPath(); g.moveTo(0, h);
    let prevY = null;
    ev.forEach((e) => { const x = xOf(e.t), y = vy(e.v); if (prevY === null) g.lineTo(x, h); else g.lineTo(x, prevY); g.lineTo(x, y); prevY = y; });
    if (prevY !== null) { g.lineTo(w, prevY); g.lineTo(w, h); g.closePath(); g.fill(); }
    g.globalAlpha = 1; g.lineWidth = 1.5; g.beginPath();
    prevY = null;
    ev.forEach((e) => { const x = xOf(e.t), y = vy(e.v); if (prevY === null) g.moveTo(x, y); else { g.lineTo(x, prevY); g.lineTo(x, y); } prevY = y; });
    if (prevY !== null) g.lineTo(w, prevY);
    g.stroke();
    ev.forEach((e) => { const x = xOf(e.t); if (x > -4 && x < w + 4) g.fillRect(x - 2, vy(e.v) - 2, 5, 5); });
  }
  let raf = 0;
  const redraw = () => { if (!raf) raf = requestAnimationFrame(() => { raf = 0; draw(); }); };
  scroll.addEventListener('scroll', redraw);
  if (window.ResizeObserver) new ResizeObserver(redraw).observe(win);

  // ---------------------------------------------------------------------------------------------- editing: history + sending
  const snapshot = () => JSON.stringify({ n: S.notes.map((x) => [x.t, x.n, x.v, x.g]), c: S.ctl.map((x) => [x.t, x.k, x.c, x.v]) });
  function restore(s) {
    const o = JSON.parse(s);
    S.notes = o.n.map(([t, n, v, g]) => ({ t, n, v, g }));
    S.ctl = o.c.map(([t, k, c, v]) => ({ t, k, c, v }));
    S.sel.clear();
  }
  let before = null;                           // the state at the start of a gesture
  const begin = () => { before = snapshot(); };
  function commit() {
    if (before === null) return;
    const now = snapshot();
    if (now !== before) { S.undo.push(before); if (S.undo.length > 200) S.undo.shift(); S.redo = []; sendEdit(); }
    before = null;
    renderLaneBar(); draw();
  }
  function sendEdit() {
    const ev = [];
    S.notes.forEach((x) => ev.push([Math.round(x.t), 'n', x.n, x.v, Math.max(1, Math.round(x.g))]));
    S.ctl.forEach((x) => ev.push(x.k === 'b' || x.k === 'a' ? [Math.round(x.t), x.k, x.v] : [Math.round(x.t), x.k, x.c, x.v]));
    ev.sort((a, b) => a[0] - b[0]);
    api.send({ t: 'proll_edit', rev: S.rev, key: S.info && S.info.key, ev });
    status('sending ...');
  }
  function undo() { if (!S.undo.length || !editable()) return; S.redo.push(snapshot()); restore(S.undo.pop()); sendEdit(); renderLaneBar(); draw(); }
  function redo() { if (!S.redo.length || !editable()) return; S.undo.push(snapshot()); restore(S.redo.pop()); sendEdit(); renderLaneBar(); draw(); }
  $('#pr-undo', win).onclick = undo; $('#pr-redo', win).onclick = redo;
  function status(t) { $('#pr-status', win).textContent = t; }

  // ---------------------------------------------------------------------------------------------- note area mouse
  let drag = null, rubber = null, playing = -1;
  const hitNote = (x, y) => {
    const t = tOf(x), n = nOf(y);
    let best = null;
    for (let i = S.notes.length - 1; i >= 0; i--) { const nt = S.notes[i]; if (nt.n === n && t >= nt.t && t <= nt.t + Math.max(nt.g, 3 / S.ppx)) { best = nt; break; } }
    return best;
  };
  const local = (e, el) => { const r = el.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
  grid.addEventListener('contextmenu', (e) => e.preventDefault());
  const editable = () => S.info && !S.info.readonly;
  grid.addEventListener('pointerdown', (e) => {
    if (!S.info) return;
    if (!editable() && e.button !== 0) return;
    const [x, y] = local(e, grid);
    const nt = hitNote(x, y);
    if (e.button === 2) { if (nt && editable()) { begin(); S.notes.splice(S.notes.indexOf(nt), 1); S.sel.delete(nt); commit(); } return; }
    if (e.button !== 0) return;
    grid.setPointerCapture(e.pointerId);
    if (nt && !editable()) { S.sel = new Set([nt]); playNote(nt.n); draw(); return; }
    if (nt) {
      if (!S.sel.has(nt)) { if (!(e.shiftKey || e.ctrlKey || e.metaKey)) S.sel.clear(); S.sel.add(nt); }
      else if (e.ctrlKey || e.metaKey) { S.sel.delete(nt); draw(); return; }
      begin();
      const edge = x > xOf(nt.t + nt.g) - 6 && nt.g * S.ppx > 10;
      if (e.altKey) {                                    // copy: the copies stay, the originals are dragged
        const copies = [...S.sel].map((o) => ({ ...o }));
        S.notes.push(...copies);
      }
      drag = { kind: edge ? 'len' : 'move', x0: x, y0: y, t0: tOf(x), n0: nOf(y), ref: nt, orig: [...S.sel].map((o) => [o, o.t, o.n, o.g]) };
      S.lastLen = nt.g;
      playNote(nt.n);
    } else {
      if (!(e.shiftKey || e.ctrlKey || e.metaKey)) S.sel.clear();
      drag = { kind: 'rubber', x0: x, y0: y, keep: new Set(S.sel) };
    }
    draw();
  });
  grid.addEventListener('pointermove', (e) => {
    const [x, y] = local(e, grid);
    if (!drag) { const nt = hitNote(x, y); grid.style.cursor = nt && x > xOf(nt.t + nt.g) - 6 && nt.g * S.ppx > 10 ? 'ew-resize' : nt ? 'move' : 'default'; return; }
    if (drag.kind === 'rubber') {
      rubber = { x: Math.min(x, drag.x0), y: Math.min(y, drag.y0), w: Math.abs(x - drag.x0), h: Math.abs(y - drag.y0) };
      const ta = tOf(rubber.x), tb = tOf(rubber.x + rubber.w), na = nOf(rubber.y + rubber.h), nb = nOf(rubber.y);
      S.sel = new Set(drag.keep);
      S.notes.forEach((nt) => { if (nt.n >= na && nt.n <= nb && nt.t < tb && nt.t + nt.g > ta) S.sel.add(nt); });
      redraw(); return;
    }
    if (drag.kind === 'move') {
      const ref = drag.orig.find((o) => o[0] === drag.ref);
      let dt = snapT(ref[1] + tOf(x) - drag.t0) - ref[1];
      const dn = nOf(y) - drag.n0;
      const minT = Math.min(...drag.orig.map((o) => o[1])); dt = Math.max(dt, -minT);
      const maxT = Math.max(...drag.orig.map((o) => o[1])); dt = Math.min(dt, len() - 1 - maxT);
      const lo = Math.min(...drag.orig.map((o) => o[2])), hi = Math.max(...drag.orig.map((o) => o[2]));
      const dnn = clamp(dn, -lo, 127 - hi);
      drag.orig.forEach(([o, t, n]) => { o.t = t + dt; o.n = n + dnn; });
      if (dnn !== drag.lastDn) { drag.lastDn = dnn; playNote(drag.ref.n); }
    } else if (drag.kind === 'len') {
      const ref = drag.orig.find((o) => o[0] === drag.ref);
      const end = Math.max(ref[1] + 1, S.snap ? snapT(tOf(x)) : tOf(x));
      const dg = end - (ref[1] + ref[3]);
      drag.orig.forEach(([o, , , g]) => { o.g = Math.max(S.snap ? Math.min(S.snap, g) : 1, Math.round(g + dg)); });
      S.lastLen = drag.ref.g;
    }
    redraw();
  });
  grid.addEventListener('pointerup', () => {
    stopNote();
    if (!drag) return;
    if (drag.kind === 'rubber') { rubber = null; drag = null; draw(); return; }
    drag = null; commit();
  });
  grid.addEventListener('dblclick', (e) => {
    if (!editable()) return;
    const [x, y] = local(e, grid);
    if (hitNote(x, y)) return;
    const t = snapT(tOf(x), 'floor'), n = nOf(y);
    if (t < 0 || t >= len() || n < 0 || n > 127) return;
    begin();
    const nt = { t, n, v: S.lastVel || 100, g: S.lastLen || S.snap || 120 };
    S.notes.push(nt); S.sel = new Set([nt]);
    commit(); playNote(n); setTimeout(stopNote, 200);
  });

  // ---------------------------------------------------------------------------------------------- lanes mouse
  function laneEvents(cv, L) {
    cv.addEventListener('contextmenu', (e) => e.preventDefault());
    cv.addEventListener('pointerdown', (e) => {
      if (!editable() || (e.button !== 0 && e.button !== 2)) return;
      cv.setPointerCapture(e.pointerId);
      begin();
      const erase = e.button === 2 || e.altKey;
      const h = cv.clientHeight;
      const vOf = (y) => Math.round(clamp(L.min + (L.max - L.min) * (h - 2 - y) / (h - 4), L.min, L.max));
      let last = null;
      const act = (ev) => {
        const [x, y] = local(ev, cv);
        const t = clamp(snapT(tOf(x), 'floor'), 0, len() - 1);
        if (L.kind === 'vel') {
          const near = S.notes.filter((nt) => Math.abs(xOf(nt.t) - x) <= 4 && (!S.sel.size || S.sel.has(nt)));
          (near.length ? near : S.notes.filter((nt) => Math.abs(xOf(nt.t) - x) <= 4)).forEach((nt) => { nt.v = Math.max(1, vOf(y)); S.lastVel = nt.v; });
        } else {
          // draw from the last point to this one, one event per snap step
          const steps = last === null ? [t] : (() => { const a = []; const s = S.snap || 30; const d = t >= last.t ? s : -s; for (let u = last.t + d; d > 0 ? u <= t : u >= t; u += d) a.push(u); if (!a.length || a[a.length - 1] !== t) a.push(t); return a; })();
          // Everything this lane has in the snap cells the pointer has crossed goes, wherever it sits in the cell:
          // values recorded on the RS7000 are not on the grid (a value only replaced at the exact snap tick left
          // the recorded ones standing between the new points, and they could not be reached with the mouse).
          const cell = S.snap || 30, slop = S.snap ? 0 : 3 / S.ppx;          // (snap off: 3 px either side)
          // (the point written at the previous position stays: the cells from it to here are cleared, not its own)
          const [from, to] = last === null || t === last.t ? [t - slop, t + cell]
            : t > last.t ? [last.t + 0.5, t + cell] : [t - slop, last.t];
          const mine = (q) => ctlMatch(L, q) && (L.kind !== 'p' || q.c === polyNote());
          S.ctl = S.ctl.filter((q) => !(mine(q) && q.t >= from && q.t < to));
          steps.forEach((u) => {
            if (!erase) {
              const v = last === null ? vOf(y) : Math.round(last.v + (vOf(y) - last.v) * (u - last.t) / ((t - last.t) || 1));
              S.ctl.push(L.kind === 'c' ? { t: u, k: 'c', c: L.cc, v } : L.kind === 'p' ? { t: u, k: 'p', c: polyNote(), v } : { t: u, k: L.kind, c: 0, v });
            }
          });
          last = { t, v: vOf(y) };
        }
        redraw();
      };
      act(e);
      const mv = (ev) => act(ev);
      const up = () => { cv.removeEventListener('pointermove', mv); cv.removeEventListener('pointerup', up); commit(); };
      cv.addEventListener('pointermove', mv); cv.addEventListener('pointerup', up);
    });
  }
  // poly aftertouch drawn in its lane belongs to the selected note (or the note played last)
  const polyNote = () => { const s = [...S.sel][0]; return s ? s.n : playing >= 0 ? playing : lastPlayed; };
  let lastPlayed = 60;

  // ---------------------------------------------------------------------------------------------- keys, wheel, keyboard
  function playNote(n) {
    stopNote();
    if (!S.info) return;
    playing = n; lastPlayed = n;
    api.send({ t: 'midi', b: [0x90 | (S.info.ch & 15), n, 100] });
    redraw();
  }
  function stopNote() {
    if (playing < 0 || !S.info) return;
    api.send({ t: 'midi', b: [0x80 | (S.info.ch & 15), playing, 64] });
    playing = -1; redraw();
  }
  keys.addEventListener('pointerdown', (e) => { const [, y] = local(e, keys); playNote(clamp(nOf(y), 0, 127)); keys.setPointerCapture(e.pointerId); });
  keys.addEventListener('pointerup', stopNote);
  keys.addEventListener('wheel', (e) => { scroll.scrollTop += e.deltaY; e.preventDefault(); }, { passive: false });
  function zoom(f, cx) {
    const t = tOf(cx === undefined ? scroll.clientWidth / 2 : cx);
    S.ppx = clamp(S.ppx * f, 0.01, 2);
    draw();
    scroll.scrollLeft = t * S.ppx - (cx === undefined ? scroll.clientWidth / 2 : cx);
    draw();
  }
  scroll.addEventListener('wheel', (e) => {
    if (e.ctrlKey || e.metaKey) { e.preventDefault(); zoom(e.deltaY < 0 ? 1.25 : 0.8, local(e, scroll)[0]); }
    else if (e.shiftKey) { e.preventDefault(); scroll.scrollLeft += e.deltaY || e.deltaX; }
  }, { passive: false });
  lanesEl.addEventListener('wheel', (e) => {
    if (e.ctrlKey || e.metaKey) { e.preventDefault(); zoom(e.deltaY < 0 ? 1.25 : 0.8); }
    else { e.preventDefault(); scroll.scrollLeft += e.deltaX || e.deltaY; }
  }, { passive: false });
  $('#pr-zin', win).onclick = () => zoom(1.25);
  $('#pr-zout', win).onclick = () => zoom(0.8);
  $('#pr-snap', win).onchange = (e) => { S.snap = +e.target.value; try { localStorage.setItem('rs7000.prSnap', String(S.snap)); } catch (x) { /* ignore */ } draw(); };
  win.tabIndex = -1;
  win.addEventListener('keydown', (e) => {
    const k = e.key.toLowerCase();
    if ((e.ctrlKey || e.metaKey) && k === 'z') { e.preventDefault(); e.shiftKey ? redo() : undo(); }
    else if ((e.ctrlKey || e.metaKey) && k === 'y') { e.preventDefault(); redo(); }
    else if ((e.ctrlKey || e.metaKey) && k === 'a') { e.preventDefault(); S.sel = new Set(S.notes); draw(); }
    else if (e.key === 'Delete' || e.key === 'Backspace') {
      if (!S.sel.size || !editable()) return;
      e.preventDefault(); begin(); S.notes = S.notes.filter((nt) => !S.sel.has(nt)); S.sel.clear(); commit();
    } else if (e.key === 'Escape') { S.sel.clear(); draw(); }
    else return;
    e.stopPropagation();                                 // (the panel's own keyboard shortcuts stay out of the editor)
  });
  win.addEventListener('keyup', (e) => e.stopPropagation());
  // The × does what the toolbar's Piano Roll button does when it turns off: the window goes and the button shows
  // off.  The emulator keeps following the edit, so turning the button on again brings the window straight back.
  $('#pr-close', win).onclick = () => setEnabled(false);

  // ---------------------------------------------------------------------------------------------- from the emulator
  function show() {
    if (!win.hidden) return;
    win.hidden = false; placeWin(); renderLaneBar(); buildLanes();
    if (S.firstShow !== false) {                        // scroll to the notes (or around C3)
      S.firstShow = false;
    }
    draw(); centre();
  }
  function hide() { stopNote(); win.hidden = true; }
  function centre() {
    const ns = S.notes.map((x) => x.n), mid = ns.length ? (Math.min(...ns) + Math.max(...ns)) / 2 : 60;
    scroll.scrollTop = (127 - mid) * S.row - scroll.clientHeight / 2;
    if (S.info && scroll.clientWidth > 50) S.ppx = clamp((scroll.clientWidth - 30) / Math.max(len(), bar()), 0.01, 2);
    scroll.scrollLeft = 0; draw();
  }
  let savedAt = 0;
  function receive(m) {
    if (m.t === 'proll_pos') { position(m); return true; }
    if (m.t !== 'proll') return false;
    if (!m.open) { S.info = null; hide(); return true; }
    const key = m.key, same = S.info && S.info.key === key;
    S.info = { key, pattern: m.pattern, section: m.section, track: m.track, phrase: m.phrase, name: m.name || '',
               len: m.len || 1920, bar: m.bar || 1920, beat: m.beat || 480, ch: m.ch === undefined ? m.track : m.ch, readonly: !!m.readonly };
    if (!same || m.rev !== S.rev || !drag) {
      if (!drag) {
        const sel = same ? [...S.sel].map((x) => [x.t, x.n]) : [];
        S.notes = []; S.ctl = [];
        (m.ev || []).forEach((e) => {
          if (e[1] === 'n') S.notes.push({ t: e[0], n: e[2], v: e[3], g: e[4] });
          else if (e[1] === 'c' || e[1] === 'p') S.ctl.push({ t: e[0], k: e[1], c: e[2], v: e[3] });
          else if (e[1] === 'b' || e[1] === 'a') S.ctl.push({ t: e[0], k: e[1], c: 0, v: e[2] });
        });
        S.sel = new Set(S.notes.filter((x) => sel.some(([t, n]) => t === x.t && n === x.n)));
      }
    }
    if (!same) { S.undo = []; S.redo = []; }
    S.rev = m.rev;
    const sec = 'ABCDEFGHIJKLMNOP'[m.section] || '?';
    $('#pr-title', win).textContent = `Piano Roll — Pattern ${String(m.pattern + 1).padStart(2, '0')} · Section ${sec} · Track ${m.track + 1}` +
      (m.phrase !== undefined && m.phrase >= 0 ? ` · phrase ${String(m.phrase + 1).padStart(3, '0')}${m.name && m.name.trim() ? ' ' + m.name.trim() : ''}` : '') +
      (m.preset ? ` · preset ${String(m.preset).padStart(4, '0')}${m.name && m.name.trim() ? ' ' + m.name.trim() : ''} (read only)` : '') +
      ` · ${Math.round(S.info.len / S.info.bar)} bar${Math.round(S.info.len / S.info.bar) === 1 ? '' : 's'}`;
    if (m.applied) savedAt = Date.now();
    status(m.error ? m.error : m.readonly ? (m.why || 'read only')
      : m.osedit ? 'the RS7000 is on its own edit page: your first change leaves it (EXIT), so that you hear the changes'
      : Date.now() - savedAt < 4000 ? 'saved to the pattern' : '');
    win.classList.toggle('pr-readonly', !!m.readonly);
    if (enabled) { const was = win.hidden; show(); if (!same && !was) centre(); }
    else if (!win.hidden) draw();
    if (!same) { renderLaneBar(); buildLanes(); draw(); }
    return true;
  }

  // ---------------------------------------------------------------------------------------------- the toolbar toggle
  const btn = $('#btn-proll');
  btn.setAttribute('aria-pressed', enabled);
  function setEnabled(on) {
    enabled = on;
    btn.setAttribute('aria-pressed', enabled);
    try { localStorage.setItem('rs7000.pianoRoll', enabled ? '1' : '0'); } catch (e) { /* ignore */ }
    api.send({ t: 'proll', on: enabled });          // on: the emulator answers with the current phrase (or "closed")
    if (!enabled) hide();
    else if (S.info) show();
  }
  btn.onclick = () => setEnabled(!enabled);
  return {
    receive,
    connected: () => api.send({ t: 'proll', on: enabled }),
    disconnected: () => { S.info = null; hide(); },
    enabled: () => enabled,
    head: () => ({ shown: !head.hidden, tick: headTick(), left: parseFloat(head.style.left) || 0 }),   // (tests)
    state: () => ({ open: !win.hidden, info: S.info, ppx: S.ppx, row: S.row, scrollLeft: scroll.scrollLeft, scrollTop: scroll.scrollTop, notes: S.notes.map((x) => ({ ...x })), ctl: S.ctl.map((x) => ({ ...x })), lanes: [...S.lanes], snap: S.snap, rev: S.rev }),
    window: win,
  };
};
