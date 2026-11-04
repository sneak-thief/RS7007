'use strict';
/* RS7000 front panel.
 *
 * The page is a model of the panel's electronics as the firmware sees them (docs/RS7000_panel_map.md):
 *   - 11 x 8 switch matrix (code = column * 8 + row), plus GPIO switches 0x58 (EFFECT) and 0x59 (card detect)
 *   - LED ids (g << 4 | bit) for 7 segments, section/track/mode lamps etc.
 *   - 24 analog slots (8-bit), 4 encoders, 2 pads
 *   - the 240 x 64 LCD
 * Everything that happens on the panel is a small JSON message (see ui/README.md); a WebSocket carries them to and
 * from an emulator, and window.RS7000Panel exposes the same calls to a page that embeds this one.
 */
(function () {
  const P = window.PANEL;
  const $ = (s, r) => (r || document).querySelector(s);
  const svg = $('#panel');
  const [VX, VY, VW, VH] = P.view;
  const hex2 = (n) => '0x' + n.toString(16).toUpperCase().padStart(2, '0');

  // ---------------------------------------------------------------------------------------------- lookup tables
  const btnByCode = {}, btnById = {}, knobById = {}, encById = {}, padById = {};
  P.buttons.forEach((b) => { btnByCode[b.code] = b; btnById[b.id] = b; });
  P.knobs.forEach((k) => { knobById[k.id] = k; });
  P.encoders.forEach((e) => { encById[e.id] = e; });
  P.pads.forEach((p) => { padById[p.n] = p; });
  const codeName = (c) => { const b = btnByCode[c]; return b ? b.label : (P.sw_names[c >> 3] || [])[c & 7] || '?'; };
  const hitEl = {};
  svg.querySelectorAll('.hit').forEach((el) => { hitEl[el.dataset.id] = el; });
  const faceEl = {};
  svg.querySelectorAll('[data-face]').forEach((el) => { faceEl[el.dataset.face] = el; });
  // artwork tied to a face at build time (data-faceart): the bevels of the lower keys and the keys in the black transport bar
  function faceSet(id, cls, on) {
    if (faceEl[id]) faceEl[id].classList.toggle(cls, on);
    svg.querySelectorAll('[data-faceart="' + id + '"]').forEach((p) => p.classList.toggle(cls, on));
    svg.querySelectorAll('[data-press="' + id + '"]').forEach((p) => p.classList.toggle(cls, on));   // its shadow and shading (satin)
  }

  // ---------------------------------------------------------------------------------------------- event bus + log
  const listeners = [];
  const logLines = [];
  function fmt(m) {
    switch (m.t) {
      case 'sw': return `sw ${hex2(m.code)} ${codeName(m.code)} ${m.down ? 'down' : 'up'}`;
      case 'pot': return `pot slot ${m.slot} = ${m.v}`;
      case 'enc': return `enc ${m.k + 1} ${m.d > 0 ? '+' : ''}${m.d}`;
      case 'pad': return `pad ${m.n + 1} ${m.down ? 'down vel ' + m.vel : 'up'}`;
      case 'card': return `card ${m.inserted ? 'inserted' : 'ejected'}`;
      case 'vol': return `vol ${m.which} = ${m.v}`;
      case 'led': return `led ${hex2(m.id)} ${m.on ? 'on' : 'off'}`;
      case 'ledw': return `ledw g${m.g} = 0x${(m.w & 0xFFFF).toString(16).padStart(4, '0')}`;
      case 'leds': return `leds ${m.on.length} on`;
      case 'lcd': return `lcd ${m.w}x${m.h} ${m.fmt}`;
      case 'seg': return `seg "${m.text}"`;
      case 'audio': return `audio ${m.on ? 'on' : 'off'}${m.rate ? ' ' + m.rate + ' Hz' : ''}`;
      case 'midi': return `midi ${m.port ? 'out ' + m.port : 'in'} ${(m.b || []).slice(0, 24).map((x) => x.toString(16).toUpperCase().padStart(2, '0')).join(' ')}${(m.b || []).length > 24 ? ' ...' : ''}`;
      case 'pickup': return `midi cc pickup ${m.on ? 'on' : 'off'}`;
      case 'limiter': return `limiter ${m.on ? 'on' : 'off'}`;
      case 'proll': return m.on !== undefined ? `piano roll ${m.on ? 'on' : 'off'}` : m.open ? `piano roll: track ${m.track + 1}, ${(m.ev || []).length} events${m.applied ? ', saved' : ''}${m.error ? ', ' + m.error : ''}` : 'piano roll: closed';
      case 'proll_edit': return `piano roll edit: ${(m.ev || []).length} events`;
      default: return JSON.stringify(m);
    }
  }
  function log(dir, m) {
    const text = typeof m === 'string' ? m : fmt(m);
    logLines.push([dir, text]);
    if (logLines.length > 300) logLines.shift();
  }
  // the log is kept (last 300 lines) for RS7000Panel.logText() and the tests; it is not shown on the page
  const logText = () => logLines.map(([d, t]) => (d === 'tx' ? '> ' : d === 'rx' ? '< ' : '  ') + t).join('\n');

  // ---------------------------------------------------------------------------------------------- link to an emulator
  const link = { ws: null, open: false };
  const statusEl = $('#status'), statusText = $('#status-text');
  // The toolbar shows Connected / Disconnected (Connecting... while it tries); the details are in the tooltip.
  function setStatus(state, text, detail) {
    statusEl.dataset.state = state; statusText.textContent = text; statusEl.title = detail || text;
    const d = $('#menu-dot'); if (d) { d.dataset.state = state; }
  }
  // MIDI made only of clock / active-sensing bytes is not logged (it would fill the log several times a second)
  const quietMidi = (m) => (m.t === 'midi' && Array.isArray(m.b) && m.b.every((x) => x >= 0xF8)) || m.t === 'proll_pos';   // (not logged)
  function send(m) {
    if (!quietMidi(m)) log('tx', m);
    if (link.open) { try { link.ws.send(JSON.stringify(m)); } catch (e) { /* closed meanwhile */ } }
    else demoEvent(m);                                    // no emulator: the panel drives its own lamps
    listeners.forEach((fn) => { try { fn(m); } catch (e) { console.error(e); } });
  }
  function connect(url) {
    disconnect();
    try { link.ws = new WebSocket(url); } catch (e) { setStatus('error', 'Disconnected', 'Bad URL'); return; }
    setStatus('demo', 'Connecting...', 'Connecting to ' + url);
    link.ws.binaryType = 'arraybuffer';
    link.ws.onopen = () => {
      link.open = true;
      setStatus('live', 'Connected', 'Connected to the emulator at ' + url);
      $('#ws-go').textContent = 'Disconnect';
      leds.clear(); renderAllLeds(); lcdClear();
      log('sys', 'connected ' + url);
      link.retryUntil = 0;
      send({ t: 'hello', ui: 'rs7000-panel', v: 1 });
      sendState();
      if (audio.on) send({ t: 'audio', on: true });
      send({ t: 'pickup', on: pickup });
      send({ t: 'limiter', on: limiter });
      if (pr) pr.connected();
    };
    link.ws.onmessage = (ev) => {
      if (typeof ev.data !== 'string') { audioBlock(ev.data); return; }   // binary = audio
      let m; try { m = JSON.parse(ev.data); } catch (e) { return; }
      if (!quietMidi(m)) log('rx', m);
      receive(m);
    };
    link.ws.onerror = () => setStatus('error', 'Disconnected', 'Connection failed');
    link.ws.onclose = () => {
      const was = link.open; link.open = false; link.ws = null;
      $('#ws-go').textContent = 'Connect';
      setupLost();
      // the emulator restarts after a ROM change (Emulator setup): connect again until it is back (up to a minute)
      if (link.retryUntil && Date.now() < link.retryUntil) { setStatus('demo', 'Restarting...', 'The emulator is restarting'); setTimeout(() => connect(url), 1000); return; }
      link.retryUntil = 0;
      if (was) { setStatus('demo', 'Disconnected', 'Disconnected: the panel runs its own demo'); log('sys', 'disconnected'); demoReset(); if (pr) pr.disconnected(); }
    };
  }
  function disconnect() { if (link.ws) { try { link.ws.close(); } catch (e) { /* ignore */ } } }
  // ---------------------------------------------------------------------------------------------- sound
  // The emulator streams the SWP30 output as binary messages ("RSA1" header, 16-byte, then s16le stereo, 10 ms each)
  // once the page sends {"t":"audio","on":true}.  An AudioWorklet plays them through a jitter buffer: it starts when
  // 80 ms are queued, keeps at most 400 ms (older audio is dropped so the delay cannot grow), and refills after an
  // underrun.  If the browser does not run its AudioContext at 44.1 kHz the worklet resamples (linear).
  const WORKLET_SRC = `
class RS7000Player extends AudioWorkletProcessor {
  constructor() {
    super();
    this.cap = Math.ceil(sampleRate * 2) * 2;            // 2 s, interleaved stereo
    this.buf = new Float32Array(this.cap);
    this.w = 0; this.r = 0;                             // positions in samples (not wrapped)
    this.src = 44100; this.step = 44100 / sampleRate; this.frac = 0;
    this.start = 0.08; this.max = 0.40;                 // seconds
    this.playing = false; this.under = 0; this.drops = 0; this.frames = 0; this.tick = 0;
    this.port.onmessage = (e) => {
      const d = e.data;
      if (d.reset) { this.w = this.r = 0; this.playing = false; this.frac = 0; return; }
      if (d.rate && d.rate !== this.src) { this.src = d.rate; this.step = d.rate / sampleRate; }
      const s = d.samples;
      for (let i = 0; i < s.length; i++) this.buf[(this.w + i) % this.cap] = s[i];
      this.w += s.length;
      const maxS = Math.floor(this.max * this.src) * 2;
      if (this.w - this.r > maxS) { this.drops += (this.w - this.r - maxS) / 2; this.r = this.w - maxS; this.r -= this.r % 2; }
    };
  }
  fill() { return (this.w - this.r) / 2; }               // frames queued (source rate)
  process(inputs, outputs) {
    const out = outputs[0], L = out[0], R = out[1] || out[0], n = L.length;
    if (!this.playing && this.fill() >= this.start * this.src) this.playing = true;
    for (let i = 0; i < n; i++) {
      if (!this.playing || this.fill() < 2) {
        if (this.playing) { this.playing = false; this.under++; }
        L[i] = 0; R[i] = 0; continue;
      }
      const a = this.r % this.cap, b = (this.r + 2) % this.cap, f = this.frac;
      L[i] = this.buf[a] + (this.buf[b] - this.buf[a]) * f;
      R[i] = this.buf[a + 1] + (this.buf[b + 1] - this.buf[a + 1]) * f;
      this.frac += this.step;
      const adv = Math.floor(this.frac);
      this.frac -= adv; this.r += adv * 2; this.frames++;
    }
    if (++this.tick % 40 === 0)
      this.port.postMessage({ queued_ms: Math.round(this.fill() / this.src * 1000), underruns: this.under, dropped: this.drops, played: this.frames, playing: this.playing });
    return true;
  }
}
registerProcessor('rs7000-player', RS7000Player);`;
  const audio = { on: false, ctx: null, node: null, blocks: 0, bad: 0, last: null };
  const soundBtn = $('#btn-sound');
  function soundLabel() {
    if (!audio.on) { soundBtn.textContent = 'Sound off'; soundBtn.setAttribute('aria-pressed', 'false'); return; }
    soundBtn.setAttribute('aria-pressed', 'true');
    const s = audio.last;
    soundBtn.textContent = !link.open ? 'Sound on (no emulator)' : !s ? 'Sound on' : `Sound on ${s.queued_ms} ms`;
    if (s) soundBtn.title = `buffer ${s.queued_ms} ms, ${s.underruns} underruns, ${Math.round(s.dropped)} frames dropped (click to turn off)`;
  }
  async function soundOn() {
    try {
      if (!audio.ctx) {
        try { audio.ctx = new AudioContext({ sampleRate: 44100, latencyHint: 'interactive' }); }
        catch (e) { audio.ctx = new AudioContext({ latencyHint: 'interactive' }); }   // the worklet resamples
        const url = URL.createObjectURL(new Blob([WORKLET_SRC], { type: 'application/javascript' }));
        await audio.ctx.audioWorklet.addModule(url);
        URL.revokeObjectURL(url);
        audio.node = new AudioWorkletNode(audio.ctx, 'rs7000-player', { numberOfInputs: 0, outputChannelCount: [2] });
        audio.node.port.onmessage = (e) => { audio.last = e.data; soundLabel(); };
        audio.node.connect(audio.ctx.destination);
      }
      await audio.ctx.resume();
      audio.on = true;
      audio.node.port.postMessage({ reset: true });
      if (link.open) send({ t: 'audio', on: true });
      log('sys', 'sound on (' + audio.ctx.sampleRate + ' Hz output)');
    } catch (e) {
      audio.on = false; log('sys', 'sound failed: ' + e.message); console.error(e);
    }
    soundLabel();
  }
  function soundOff() {
    audio.on = false;
    if (link.open) send({ t: 'audio', on: false });
    if (audio.node) audio.node.port.postMessage({ reset: true });
    if (audio.ctx) audio.ctx.suspend();
    soundLabel();
  }
  soundBtn.onclick = () => { if (audio.on) soundOff(); else soundOn(); };
  function audioBlock(buf) {
    if (!audio.on || !audio.node) return;
    const dv = new DataView(buf);
    if (buf.byteLength < 16 || dv.getUint32(0, false) !== 0x52534131) { audio.bad++; return; }   // "RSA1"
    const rate = dv.getUint32(4, true), ch = dv.getUint16(8, true);
    if (ch !== 2) { audio.bad++; return; }
    const pcm = new Int16Array(buf, 16, (buf.byteLength - 16) >> 1);
    const f = new Float32Array(pcm.length);
    for (let i = 0; i < pcm.length; i++) f[i] = pcm[i] / 32768;
    audio.blocks++;
    audio.node.port.postMessage({ rate, samples: f }, [f.buffer]);
  }
  // ---------------------------------------------------------------------------------------------- MIDI
  // The browser's MIDI ports (Web MIDI): the chosen input goes to the emulator's MIDI IN ({"t":"midi","b":[...]}), and
  // what the emulator sends on OUT A / OUT B ({"t":"midi","port":"A","b":[...]}) goes to the chosen outputs.
  // MIDI CC Pickup ({"t":"pickup","on":B}) makes the emulator hold back a knob CC until it reaches the parameter's value.
  let pickup = false;
  try { pickup = localStorage.getItem('rs7000.pickup') === '1'; } catch (e) { /* ignore */ }
  const pickupBtn = $('#btn-pickup');
  pickupBtn.setAttribute('aria-pressed', pickup);
  pickupBtn.onclick = () => {
    pickup = !pickup;
    pickupBtn.setAttribute('aria-pressed', pickup);
    try { localStorage.setItem('rs7000.pickup', pickup ? '1' : '0'); } catch (e) { /* ignore */ }
    if (link.open) send({ t: 'pickup', on: pickup });
    else log('sys', `midi cc pickup ${pickup ? 'on' : 'off'} (sent when an emulator connects)`);
  };
  // Limiter ({"t":"limiter","on":B}): the emulator's true-peak brickwall limiter on the main output (docs/LIMITER.md)
  let limiter = false;
  try { limiter = localStorage.getItem('rs7000.limiter') === '1'; } catch (e) { /* ignore */ }
  const limiterBtn = $('#btn-limiter');
  const limiterShow = () => { limiterBtn.setAttribute('aria-pressed', limiter); limiterBtn.textContent = limiter ? 'Limiter On' : 'Limiter Off'; };
  limiterShow();
  limiterBtn.onclick = () => {
    limiter = !limiter; limiterShow();
    try { localStorage.setItem('rs7000.limiter', limiter ? '1' : '0'); } catch (e) { /* ignore */ }
    if (link.open) send({ t: 'limiter', on: limiter });
    else log('sys', `limiter ${limiter ? 'on' : 'off'} (sent when an emulator connects)`);
  };
  // The Piano Roll window (pianoroll.js): {"t":"proll",...} from the emulator, edits back as {"t":"proll_edit",...}
  // audioDelay: seconds of sound this page has queued and not yet played (0 with the sound off), for the play head
  const audioDelay = () => (audio.on && audio.last && audio.ctx ? audio.last.queued_ms / 1000 + (audio.ctx.outputLatency || audio.ctx.baseLatency || 0) : 0);
  const pr = window.RS7000PianoRoll ? window.RS7000PianoRoll({ send, audioDelay }) : null;
  const midi = { access: null, input: null, sel: { in: $('#midi-in'), A: $('#midi-out-a'), B: $('#midi-out-b') }, want: {} };
  try { midi.want = JSON.parse(localStorage.getItem('rs7000.midi') || '{}') || {}; } catch (e) { midi.want = {}; }
  function midiSave() { try { localStorage.setItem('rs7000.midi', JSON.stringify(midi.want)); } catch (e) { /* ignore */ } }
  function midiFill() {
    const fill = (sel, ports, key) => {
      const want = midi.want[key] || '';
      sel.innerHTML = '';
      sel.append(new Option('(none)', ''));
      ports.forEach((p) => sel.append(new Option(p.name, p.name)));
      sel.value = ports.some((p) => p.name === want) ? want : '';
      sel.disabled = false;
    };
    fill(midi.sel.in, [...midi.access.inputs.values()], 'in');
    fill(midi.sel.A, [...midi.access.outputs.values()], 'A');
    fill(midi.sel.B, [...midi.access.outputs.values()], 'B');
    midiInput();
  }
  function midiInput() {
    const name = midi.sel.in.value;
    const port = name ? [...midi.access.inputs.values()].find((p) => p.name === name) : null;
    if (midi.input === port) return;
    if (midi.input) midi.input.onmidimessage = null;
    midi.input = port || null;
    if (midi.input) midi.input.onmidimessage = (e) => { if (link.open) send({ t: 'midi', b: Array.from(e.data) }); };
  }
  // MIDI OUT timing (docs/TIMING.md).  The emulator runs in bursts and the WebSocket adds its own delays, so messages
  // sent the moment they arrive would land 0-15 ms off their time.  Each message comes with the emulated time E (ms)
  // it left the RS7000 ("m": [[length, E], ...]); it is played with a Web MIDI time stamp at E + off + latency, where
  // off maps emulated time to performance.now(): the smallest (arrival - E) of the last 5 s, i.e. the least delayed
  // arrival.  It follows a smaller value at once, a larger one by at most 1 ms per second (a step of more than 100 ms
  // = the emulator restarted or fell behind: at once).  latency: 30 ms, or the page's sound delay when the sound is on,
  // so that MIDI and sound line up.
  const mclock = { win: [], off: null, t: 0, lat: 30, snd: 0 };
  function midiStamp(e) {
    const now = performance.now();
    const c = now - e;
    mclock.win.push([now, c]);
    while (mclock.win.length > 1 && now - mclock.win[0][0] > 5000) mclock.win.shift();
    let mn = Infinity;
    for (const w of mclock.win) if (w[1] < mn) mn = w[1];
    if (mclock.off === null || mn < mclock.off || mn - mclock.off > 100) mclock.off = mn;
    else mclock.off = Math.min(mn, mclock.off + (now - mclock.t) * 0.001);
    mclock.t = now;
    const d = audioDelay() * 1000;                              // (smoothed: it moves with every audio block)
    mclock.snd = d ? (mclock.snd ? mclock.snd + (d - mclock.snd) * 0.05 : d) : 0;
    return now;
  }
  function midiOut(port, bytes, msgs) {
    if (!midi.access || !Array.isArray(bytes) || !bytes.length) return;
    const sel = midi.sel[port === 'B' ? 'B' : 'A'];
    if (!sel.value) return;
    const out = [...midi.access.outputs.values()].find((p) => p.name === sel.value);
    if (!out) return;
    try {
      if (Array.isArray(msgs) && msgs.length && msgs.every((x) => Array.isArray(x) && x.length === 2)) {
        const now = midiStamp(msgs[msgs.length - 1][1]);
        const lat = Math.max(mclock.lat, mclock.snd);
        let i = 0;
        for (const [n, e] of msgs) {
          out.send(bytes.slice(i, i + n), Math.max(now, e + mclock.off + lat));
          i += n;
        }
      } else out.send(bytes);
    } catch (e) { log('sys', 'midi out ' + port + ': ' + e.message); }
  }
  async function midiEnable() {
    if (!navigator.requestMIDIAccess) { $('#midi-note').textContent = 'This browser has no Web MIDI (use Chrome or Edge).'; return; }
    try {
      midi.access = await navigator.requestMIDIAccess({ sysex: false });
    } catch (e) { $('#midi-note').textContent = 'MIDI access was refused: ' + e.message; return; }
    midi.want.on = true; midiSave();
    $('#midi-enable').hidden = true;
    midi.access.onstatechange = midiFill;
    midiFill();
    log('sys', `midi: ${midi.access.inputs.size} inputs, ${midi.access.outputs.size} outputs`);
  }
  $('#midi-enable').onclick = midiEnable;
  Object.entries(midi.sel).forEach(([key, sel]) => {
    sel.onchange = () => { midi.want[key] = sel.value; midiSave(); if (key === 'in') midiInput(); };
  });
  if (midi.want.on) midiEnable();

  $('#link-form').onsubmit = (e) => {
    e.preventDefault();
    if (link.open) { disconnect(); return; }
    const u = $('#ws-url').value.trim();
    if (u) { try { localStorage.setItem('rs7000.ws', u); } catch (x) { /* storage may be blocked */ } connect(u); }
  };
  try { const u = localStorage.getItem('rs7000.ws'); if (u) $('#ws-url').value = u; } catch (e) { /* ignore */ }
  const qs = new URLSearchParams(location.search);
  if (qs.get('ws')) { $('#ws-url').value = qs.get('ws'); setTimeout(() => connect(qs.get('ws')), 0); }

  function receive(m) {
    switch (m.t) {
      case 'led': setLed(m.id, !!m.on); break;
      case 'ledw': setLedWord(m.g, m.w); break;
      case 'leds': leds.clear(); (m.on || []).forEach((i) => leds.add(i)); renderAllLeds(); break;
      case 'lcd': lcdFrame(m); break;
      case 'seg': setSegText(m.text); break;
      case 'card': setCard(!!m.inserted, true); break;       // the emulator owns the card state (no echo back)
      case 'pot': emuPot(m.slot, m.v); break;                 // the emulator moved a knob (track / knob mode change)
      case 'pots': (m.v || []).forEach((v, s) => { if (!MASTER_FX.includes(s)) emuPot(s, v); }); break;   // MASTER EFFECT: ours win (restored)
      case 'audio': if (m.on && !audio.on) send({ t: 'audio', on: false }); break;   // confirmation of our request
      case 'midi': midiOut(m.port, m.b, m.m); break;                // what the RS7000 sends on OUT A / OUT B
      case 'proll': case 'proll_pos': if (pr) pr.receive(m); break;   // the piano roll's phrase / the play head
      case 'naming': setNaming(m.on); break;                   // a naming page: letters are alphabetical
      case 'setup': setupInfo(m); break;                       // rs7000_boot's ROM files, audio output and MIDI ports
      case 'setup_result': setupResult(m); break;
      case 'ls': browserList(m); break;
      default: break;                                         // hello / ping / unknown: ignore
    }
  }

  // ---------------------------------------------------------------------------------------------- LEDs and 7 segments
  const leds = new Set();
  const ledEls = {};
  svg.querySelectorAll('[data-led]').forEach((el) => { (ledEls[el.dataset.led] = ledEls[el.dataset.led] || []).push(el); });
  let ledTest = false;
  function paintLed(id) {
    const on = leds.has(id) || ledTest;
    (ledEls[id] || []).forEach((el) => el.classList.toggle('on', on));
  }
  function renderAllLeds() { Object.keys(ledEls).forEach((id) => paintLed(+id)); ledWordsDirty = true; }
  function setLed(id, on) {
    if (on) leds.add(id); else leds.delete(id);
    paintLed(id); ledWordsDirty = true;
  }
  function setLedWord(g, w) {
    for (let b = 0; b < 16; b++) setLed((g << 4) | b, !!((w >> b) & 1));
  }
  function ledWord(g) { let w = 0; for (let b = 0; b < 16; b++) if (leds.has((g << 4) | b)) w |= 1 << b; return w; }
  const SEG = { '0': 0x3F, '1': 0x06, '2': 0x5B, '3': 0x4F, '4': 0x66, '5': 0x6D, '6': 0x7D, '7': 0x07, '8': 0x7F, '9': 0x6F, '-': 0x40, ' ': 0,
    'A': 0x77, 'b': 0x7C, 'C': 0x39, 'c': 0x58, 'd': 0x5E, 'E': 0x79, 'F': 0x71, 'H': 0x76, 'L': 0x38, 'n': 0x54, 'o': 0x5C, 'P': 0x73, 'r': 0x50, 't': 0x78, 'U': 0x3E, '_': 0x08 };
  function setSegText(text) {
    // up to four characters; a '.' after a character lights that digit's decimal point
    const d = []; for (const ch of String(text)) { if (ch === '.' && d.length) d[d.length - 1] |= 0x80; else d.push(SEG[ch] || 0); }
    // digit i counts from the left; the leftmost digit is LED group 6, the rightmost group 3
    for (let i = 0; i < 4; i++) { const v = d[i] || 0; for (let s = 0; s < 8; s++) setLed(0x30 + 0x10 * (3 - i) + s, !!((v >> s) & 1)); }
  }
  function segText() {
    let out = '';
    for (let i = 0; i < 4; i++) {
      const g = 0x30 + 0x10 * (3 - i);                          // left to right: groups 6, 5, 4, 3
      let v = 0; for (let s = 0; s < 7; s++) if (leds.has(g + s)) v |= 1 << s;
      const ch = Object.keys(SEG).find((k) => SEG[k] === v); out += (ch === undefined ? (v ? '?' : ' ') : ch) + (leds.has(g + 7) ? '.' : '');
    }
    return out;
  }
  function setLedTest(on) { ledTest = !!on; renderAllLeds(); }      // every LED lit (RS7000Panel.ledTest(true); no button)

  // ---------------------------------------------------------------------------------------------- switches
  const sources = {};                    // code -> Set of reasons the switch is closed ("ptr:1", "key:KeyA", "hold")
  const swBits = new Uint8Array(12);     // columns 0..10 and 11 = GPIO (0x58, 0x59)
  function codeDown(code) { return !!(sources[code] && sources[code].size); }
  function swNotify(code) {
    const down = codeDown(code);
    const col = code >> 3, row = code & 7;
    const was = !!(swBits[col] & (1 << row));
    if (down === was) return;
    swBits[col] = down ? (swBits[col] | (1 << row)) : (swBits[col] & ~(1 << row));
    const b = btnByCode[code];
    if (b && hitEl[b.id]) { hitEl[b.id].classList.toggle('down', down); faceSet(b.id, 'down', down); }
    send({ t: 'sw', code, down });
  }
  function press(code, why) { (sources[code] = sources[code] || new Set()).add(why); swNotify(code); }
  function release(code, why) { if (sources[code]) { sources[code].delete(why); swNotify(code); } }
  function toggleHold(code) {
    const s = (sources[code] = sources[code] || new Set());
    if (s.has('hold')) s.delete('hold'); else s.add('hold');
    const b = btnByCode[code];
    if (b && hitEl[b.id]) { hitEl[b.id].classList.toggle('held', s.has('hold')); faceSet(b.id, 'held', s.has('hold')); }
    swNotify(code);
  }

  // ---------------------------------------------------------------------------------------------- knobs
  const knobState = {};                   // id -> value 0..1
  const potRaw = new Uint8Array(24);      // 8-bit analog values by slot
  const slotKnob = {};
  P.knobs.forEach((k) => { if (k.slot !== null) slotKnob[k.slot] = k; });
  const norm = (a) => ((a % 360) + 540) % 360 - 180;
  function setPointer(g, drawnDeg, deg) {
    const cx = +g.dataset.cx, cy = +g.dataset.cy;
    const t = `rotate(${norm(drawnDeg - deg).toFixed(2)} ${cx} ${cy})`;
    g.setAttribute('transform', t);
    const body = document.getElementById('kb-' + g.id.slice(4));        // the knob itself turns with its pointer
    if (body) knobFrame(body, norm(drawnDeg - deg));
  }
  // A knob is a picture (build_ui.py, KNOB_STRIP): one notch period (22.5 deg) in 16 frames side by side; it shows the
  // frame for its angle, so the notches turn and the light and the shadow stay where they are.
  function knobFrame(body, rotDeg) {
    const box = body.viewBox.baseVal.width, step = 360 / 16;
    const frame = Math.round((((rotDeg % step) + step) % step) / step * 16) % 16;
    body.firstElementChild.setAttribute('x', String(-frame * box));
  }
  function knobParam(k) {
    const p = k.param; if (!p) return k.label;
    if (p.fixed !== undefined) return p.fixed || k.label;
    if (p.sel) return p.sel[leds.has(0x7C) ? 1 : 0];
    if (p.afp) return p.afp[leds.has(0x8E) ? 1 : leds.has(0x8F) ? 2 : 0];
    return k.label;
  }
  // A knob position from the emulator: redraw it without sending it back (it already is the emulated knob's value).
  function emuPot(slot, raw) {
    if (!(slot >= 0 && slot < 24) || !(raw >= 0 && raw <= 255)) return;
    const k = slotKnob[slot];
    if (k) setKnob(k.id, raw / 255, true);
    if (potRaw[slot] !== raw) { potRaw[slot] = raw; potDirty.add(slot); }
  }
  function knobText(k) {
    if (k.slot === null) return `${k.label}  ${Math.round(knobState[k.id] * 100)}%`;
    return `${k.label}: ${knobParam(k)}  ${potRaw[k.slot] >> 1}`;
  }
  function setKnob(id, v, quiet) {
    const k = knobById[id]; v = Math.max(0, Math.min(1, v));
    knobState[id] = v;
    const deg = P.pot_min_deg + (P.pot_max_deg - P.pot_min_deg) * v;
    setPointer($('#ptr-' + id), k.ang, deg);
    if (k.slot !== null) {
      const raw = Math.round(v * 255);
      if (raw !== potRaw[k.slot]) { potRaw[k.slot] = raw; potDirty.add(k.slot); if (!quiet) send({ t: 'pot', slot: k.slot, v: raw }); }
    } else if (!quiet) {
      send({ t: 'vol', which: id === 'master_vol' ? 'master' : 'rec', v: +v.toFixed(3) });
    }
  }
  function resetKnobs() { P.knobs.forEach((k) => setKnob(k.id, k.value)); saveKnobs(); }   // RS7000Panel.resetKnobs() (no button)
  function saveKnobs() { try { localStorage.setItem('rs7000.knobs', JSON.stringify(knobState)); } catch (e) { /* blocked */ } }

  // ---------------------------------------------------------------------------------------------- effect type selector
  const SEL = P.selector;
  let fxPos = 0;
  function setFx(k, quiet) {
    k = Math.max(0, Math.min(7, k));
    const old = fxPos; fxPos = k;
    setPointer($('#ptr-' + SEL.id), -167, SEL.ang0 - k * SEL.step);
    if (old !== k || quiet) { release(SEL.code0 + old, 'fx'); press(SEL.code0 + k, 'fx'); }     // one contact of column 9 closed at a time
    if (!quiet) { try { localStorage.setItem('rs7000.fx', String(k)); } catch (e) { /* blocked */ } }
  }
  function fxFromPoint(el, e) {
    const r = el.getBoundingClientRect();
    const a = Math.atan2(-(e.clientY - (r.top + r.height / 2)), e.clientX - (r.left + r.width / 2)) * 180 / Math.PI;
    let best = 0, bd = 1e9;
    for (let k = 0; k < 8; k++) { const d = Math.abs(norm(a - (SEL.ang0 - k * SEL.step))); if (d < bd) { bd = d; best = k; } }
    return best;
  }

  // ---------------------------------------------------------------------------------------------- encoders, pads, card
  const encCount = [0, 0, 0, 0], encAngle = [0, 0, 0, 0];
  // How far the picture turns per detent: a third of the knob's notch spacing (22.5 deg), at once.  A turn of more than
  // half the spacing reads as a smaller turn backwards (the wagon-wheel effect): the hardware's 15 deg looked like a
  // 7.5 deg step back, so the encoders seemed to rock instead of turning.
  const ENC_DEG = 7.5;
  // d = any number of detents; the emulator queues them, so none is lost however fast they come
  function encStep(k, d) {
    if (!d) return;
    encCount[k] += d; encAngle[k] += d * ENC_DEG;
    const g = $('#encm-' + k);
    g.setAttribute('transform', `rotate(${encAngle[k] % 360} ${g.dataset.cx} ${g.dataset.cy})`);
    const body = document.getElementById('kb-enc' + (k + 1));             // and the encoder's top with its mark
    if (body) knobFrame(body, encAngle[k]);
    for (let left = d; left !== 0;) { const n = Math.max(-64, Math.min(64, left)); send({ t: 'enc', k, d: n }); left -= n; }
  }
  // Encoder gestures (see the hint under the panel):
  //   * mouse drag: the pointer is locked (no screen edge to run into), any direction counts, faster = more detents;
  //   * touch / pen drag: turn around the encoder like the real one (24 detents per turn);
  //   * press and hold without moving: spins on its own, right half = up, left half = down, faster the longer you hold;
  //   * wheel / trackpad: accumulated, one detent per notch;
  //   * a click (press and release without turning, before the hold starts spinning) = the F1..F4 key above it.
  // SHIFT on the RS7000 already gives steps of 10, so there is no x10 modifier here (Ctrl is TRACK SELECT).
  const ENC_PX = 9;                                   // mouse travel per detent at slow speed
  const ENC_TOUCH_PX = 12;                            // finger travel per detent, at any speed
  // a device with a touch screen, whatever points at it now: an iPad with a Magic Keyboard reports its trackpad as a
  // mouse, and may report a fine pointer while it is attached, but still has touch points
  const TOUCH_DEVICE = (navigator.maxTouchPoints || 0) > 0;
  const encGesture = { k: -1, total: 0 };
  function encShow(k, d) {
    const e = P.encoders.find((x) => x.k === k);
    if (encGesture.k !== k) { encGesture.k = k; encGesture.total = 0; }
    encGesture.total += d;
    if (e) showReadout(e.x, e.y - 12, `ENC ${k + 1}  ${encGesture.total > 0 ? '+' : ''}${encGesture.total}`, 900);
    clearTimeout(encGesture.t); encGesture.t = setTimeout(() => { encGesture.k = -1; }, 900);
  }
  function encTurn(k, d) { encStep(k, d); encShow(k, d); }
  // Clicking an encoder presses the F key above it (F1..F4 = 0x38..0x3B) for 120 ms, as if that key were clicked.
  const F_CODE = [0x38, 0x39, 0x3A, 0x3B];
  let encClicks = 0;
  function encClick(k) {
    const why = 'enc:' + (++encClicks);
    press(F_CODE[k], why);
    const e = P.encoders.find((x) => x.k === k);
    if (e) showReadout(e.x, e.y - 12, 'F' + (k + 1), 600);
    setTimeout(() => release(F_CODE[k], why), 120);
  }
  function encCentre(el) { const r = el.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; }
  function encHoldStart(d) {
    d.holdStart = performance.now();
    const tick = () => {
      if (!drags.has(d.pid) || d.moved) return;
      const held = (performance.now() - d.holdStart) / 1000;                // detents per second: 6 -> 40 over 2.5 s
      const rate = Math.min(40, 6 + held * 14);
      d.spun = true; encTurn(d.k, d.dir);
      d.holdTimer = setTimeout(tick, 1000 / rate);
    };
    d.holdTimer = setTimeout(tick, 380);
  }
  let padVel = 100;                                   // velocity for key presses (Space / Delete); the slider sets it
  let lastPadVel = padVel;                            // what the last pad press actually sent
  const padDown = {};
  // Clicking a pad: velocity follows the click height, measured from the bottom edge of the pad (bottom = softest, top = hardest).
  // 5 % of the height = velocity 1, 90 % = velocity 127, linear in between, clamped outside that.
  const PAD_Y_LO = 0.05, PAD_Y_HI = 0.90;
  function padVelocityAt(frac) {
    const v = 1 + (frac - PAD_Y_LO) / (PAD_Y_HI - PAD_Y_LO) * 126;
    return Math.max(1, Math.min(127, Math.round(v)));
  }
  function padPress(n, why, vel) {
    if (padDown[n]) return; padDown[n] = why;
    if (vel === undefined) vel = padVel;
    lastPadVel = vel;
    potRaw[15] = Math.min(255, vel << 1); potDirty.add(15);
    send({ t: 'pot', slot: 15, v: potRaw[15] });
    send({ t: 'pad', n, down: true, vel });
    hitEl['pad' + (n + 1)].classList.add('down'); faceSet('pad' + (n + 1), 'down', true);
  }
  function padRelease(n, why) {
    if (padDown[n] !== why) return; delete padDown[n];
    send({ t: 'pad', n, down: false, vel: 0 });
    hitEl['pad' + (n + 1)].classList.remove('down'); faceSet('pad' + (n + 1), 'down', false);
  }
  let cardIn = false;
  function setCard(v, quiet) {
    cardIn = v;
    const b = $('#btn-card'); b.setAttribute('aria-pressed', v); b.textContent = v ? 'Card in' : 'Card out';
    if (!quiet) send({ t: 'card', inserted: v });
  }

  // ---------------------------------------------------------------------------------------------- readout bubble
  const readout = $('#readout'); let roTimer = 0;
  function showReadout(x, y, text, ms) {
    readout.textContent = text; readout.hidden = false;
    readout.style.left = ((x - VX) / VW * 100) + '%'; readout.style.top = ((y - VY - 14) / VH * 100) + '%';
    clearTimeout(roTimer); roTimer = setTimeout(() => { readout.hidden = true; }, ms || 1100);
  }

  // ---------------------------------------------------------------------------------------------- pointer input
  const drags = new Map();
  const lastKnobDown = { id: '', t: 0 };
  svg.addEventListener('contextmenu', (e) => e.preventDefault());
  svg.addEventListener('pointerdown', (e) => {
    const el = e.target.closest('[data-kind]'); if (!el) return;
    const kind = el.dataset.kind, id = el.dataset.id;
    e.preventDefault();
    if (el.focus) try { el.focus({ preventScroll: true }); } catch (x) { /* ignore */ }
    svg.setPointerCapture(e.pointerId);
    const d = { kind, id, el, x: e.clientX, y: e.clientY, acc: 0 };
    drags.set(e.pointerId, d);
    if (kind === 'btn') {
      const code = +el.dataset.code;
      if (e.button === 2 || e.altKey) { toggleHold(code); d.kind = 'none'; }
      else press(code, 'ptr:' + e.pointerId);
      d.code = code;
    } else if (kind === 'knob') {
      const now = performance.now();                                        // double press = back to the drawn position
      if (lastKnobDown.id === id && now - lastKnobDown.t < 400) { const k = knobById[id]; setKnob(id, k.value); saveKnobs(); lastKnobDown.t = 0; d.kind = 'none'; showReadout(k.x, k.y - 10, knobText(k), 1200); return; }
      lastKnobDown.id = id; lastKnobDown.t = now;
      el.classList.add('drag');
      showReadout(knobById[id].x, knobById[id].y - 10, knobText(knobById[id]), 1500);
    } else if (kind === 'enc') {
      el.classList.add('drag');
      d.k = encById[id].k; d.pid = e.pointerId; d.mouse = e.pointerType === 'mouse'; d.spun = false; d.turned = false;
      const [cx, cy] = encCentre(el);
      d.cx = cx; d.cy = cy; d.ang = Math.atan2(e.clientY - cy, e.clientX - cx); d.moved = false;
      d.dir = e.clientX >= cx ? 1 : -1; d.x0 = e.clientX; d.y0 = e.clientY;
      // no hold-to-spin on a touch device at all, whatever this event's pointer type (a resting finger set it off, and
      // on an iPad a long click with the Magic Keyboard's trackpad, which reports as a mouse); desktop mice keep it
      if (d.mouse && !TOUCH_DEVICE) encHoldStart(d);
      encShow(d.k, 0);
    }
    else if (kind === 'sel') { const k = fxFromPoint(el, e); setFx(k); showReadout(SEL.x, SEL.y - 12, SEL.names[k], 1400); }
    else if (kind === 'pad') {
      d.n = +el.dataset.n;
      const r = el.getBoundingClientRect();
      const vel = padVelocityAt((r.bottom - e.clientY) / r.height);
      padPress(d.n, 'ptr:' + e.pointerId, vel);
      const pd = padById[d.n]; if (pd) showReadout(pd.x, pd.y - pd.h / 2, 'vel ' + vel, 700);
    }
    else if (kind === 'menu') { setMenuOpen(!document.body.classList.contains('menu-open')); d.kind = 'none'; }
  });
  svg.addEventListener('pointermove', (e) => {
    const d = drags.get(e.pointerId); if (!d) return;
    const dy = d.y - e.clientY, dx = e.clientX - d.x;
    if (d.kind === 'knob') {
      // Horizontal + vertical drag (JUCE's RotaryHorizontalVerticalDrag, as the encoders here): every move adds its
      // rightward and upward parts, so a drag can change direction without the value jumping (it used to follow
      // whichever axis had moved further from the start, and jumped when that changed).  170 px = the whole range.
      const range = e.altKey ? 900 : 170;                                 // Alt = fine
      const mx = e.clientX - (d.kx ?? d.x), my = (d.ky ?? d.y) - e.clientY;
      d.kx = e.clientX; d.ky = e.clientY;
      setKnob(d.id, knobState[d.id] + (mx + my) / range);
      showReadout(knobById[d.id].x, knobById[d.id].y - 10, knobText(knobById[d.id]), 1500);
    } else if (d.kind === 'enc') {
      let steps = 0;
      {
        // right/up = up, faster movement gives more detents; a mouse also locks the pointer so movementX/Y keep
        // coming at the screen edge.  Touch drags straight too (it used to have to circle the centre).
        const locked = d.mouse && document.pointerLockElement === svg;
        const clamp = (v) => Math.max(-150, Math.min(150, v));
        const mx = clamp(locked ? e.movementX : e.clientX - d.x), my = clamp(locked ? e.movementY : e.clientY - d.y);
        d.x = e.clientX; d.y = e.clientY;
        // lock the pointer once it is clearly a drag (a click or a hold never hides the cursor)
        if (d.mouse && !locked && !d.lockAsked && Math.abs(e.clientX - d.x0) + Math.abs(e.clientY - d.y0) > 6 && svg.requestPointerLock) {
          d.lockAsked = true;
          try { const r = svg.requestPointerLock(); if (r && r.catch) r.catch(() => {}); } catch (x) { /* refused: a plain drag still works */ }
        }
        const v = mx - my, speed = Math.abs(v);
        // mouse: faster movement gives more detents; touch: a fixed distance per detent, so the value stays under
        // the finger (acceleration there felt like momentum)
        d.acc += d.mouse ? v * (speed > 24 ? 3 : speed > 10 ? 1.8 : 1) : v;
        const px = d.mouse ? ENC_PX : ENC_TOUCH_PX;
        if (!d.moved && Math.abs(d.acc) >= 3) d.moved = true;
        while (d.acc >= px) { steps++; d.acc -= px; }
        while (d.acc <= -px) { steps--; d.acc += px; }
      }
      if (d.moved) clearTimeout(d.holdTimer);
      if (steps) { d.turned = true; encTurn(d.k, steps); }
    } else if (d.kind === 'sel') {
      const k = fxFromPoint(d.el, e); if (k !== fxPos) { setFx(k); showReadout(SEL.x, SEL.y - 12, SEL.names[k], 1400); }
    }
  });
  function endDrag(e) {
    const d = drags.get(e.pointerId); if (!d) return;
    drags.delete(e.pointerId);
    if (d.kind === 'btn') release(d.code, 'ptr:' + e.pointerId);
    else if (d.kind === 'pad') padRelease(d.n, 'ptr:' + e.pointerId);
    else if (d.kind === 'knob') { d.el.classList.remove('drag'); saveKnobs(); }
    else if (d.kind === 'enc') {
      d.el.classList.remove('drag'); clearTimeout(d.holdTimer);
      if (document.pointerLockElement === svg && document.exitPointerLock) document.exitPointerLock();
      if (e.type === 'pointerup' && !d.moved && !d.turned && !d.spun) encClick(d.k);     // a click = F1..F4
    }
  }
  svg.addEventListener('pointerup', endDrag);
  svg.addEventListener('pointercancel', endDrag);
  svg.addEventListener('wheel', (e) => {
    const el = e.target.closest('[data-kind]'); if (!el) return;
    const kind = el.dataset.kind, id = el.dataset.id;
    if (kind !== 'knob' && kind !== 'enc' && kind !== 'sel') return;
    e.preventDefault();
    const up = e.deltaY < 0 ? 1 : -1;
    if (kind === 'enc') {                                        // accumulate: a mouse notch = 1 detent, a trackpad glide = several
      const k = encById[id].k;
      let n = 0;
      const notch = e.deltaMode !== 0 || Math.abs(e.deltaY) >= 50;           // a mouse wheel click (lines, pages or ~100 px)
      if (notch) { n = e.deltaY < 0 ? 1 : -1; wheelAcc[k] = 0; }
      else {                                                                  // a trackpad: small deltas, 30 px per detent
        wheelAcc[k] = (wheelAcc[k] || 0) - e.deltaY;
        while (wheelAcc[k] >= 30) { n++; wheelAcc[k] -= 30; }
        while (wheelAcc[k] <= -30) { n--; wheelAcc[k] += 30; }
      }
      if (n) encTurn(k, n);
      return;
    }
    if (kind === 'knob') {
      setKnob(id, knobState[id] + up * (e.altKey ? 0.004 : 0.02));        // Alt = fine
      showReadout(knobById[id].x, knobById[id].y - 10, knobText(knobById[id]), 1200); saveKnobs();
    } else { setFx(fxPos + up); showReadout(SEL.x, SEL.y - 12, SEL.names[fxPos], 1400); }
  }, { passive: false });
  const wheelAcc = [0, 0, 0, 0];
  svg.addEventListener('keydown', (e) => {                      // arrow keys on a focused knob / encoder / selector
    const el = e.target.closest && e.target.closest('[data-kind]'); if (!el) return;
    const kind = el.dataset.kind, id = el.dataset.id;
    if (e.altKey) return;                                       // Alt+arrows are encoders 3 and 4
    const dir = e.key === 'ArrowUp' || e.key === 'ArrowRight' ? 1 : e.key === 'ArrowDown' || e.key === 'ArrowLeft' ? -1 : 0;
    if (!dir || (kind !== 'knob' && kind !== 'enc' && kind !== 'sel')) return;
    e.preventDefault(); e.stopPropagation();
    if (kind === 'knob') { setKnob(id, knobState[id] + dir / 64); showReadout(knobById[id].x, knobById[id].y - 10, knobText(knobById[id]), 1200); saveKnobs(); }
    else if (kind === 'enc') encTurn(encById[id].k, dir);
    else { setFx(fxPos + dir); showReadout(SEL.x, SEL.y - 12, SEL.names[fxPos], 1400); }
  });

  // ---------------------------------------------------------------------------------------------- keyboard
  // Normal map (docs/PANEL_KEYS.md): the keyboard's letter rows follow the panel's layout, QWERTYUIOP = SECTION A..J
  // and ASDFGHJKL ZXCVBNM = TRACK 1..16.  On the pages where a name is typed (JOB 26 PHRASE NAME, JOB 36 STYLE NAME,
  // the SAVE FILE NAME page) the emulator sends {"t":"naming","on":true} and the letters are alphabetical instead:
  // A..J = the SECTION keys, K..Z = the TRACK keys, the characters printed under them.
  const SECTIONS = [0x05, 0x06, 0x07, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E];
  const KEYMAP = { Digit1: 0x24, Digit2: 0x25, Digit3: 0x26, Digit4: 0x2C, Digit5: 0x2D, Digit6: 0x2E, Digit7: 0x34, Digit8: 0x35, Digit9: 0x36, Digit0: 0x2F,
    Minus: 0x37, Enter: 0x27, NumpadEnter: 0x27, Escape: 0x23, F1: 0x38, F2: 0x39, F3: 0x3A, F4: 0x3B, ShiftLeft: 0x40, ShiftRight: 0x40,
    Backspace: 0x02, F5: 0x03, F6: 0x28, F7: 0x29, F8: 0x2A, F9: 0x2B, F10: 0x20, F11: 0x21, F12: 0x22,
    BracketLeft: 0x42, BracketRight: 0x43, Backslash: 0x44, Equal: 0x41, Semicolon: 0x45, Quote: 0x46, Tab: 0x3D,
    ControlLeft: 0x04, ControlRight: 0x04, Comma: 0x30, Period: 0x31, Backquote: 0x1F };
  const LETTERS = {}, LETTERS_ABC = {};
  'QWERTYUIOP'.split('').forEach((c, i) => { LETTERS['Key' + c] = SECTIONS[i]; });
  'ASDFGHJKLZXCVBNM'.split('').forEach((c, i) => { LETTERS['Key' + c] = 0x08 + i; });
  'ABCDEFGHIJ'.split('').forEach((c, i) => { LETTERS_ABC['Key' + c] = SECTIONS[i]; });
  'KLMNOPQRSTUVWXYZ'.split('').forEach((c, i) => { LETTERS_ABC['Key' + c] = 0x08 + i; });
  let naming = false;                                // the OS shows a naming page (from the emulator)
  function setNaming(on) { naming = !!on; document.body.classList.toggle('naming', naming); const n = $('#keys-mode'); if (n) n.hidden = !naming; }
  const keyCode = (code) => (code in KEYMAP ? KEYMAP[code] : (naming ? LETTERS_ABC : LETTERS)[code]);
  const keyHeld = {};                                // e.code -> the panel code it pressed (released as that, even if the map changed)
  const PADKEYS = { Space: 0, Delete: 1 };
  const ENCKEYS = { ArrowRight: [0, 1], ArrowLeft: [0, -1], ArrowUp: [1, 1], ArrowDown: [1, -1], PageUp: [2, 1], PageDown: [2, -1], Home: [3, 1], End: [3, -1] };
  // Alt (Option) stands in for the keys a laptop or iPad keyboard does not have: Alt+1..= = F1..F12, Alt+arrows =
  // PgUp/PgDn (encoder 3, up/down) and Home/End (encoder 4, right/left), Alt+Space = Delete (PAD 2).
  const ALTKEYS = { Digit1: 0x38, Digit2: 0x39, Digit3: 0x3A, Digit4: 0x3B, Digit5: 0x03, Digit6: 0x28, Digit7: 0x29, Digit8: 0x2A,
    Digit9: 0x2B, Digit0: 0x20, Minus: 0x21, Equal: 0x22 };
  const ALTENC = { ArrowUp: [2, 1], ArrowDown: [2, -1], ArrowRight: [3, 1], ArrowLeft: [3, -1] };
  const padHeld = {};                                // e.code -> the pad it played
  const typing = () => { const a = document.activeElement; return a && (a.tagName === 'INPUT' || a.tagName === 'TEXTAREA') && a.type !== 'range' && a.type !== 'checkbox'; };
  addEventListener('keydown', (e) => {
    // Ctrl is TRACK SELECT, so Ctrl + a key goes to the panel too (TRACK SELECT + TRACK n).  Cmd, and Alt with a key
    // that is not in ALTKEYS / ALTENC / Space, are left to the browser.  Some Ctrl combinations are the browser's and
    // cannot be taken (Ctrl+N, Ctrl+T, Ctrl+W, Ctrl+Tab).
    if (e.metaKey || typing()) return;
    if (e.code === 'Escape' && !$('#help').hidden) { $('#help').hidden = true; return; }
    const pad = e.altKey ? (e.code === 'Space' ? 1 : undefined) : PADKEYS[e.code];
    if (pad !== undefined) { e.preventDefault(); if (!e.repeat && padHeld[e.code] === undefined) { padHeld[e.code] = pad; padPress(pad, 'key:' + e.code); } return; }
    if (e.altKey && e.code in ALTENC) { e.preventDefault(); encTurn(ALTENC[e.code][0], ALTENC[e.code][1]); return; }
    if (!e.altKey && e.code in ENCKEYS) { if (svg.contains(document.activeElement)) return; e.preventDefault(); encTurn(ENCKEYS[e.code][0], ENCKEYS[e.code][1]); return; }
    const code = e.altKey ? ALTKEYS[e.code] : keyCode(e.code);
    if (code === undefined) return;
    e.preventDefault();
    if (e.repeat || keyHeld[e.code] !== undefined) return;
    keyHeld[e.code] = code; press(code, 'key:' + e.code);
  });
  addEventListener('keyup', (e) => {                // capture: a key let go inside the Piano Roll window is still released here
    if (padHeld[e.code] !== undefined) { padRelease(padHeld[e.code], 'key:' + e.code); delete padHeld[e.code]; return; }
    if (keyHeld[e.code] !== undefined) { release(keyHeld[e.code], 'key:' + e.code); delete keyHeld[e.code]; }
  }, true);
  // Ctrl+W (TRACK SELECT + SECTION B) would close the tab: while Ctrl is held the browser asks first.
  addEventListener('beforeunload', (e) => { if (keyHeld.ControlLeft !== undefined || keyHeld.ControlRight !== undefined) { e.preventDefault(); e.returnValue = ''; } });
  addEventListener('blur', () => {
    Object.keys(sources).forEach((c) => [...sources[c]].forEach((w) => { if (w.startsWith('key:') || w.startsWith('ptr:')) release(+c, w); }));
    Object.keys(keyHeld).forEach((k) => delete keyHeld[k]);
    Object.keys(padHeld).forEach((k) => delete padHeld[k]);
    Object.keys(padDown).forEach((n) => padRelease(+n, padDown[n]));
  });

  // ---------------------------------------------------------------------------------------------- LCD
  const lcdCv = $('#lcd'), lcdCtx = lcdCv.getContext('2d');
  const LCD_BG = [0xB7, 0xBD, 0x0D], LCD_FG = [0x18, 0x22, 0x10], LCD_GAP = [0xA5, 0xAA, 0x0C];   // gap = background x 0.9; dots 20 % darker than 1E2A14
  // Grid lines: on the real display the 240 x 64 dots fill 125.5 x 32.5 mm (pitch about 0.52 mm) and the lines between
  // them are under 0.1 mm, so here a line is 1/8 of the pitch (about 0.065 mm).  That is less than a screen pixel at
  // most sizes, so the canvas is drawn at the size it is shown (device pixels) and every screen pixel gets the exact
  // share of dot and line it covers (an area average): fine lines, no moire, at any zoom.
  const LCD_LINE = 1 / 8;
  // LCD contrast (the LCD Contrast button's slider, 0..100, 50 = the colours above).  Like the contrast voltage of a real STN panel:
  // lower = the dots fade towards the background (at 0 a trace of them is left); higher = darker dots, and above ~70 the
  // unlit dots start to show too (the background darkens a little).
  let lcdContrast = 50;
  try { const v = +localStorage.getItem('rs7000.lcdContrast'); if (localStorage.getItem('rs7000.lcdContrast') !== null && v >= 0 && v <= 100) lcdContrast = v; } catch (e) { /* ignore */ }
  const mix = (a, b, t) => a.map((v, i) => Math.round(v + (b[i] - v) * t));
  // LCD colour (the Hue slider, 0..100, 0 = the green above): 0..90 goes once round the colour circle keeping each
  // colour's perceived lightness and as much of its chroma as sRGB allows (OKLCH), 90..100 fades to a white panel.
  // INV (the checkbox): an inverted display, the dots in the light colour on a background in the dark one.
  let lcdHue = 0, lcdInv = false;
  try {
    const h = localStorage.getItem('rs7000.lcdHue'); if (h !== null && +h >= 0 && +h <= 100) lcdHue = +h;
    lcdInv = localStorage.getItem('rs7000.lcdInv') === '1';
  } catch (e) { /* ignore */ }
  const LCD_WHITE = { bg: [0xF0, 0xF1, 0xEC], fg: [0x1A, 0x1C, 0x1E], gap: [0xD8, 0xD9, 0xD4] };
  const lin = (c) => { c /= 255; return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); };
  const gam = (c) => 255 * (c <= 0.0031308 ? 12.92 * c : 1.055 * Math.pow(c, 1 / 2.4) - 0.055);
  function toOklch(rgb) {
    const [r, g, b] = rgb.map(lin);
    const l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b), m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b),
      q = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    const L = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * q, A = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * q,
      B = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * q;
    return [L, Math.hypot(A, B), Math.atan2(B, A)];
  }
  function fromOklch(L, C, h) {                               // null when outside sRGB
    const A = C * Math.cos(h), B = C * Math.sin(h);
    const l = (L + 0.3963377774 * A + 0.2158037573 * B) ** 3, m = (L - 0.1055613458 * A - 0.0638541728 * B) ** 3, q = (L - 0.0894841775 * A - 1.2914855480 * B) ** 3;
    const rgb = [4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * q, -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * q,
      -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * q];
    return rgb.every((v) => v >= -1e-4 && v <= 1 + 1e-4) ? rgb.map((v) => Math.round(gam(Math.min(1, Math.max(0, v))))) : null;
  }
  function hueTurn(rgb, turn) {                               // same lightness, hue + turn (0..1), chroma cut back to fit
    if (!turn) return rgb.slice();
    const [L, C, h] = toOklch(rgb);
    let lo = 0, hi = C, best = fromOklch(L, 0, 0);
    for (let i = 0; i < 18; i++) { const c = (lo + hi) / 2, v = fromOklch(L, c, h + turn * 2 * Math.PI); if (v) { best = v; lo = c; } else hi = c; }
    return fromOklch(L, hi, h + turn * 2 * Math.PI) || best;
  }
  function lcdBase() {
    const v = lcdHue;
    const t = v <= 90 ? v / 90 : 1;
    let bg = hueTurn(LCD_BG, t % 1), fg = hueTurn(LCD_FG, t % 1), gap = hueTurn(LCD_GAP, t % 1);
    if (v > 90) { const w = (v - 90) / 10; bg = mix(bg, LCD_WHITE.bg, w); fg = mix(fg, LCD_WHITE.fg, w); gap = mix(gap, LCD_WHITE.gap, w); }
    return { BG: bg, FG: fg, GAP: gap };
  }
  function lcdColors() {
    const { BG, FG, GAP } = lcdBase();
    const k = lcdContrast / 100;
    const fg = k <= 0.5 ? mix(BG, FG, 0.12 + 0.88 * k / 0.5) : mix(FG, [0, 0, 0], (k - 0.5) / 0.5 * 0.6);
    const shade = Math.max(0, k - 0.7) / 0.3 * 0.18;                       // unlit dots darken at the top of the range
    const bg = mix(BG, FG, shade), gap = mix(GAP, FG, shade);
    if (!lcdInv) return { bg, fg, gap };
    return { bg: fg, fg: bg, gap: mix(fg, [0, 0, 0], 0.18) };          // inverted: light dots on the dark colour
  }
  let lcdBits = new Uint8Array(240 * 64);
  // Per axis: for each canvas pixel, the dots it overlaps and how much of the pixel each dot's inside covers.
  function lcdAxis(px, dots) {
    const s = dots / px, inner = 1 - LCD_LINE, idx = [], w = [];
    for (let p = 0; p < px; p++) {
      const a = p * s, b = a + s, i = [], v = [];
      for (let d = Math.floor(a); d < Math.min(dots, Math.ceil(b)); d++) {
        const len = Math.min(b, d + inner) - Math.max(a, d);
        if (len > 0) { i.push(d); v.push(len / s); }
      }
      idx.push(i); w.push(v);
    }
    return { idx, w };
  }
  let lcdGeom = null;
  function lcdFit(w, h) {                                    // canvas size = shown size in device pixels (or w x h)
    if (!w) {
      const r = lcdCv.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
      w = Math.round(r.width * dpr); h = Math.round(r.height * dpr);
      if (w < 240 || h < 64) { w = 1920; h = 512; }          // not shown yet
    }
    if (lcdCv.width !== w || lcdCv.height !== h || !lcdGeom) {
      lcdCv.width = w; lcdCv.height = h;
      lcdGeom = { w, h, x: lcdAxis(w, 240), y: lcdAxis(h, 64) };
    }
  }
  function lcdRender() {
    if (!lcdGeom) lcdFit();
    const { w: W, h: H, x: ax, y: ay } = lcdGeom;
    const img = lcdCtx.createImageData(W, H), px = new Uint32Array(img.data.buffer);
    const col = lcdColors(), bg = col.bg, fg = col.fg, gap = col.gap;
    svg.style.setProperty('--lcd', '#' + col.bg.map((v) => v.toString(16).padStart(2, '0')).join(''));   // the backing round the dots
    let o = 0;
    for (let y = 0; y < H; y++) {
      const yi = ay.idx[y], yw = ay.w[y];
      for (let x = 0; x < W; x++) {
        const xi = ax.idx[x], xw = ax.w[x];
        let lit = 0, dark = 0;
        for (let j = 0; j < yi.length; j++) {
          const row = yi[j] * 240, wy = yw[j];
          for (let i = 0; i < xi.length; i++) { const a = wy * xw[i]; if (lcdBits[row + xi[i]]) lit += a; else dark += a; }
        }
        const g = 1 - lit - dark;
        px[o++] = (255 << 24) | (Math.round(fg[2] * lit + bg[2] * dark + gap[2] * g) << 16)
                | (Math.round(fg[1] * lit + bg[1] * dark + gap[1] * g) << 8) | Math.round(fg[0] * lit + bg[0] * dark + gap[0] * g);
      }
    }
    lcdCtx.putImageData(img, 0, 0);
  }
  if (window.ResizeObserver) new ResizeObserver(() => { const g = lcdGeom; lcdFit(); if (g !== lcdGeom) lcdRender(); }).observe(lcdCv);
  addEventListener('resize', () => { const g = lcdGeom; lcdFit(); if (g !== lcdGeom) lcdRender(); });   // (also a zoom / DPI change)
  function setLcdContrast(v, save) {
    lcdContrast = Math.max(0, Math.min(100, Math.round(+v)));
    $('#contrast').value = lcdContrast; $('#contrast-o').textContent = lcdContrast;
    if (save) { try { localStorage.setItem('rs7000.lcdContrast', String(lcdContrast)); } catch (e) { /* ignore */ } }
    lcdRender();
  }
  const hex = (c) => '#' + c.map((v) => v.toString(16).padStart(2, '0')).join('');
  function setLcdLook(hue, inv, save) {
    lcdHue = Math.max(0, Math.min(100, Math.round(+hue))); lcdInv = !!inv;
    $('#lcd-hue').value = lcdHue; $('#lcd-inv').checked = lcdInv;
    $('#lcd-hue-o').style.background = hex(lcdBase().BG);
    if (save) { try { localStorage.setItem('rs7000.lcdHue', String(lcdHue)); localStorage.setItem('rs7000.lcdInv', lcdInv ? '1' : '0'); } catch (e) { /* ignore */ } }
    lcdRender();
  }
  {
    const btn = $('#btn-contrast'), pop = $('#contrast-pop');
    const show = (on) => { pop.hidden = !on; btn.setAttribute('aria-expanded', on); };
    btn.onclick = (e) => { e.stopPropagation(); show(pop.hidden); };
    pop.onclick = (e) => e.stopPropagation();
    $('#contrast').oninput = (e) => setLcdContrast(e.target.value, true);
    $('#contrast').ondblclick = () => setLcdContrast(50, true);
    $('#lcd-hue').oninput = (e) => setLcdLook(e.target.value, lcdInv, true);
    $('#lcd-hue').ondblclick = () => setLcdLook(0, lcdInv, true);
    $('#lcd-inv').onchange = (e) => setLcdLook(lcdHue, e.target.checked, true);
    $('#contrast-reset').onclick = () => { setLcdLook(0, false, true); setLcdContrast(50, true); };
    document.addEventListener('pointerdown', (e) => { if (!pop.hidden && !e.target.closest('.pop-wrap')) show(false); });
    addEventListener('keydown', (e) => { if (e.key === 'Escape' && !pop.hidden) { show(false); e.stopPropagation(); } }, true);
    $('#contrast').value = lcdContrast; $('#contrast-o').textContent = lcdContrast;
    setLcdLook(lcdHue, lcdInv, false);
  }
  function lcdClear() { lcdBits.fill(0); lcdRender(); }
  function lcdFrame(m) {
    const w = m.w || 240, h = m.h || 64;
    const bin = atob(m.data || ''), bits = new Uint8Array(240 * 64);
    if (m.fmt === '8bpp') { for (let y = 0; y < Math.min(h, 64); y++) for (let x = 0; x < Math.min(w, 240); x++) bits[y * 240 + x] = bin.charCodeAt(y * w + x) ? 1 : 0; }
    else {                                                    // '1bpp': row-major, each row padded to whole bytes, MSB = leftmost pixel, 1 = dark
      const stride = (w + 7) >> 3;
      for (let y = 0; y < Math.min(h, 64); y++) for (let x = 0; x < Math.min(w, 240); x++) bits[y * 240 + x] = (bin.charCodeAt(y * stride + (x >> 3)) >> (7 - (x & 7))) & 1;
    }
    lcdBits = bits; lcdRender();
  }
  const scratch = document.createElement('canvas'); scratch.width = 240; scratch.height = 64;
  function lcdText(lines) {
    const c = scratch.getContext('2d', { willReadFrequently: true });
    c.fillStyle = '#fff'; c.fillRect(0, 0, 240, 64); c.fillStyle = '#000'; c.textBaseline = 'top';
    lines.forEach((l, i) => { c.font = (i === 0 ? 'bold 11px' : '8px') + ' ui-monospace, Menlo, Consolas, monospace'; c.fillText(l, 3, 2 + (i === 0 ? 0 : 6 + i * 12)); });
    const d = c.getImageData(0, 0, 240, 64).data; const bits = new Uint8Array(240 * 64);
    for (let i = 0; i < bits.length; i++) bits[i] = d[i * 4] < 140 ? 1 : 0;
    lcdBits = bits; lcdRender();
  }

  // ---------------------------------------------------------------------------------------------- hardware view
  const potsEl = $('#hw-pots'), potDirty = new Set(), potRows = {};
  // The four MASTER EFFECT knobs first, then the other knobs by slot.  Slot 15 (pad velocity, set by the pad keys)
  // and slot 23 (backup battery, set by the emulator) are not knobs and have no slider.
  const MASTER_FX = [6, 14, 22, 7], NO_SLIDER = [15, 23];
  const POT_ORDER = [...MASTER_FX, ...[...Array(24).keys()].filter((s) => !MASTER_FX.includes(s) && !NO_SLIDER.includes(s))];
  const potName = (s) => (slotKnob[s] ? knobParam(slotKnob[s]) : '');
  for (const s of POT_ORDER) {
    const row = document.createElement('div'); row.className = 'pot' + (MASTER_FX.includes(s) ? ' mfx' : ''); row.dataset.slot = s;
    row.innerHTML = `<span class="n">${s}</span><span class="nm"></span><input type="range" min="0" max="127" value="0" aria-label="slot ${s}"><span class="v">0</span>`;
    row.querySelector('.nm').textContent = potName(s);                     // named at once, not on the first move
    potsEl.appendChild(row); potRows[s] = row;
    row.querySelector('input').addEventListener('input', (e) => {
      const raw = (+e.target.value) << 1;
      if (slotKnob[s]) setKnob(slotKnob[s].id, raw / 255); else { potRaw[s] = raw; potDirty.add(s); send({ t: 'pot', slot: s, v: raw }); }
    });
  }
  function drawPots() {
    potDirty.forEach((s) => {
      const r = potRows[s]; if (!r) return;                                 // 15 / 23: no slider
      r.querySelector('.nm').textContent = potName(s);
      r.querySelector('input').value = potRaw[s] >> 1; r.querySelector('.v').textContent = potRaw[s] >> 1;
    });
    potDirty.clear();
  }
  let ledWordsDirty = true;                 // the LEDs changed: knob names that follow the SELECT / AMP-FILTER-PITCH LEDs
  (function tick() {
    if (potDirty.size) drawPots();
    if (ledWordsDirty) { ledWordsDirty = false; potRefreshNames(); }
    requestAnimationFrame(tick);
  })();
  function potRefreshNames() { P.knobs.forEach((k) => { if (k.slot !== null && k.param && k.param.fixed === undefined) potDirty.add(k.slot); }); }
  $('#pad-vel').oninput = (e) => { padVel = +e.target.value; $('#pad-vel-o').textContent = padVel; };
  $('#btn-drawer').onclick = (e) => { const s = $('#stage'); s.classList.toggle('no-drawer'); e.currentTarget.setAttribute('aria-expanded', !s.classList.contains('no-drawer')); fitPanel(); };
  // The whole panel stays on screen: its width is capped so that its height (set by its aspect ratio) fits in the
  // window.  Without this a wide window (an iPad in landscape with the hardware view hidden) pushes the bottom rows of
  // keys off the screen.
  // Full screen shows the panel from FULL_TOP to FULL_BOTTOM (panel units): from the MASTER EFFECT / SAMPLING bars (and
  // the menu icon left of them) down to the TRANSPOSE(-) / (+) print under the track keys, leaving out the case's edge.
  // A screen with height to spare (a 13-inch iPad, wider panel than screen) gets more of the panel above and below, up to
  // FULL_MAX_TOP / FULL_MAX_BOTTOM, rather than bars.
  const FULL_TOP = 222, FULL_BOTTOM = 682, FULL_MAX_TOP = 211.2, FULL_MAX_BOTTOM = 693.1;
  function fitPanel() {
    const wrap = $('#wrap'); if (!wrap) return;
    const col = wrap.parentElement;
    const [vw, vh] = getComputedStyle(wrap).aspectRatio.split('/').map(Number);
    if (!vw || !vh) return;
    if (document.body.classList.contains('full')) {
      const vb = svg.viewBox.baseVal;
      const s = Math.min(window.innerWidth / vb.width, window.innerHeight / (FULL_BOTTOM - FULL_TOP));   // pixels per panel unit
      let t = FULL_TOP, bt = FULL_BOTTOM, spare = window.innerHeight / s - (bt - t);
      const up = Math.min(Math.max(0, spare / 2), t - FULL_MAX_TOP); t -= up; spare -= up;
      bt += Math.min(Math.max(0, spare), FULL_MAX_BOTTOM - bt); spare = window.innerHeight / s - (bt - t);
      t -= Math.min(Math.max(0, spare), t - FULL_MAX_TOP);
      const top = t - vb.y, shown = bt - t;
      wrap.style.maxWidth = 'none';
      wrap.style.width = `${vb.width * s}px`;
      wrap.style.marginTop = `${-top * s}px`;
      col.style.width = `${vb.width * s}px`;
      col.style.height = `${shown * s}px`;
      col.style.marginTop = `${Math.max(0, (window.innerHeight - shown * s) / 2)}px`;
      return;
    }
    wrap.style.width = ''; wrap.style.marginTop = '';
    col.style.width = ''; col.style.height = ''; col.style.marginTop = '';
    const top = wrap.getBoundingClientRect().top + window.scrollY;
    const avail = window.innerHeight - top - 12;
    wrap.style.maxWidth = avail > 200 ? `min(1500px, ${Math.floor(avail * vw / vh)}px)` : '';
  }
  // The menu: the drawn icon left of MASTER EFFECT opens it (its hit area is in the SVG, kind "menu"), in every view; a
  // click anywhere else, or Esc, closes it.
  function setMenuOpen(on) {
    document.body.classList.toggle('menu-open', on); $('#bar').hidden = !on;
    if (!on) { const p = $('#contrast-pop'); if (p && !p.hidden) $('#btn-contrast').click(); }
  }
  addEventListener('pointerdown', (e) => {
    if (document.body.classList.contains('menu-open') && !e.target.closest('#bar, .pop, [data-kind="menu"]')) setMenuOpen(false);
  }, true);
  addEventListener('keydown', (e) => { if (e.key === 'Escape' && document.body.classList.contains('menu-open')) { setMenuOpen(false); e.stopPropagation(); } }, true);
  // items that do their thing and are done close the menu (toggles stay open, so their state can be seen)
  ['#btn-keys', '#btn-full', '#btn-drawer', '#btn-setup', '#btn-proll'].forEach((q) => $(q).addEventListener('click', () => setMenuOpen(false)));
  $('#btn-card').onclick = () => setCard(!cardIn);
  function setFull(on) {
    document.body.classList.toggle('full', on);
    $('#btn-full').setAttribute('aria-pressed', on);
    try { localStorage.setItem('rs7000.full', on ? '1' : '0'); } catch (e) { /* ignore */ }
    fitPanel();
  }
  $('#btn-full').onclick = () => setFull(!document.body.classList.contains('full'));
  // The iPad app starts in full screen unless it was left; a browser starts as it was left.
  const inApp = !!(window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.rs7kfocus);
  document.body.classList.toggle('in-app', inApp);                          // (the app is always connected: no status dot)
  try { const v = localStorage.getItem('rs7000.full'); if (v === '1' || (v === null && inApp)) setFull(true); } catch (e) { if (inApp) setFull(true); }
  window.addEventListener('resize', fitPanel);
  if (window.ResizeObserver) new ResizeObserver(fitPanel).observe(document.body);
  fitPanel();
  $('#btn-keys').onclick = () => { $('#help').hidden = !$('#help').hidden; };
  $('#help-close').onclick = () => { $('#help').hidden = true; };
  $('#help').onclick = (e) => { if (e.target.id === 'help') $('#help').hidden = true; };

  // ---------------------------------------------------------------------------------------------- emulator setup
  // rs7000_boot sends {"t":"setup", flash, style, wave, wave_le, audio: {cur, opts}, midi: {in|a|b: {cur, opts}}, host}
  // when a page connects; the menu then has Emulator setup.  Apply sends {"t":"setup_apply", ...}: audio and MIDI are
  // switched at once, new ROM files make the emulator save and restart (the page connects again by itself).
  // {"t":"ls","dir":D} lists a folder on the emulator's computer, for Browse.
  const setup = { info: null, browseFor: null };
  const setupEl = $('#setup');
  function setupLost() { setup.info = null; $('#btn-setup').hidden = true; setupEl.hidden = true; }
  function fillSel(sel, opts, cur, none) {
    sel.innerHTML = '';
    if (none) sel.append(new Option('(none)', ''));
    (opts || []).forEach((o) => sel.append(new Option(o.label || o.value, o.value)));
    if (cur && ![...sel.options].some((o) => o.value === cur)) sel.append(new Option(cur, cur));
    sel.value = cur || '';
  }
  function setupInfo(m) {
    setup.info = m;
    $('#btn-setup').hidden = false;
    $('#setup-host').textContent = m.host ? `(${m.host})` : '';
    $('#rom-flash').value = m.flash || ''; $('#rom-style').value = m.style || ''; $('#rom-wave').value = m.wave || '';
    $('#rom-wave-le').checked = !!m.wave_le;
    requestAnimationFrame(() => ['#rom-flash', '#rom-style', '#rom-wave'].forEach((q) => { const e = $(q); e.scrollLeft = e.scrollWidth; }));   // the file names show
    const a = m.audio || {};
    fillSel($('#audio-dev'), (a.opts || []).concat([{ value: '*other', label: 'Other device...' }]), a.cur || '', true);
    $('#audio-dev-other').hidden = true;
    const mi = m.midi || {};
    fillSel($('#emu-midi-in'), (mi.in || {}).opts, (mi.in || {}).cur, true);
    fillSel($('#emu-midi-a'), (mi.a || {}).opts, (mi.a || {}).cur, true);
    fillSel($('#emu-midi-b'), (mi.b || {}).opts, (mi.b || {}).cur, true);
  }
  function setupNote(t, err) { const n = $('#setup-note'); n.textContent = t || ''; n.classList.toggle('err', !!err); }
  $('#audio-dev').onchange = (e) => { const o = e.target.value === '*other'; $('#audio-dev-other').hidden = !o; if (o) $('#audio-dev-other').focus(); };
  $('#btn-setup').onclick = () => { if (!setup.info) return; setupInfo(setup.info); setupNote(''); $('#browser').hidden = true; setupEl.hidden = false; };
  $('#setup-close').onclick = () => { setupEl.hidden = true; };
  setupEl.onclick = (e) => { if (e.target === setupEl) setupEl.hidden = true; };
  $('#setup-apply').onclick = () => {
    const a = $('#audio-dev').value === '*other' ? $('#audio-dev-other').value.trim() : $('#audio-dev').value;
    const m = { t: 'setup_apply', flash: $('#rom-flash').value.trim(), style: $('#rom-style').value.trim(), wave: $('#rom-wave').value.trim(),
                wave_le: $('#rom-wave-le').checked, audio: a, midi_in: $('#emu-midi-in').value, midi_a: $('#emu-midi-a').value, midi_b: $('#emu-midi-b').value };
    setupNote('Applying...');
    send(m);
  };
  function setupResult(m) {
    setupNote(m.note || (m.ok ? 'Done' : 'Failed'), !m.ok);
    if (m.restart) { link.retryUntil = Date.now() + 60000; setTimeout(() => { setupEl.hidden = true; }, 1500); }
  }
  setupEl.querySelectorAll('[data-browse]').forEach((b) => {
    b.onclick = () => {
      setup.browseFor = b.dataset.browse;
      const v = $('#' + setup.browseFor).value.trim();
      send({ t: 'ls', dir: v ? v.replace(/[\\/][^\\/]*$/, '') || v : '' });
    };
  });
  function browserList(m) {
    const box = $('#browser'), ul = $('#browser-list');
    box.hidden = false;
    $('#browser-path').textContent = m.dir + (m.err ? '  (' + m.err + ')' : '');
    ul.innerHTML = '';
    const item = (text, cls, fn, size) => {
      const li = document.createElement('li'); li.textContent = text; if (cls) li.className = cls;
      if (size !== undefined) { const sm = document.createElement('small'); sm.textContent = size; li.append(sm); }
      li.onclick = fn; ul.append(li);
    };
    if (m.parent !== undefined && m.parent !== null) item('..', 'dir', () => send({ t: 'ls', dir: m.parent }));
    (m.entries || []).forEach((en) => {
      if (en.d) item(en.n, 'dir', () => send({ t: 'ls', dir: en.p }));
      else item(en.n, '', () => { $('#' + setup.browseFor).value = en.p; box.hidden = true; },
                en.s >= 1048576 ? (en.s / 1048576).toFixed(1) + ' MB' : Math.ceil(en.s / 1024) + ' KB');
    });
  }

  function sendState() {
    send({ t: 'state', pots: Array.from(potRaw), sw: Array.from(swBits.slice(0, 11)), gpio: { effect: codeDown(0x58), card: cardIn }, fx: fxPos, vol: { master: knobState.master_vol, rec: knobState.rec_vol } });
  }

  // ---------------------------------------------------------------------------------------------- demo behaviour
  // With no emulator attached the panel drives its own lamps so the LED layer can be tried out.  The groups that
  // behave as radio buttons are the ones the firmware drives that way (panel map, "Selection groups").
  const RADIO = {
    mode: [0x22, 0x23, 0x24, 0x25], sel: [0x7B, 0x7C], wave: [0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F], afp: [0x8D, 0x8E, 0x8F],
    porta: [0x7D, 0x7E, 0x7F], ftype: [0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F], section: [0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x20, 0x21], mem: [0x86, 0x85]
  };
  const radioSet = (g, id) => RADIO[g].forEach((l) => setLed(l, l === id));
  const radioNext = (g) => { const a = RADIO[g]; const i = a.findIndex((l) => leds.has(l)); radioSet(g, a[(i + 1) % a.length]); };
  const toggle = (id) => setLed(id, !leds.has(id));
  const SECTION_CODES = { 0x05: 0x70, 0x06: 0x71, 0x07: 0x72, 0x18: 0x73, 0x19: 0x74, 0x1A: 0x75, 0x1B: 0x76, 0x1C: 0x77, 0x1D: 0x20, 0x1E: 0x21 };
  let lastEvent = 'no events yet';
  function demoReset() {
    leds.clear();
    radioSet('mode', 0x22); radioSet('sel', 0x7B); radioSet('wave', 0x6A); radioSet('afp', 0x8D); radioSet('porta', 0x7F); radioSet('ftype', 0x9A);
    radioSet('section', 0x70); radioSet('mem', 0x86); setSegText('120.0');
    renderAllLeds(); demoLcd();
  }
  function demoLcd() {
    if (link.open) return;
    lcdText(['RS7000  front panel', 'demo: no emulator attached', lastEvent.slice(0, 38), `ENC ${encCount.join(' ')}   PAD ${lastPadVel}`]);
  }
  function demoEvent(m) {
    if (m.t === 'sw') {
      lastEvent = fmt(m);
      if (m.down) {
        const c = m.code;
        if (c >= 0x3C && c <= 0x3F) radioSet('mode', 0x22 + c - 0x3C);
        else if (c === 0x53) radioNext('sel'); else if (c === 0x51) radioNext('wave'); else if (c === 0x52) radioNext('afp');
        else if (c === 0x50) radioNext('porta'); else if (c === 0x57) radioNext('ftype');
        else if (SECTION_CODES[c] !== undefined) radioSet('section', SECTION_CODES[c]);
        else if (c >= 0x08 && c <= 0x17) toggle(c < 0x10 ? c - 0x08 : 0x10 + c - 0x10);
        else if (c === 0x00) toggle(0x83); else if (c === 0x01) toggle(0x84); else if (c === 0x03) toggle(0x80);
        else if (c === 0x58) toggle(0xA0); else if (c === 0x54) toggle(0x68); else if (c === 0x55) toggle(0x69); else if (c === 0x56) toggle(0x78);
        else if (c === 0x29) radioNext('mem');
        else if (c === 0x41) toggle(0x94); else if (c === 0x44) setLed(0x95, true); else if (c === 0x43) { setLed(0x94, false); setLed(0x95, false); }
        else if (c >= 0x38 && c <= 0x3B) setLed(0x90 + c - 0x38, true);
      } else if (m.code >= 0x38 && m.code <= 0x3B) setLed(0x90 + m.code - 0x38, false);
    } else if (m.t === 'pot') { lastEvent = fmt(m); }
    else if (m.t === 'enc' || m.t === 'pad' || m.t === 'card') { lastEvent = fmt(m); }
    else return;
    demoLcd();
  }

  // ---------------------------------------------------------------------------------------------- start up
  let saved = null;
  try { saved = JSON.parse(localStorage.getItem('rs7000.knobs') || 'null'); } catch (e) { /* ignore */ }
  P.knobs.forEach((k) => setKnob(k.id, saved && typeof saved[k.id] === 'number' ? saved[k.id] : k.value, true));
  potRaw[15] = 200; potDirty.add(15); potDirty.add(23);
  // The MASTER EFFECT knobs and the effect type come back where they were left (localStorage).  On connect the page's
  // "state" carries them; the emulator sets the type and then turns the four knobs there (docs/MASTER_EFFECT_RESTORE.md).
  let savedFx = 0;
  try { const v = localStorage.getItem('rs7000.fx'); if (v !== null && +v >= 0 && +v <= 7) savedFx = +v; } catch (e) { /* ignore */ }
  setFx(savedFx, true);
  demoReset();
  lastEvent = 'no events yet'; logLines.length = 0; demoLcd();               // the start-up state is not an event
  if (matchMedia('(max-width: 1100px)').matches) { $('#stage').classList.add('no-drawer'); $('#btn-drawer').setAttribute('aria-expanded', 'false'); }

  window.RS7000Panel = {
    version: 1,
    on(fn) { listeners.push(fn); },                           // fn(message) for everything the panel sends
    receive,                                                   // feed a host message in (same as the WebSocket)
    setLed, setLedWord, setSegText, lcdFrame,
    press: (code) => press(code, 'api'), release: (code) => release(code, 'api'),
    setPot(slot, raw) { if (slotKnob[slot]) setKnob(slotKnob[slot].id, raw / 255); else { potRaw[slot] = raw; potDirty.add(slot); send({ t: 'pot', slot, v: raw }); } },
    connect, disconnect,
    midi: (bytes) => send({ t: 'midi', b: Array.from(bytes) }),   // bytes for the emulator's MIDI IN (as from a MIDI port)
    resetKnobs,                                                 // every knob back to the drawn position
    ledTest: setLedTest,                                        // light every LED (true) / back to the real state (false)
    logText,                                                    // everything sent / received, one line each ("> " sent, "< " received)
    lcdContrast: (v) => (v === undefined ? lcdContrast : setLcdContrast(v, true)),   // 0..100, 50 = normal
    lcdLook: (hue, inv) => (hue === undefined ? { hue: lcdHue, inv: lcdInv, colors: lcdColors() } : setLcdLook(hue, inv, true)),   // hue 0..100 (0 = green, 100 = white), inverted
    segText,                                                    // the BPM display as text ("120.0")
    pianoRoll: () => (pr ? pr.state() : null),                  // the Piano Roll window's state (tests)
    pianoRollHead: () => (pr ? pr.head() : null),               // its play head: shown, tick in the phrase, x (tests)
    lcdCanvasSize: (w, h) => { lcdFit(w, h); lcdRender(); return [lcdCv.width, lcdCv.height]; },   // (tests) draw at w x h; no args = the shown size
    sound: (on) => (on ? soundOn() : soundOff()),               // must be called from a user gesture the first time
    midiTiming: () => ({ off: mclock.off, latency: Math.max(mclock.lat, mclock.snd) }),   // MIDI OUT time stamps (docs/TIMING.md)
    audioStats: () => ({ on: audio.on, blocks: audio.blocks, bad: audio.bad, rate: audio.ctx ? audio.ctx.sampleRate : 0, player: audio.last })
  };
})();
