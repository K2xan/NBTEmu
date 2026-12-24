// NBTemu interface. Talks to the C# host (runner\NbtHost.cs) through WebView2:
//   host -> page: shared buffers (RGB565 frames, two slots) + JSON messages {t:"frame"|"status"|"log"|"fb"}
//   page -> host: strings "cmd <emulator command>", "usb-folder", "aux wav" ...
'use strict';
// ?stub in a normal browser: record what would be sent to the host in window.__posts (UI tests without the emulator)
const wv = (window.chrome && window.chrome.webview) ||
  (location.search.includes('stub') ? { postMessage: m => (window.__posts = window.__posts || []).push(m), addEventListener() {} } : null);
const $ = id => document.getElementById(id);
const post = m => { if (wv) wv.postMessage(m); };

/* ---------------- screen: RGB565 frames drawn with WebGL ---------------- */
const canvas = $('screen');
// WebGL2: the RGB565 frame path below and the GPU replay of the HMI's GL stream (glreplay.js) share this context
const gl = canvas.getContext('webgl2', { antialias: false, alpha: false, depth: false, stencil: false, preserveDrawingBuffer: true, desynchronized: true });
let remote = false;                  // true once the HMI's GL command stream arrives (SGL_REMOTE=1 in the guest)
let tex, texW = 0, texH = 0;
const slots = [];                     // shared buffers from the host: {u16: Uint16Array, w, h}
let pendingSlot = -1, drawQueued = false, haveFrame = false;
(function initGL() {
  const vs = 'attribute vec2 p; varying vec2 uv; void main(){ uv = vec2((p.x+1.0)*0.5, (1.0-p.y)*0.5); gl_Position = vec4(p,0.0,1.0); }';
  const fs = 'precision mediump float; varying vec2 uv; uniform sampler2D t; void main(){ gl_FragColor = vec4(texture2D(t, uv).rgb, 1.0); }';
  const sh = (type, src) => { const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s); return s; };
  const pr = gl.createProgram(); gl.attachShader(pr, sh(gl.VERTEX_SHADER, vs)); gl.attachShader(pr, sh(gl.FRAGMENT_SHADER, fs)); gl.linkProgram(pr); gl.useProgram(pr);
  const b = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, b);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1,-1, 1,-1, -1,1, 1,1]), gl.STATIC_DRAW);
  const loc = gl.getAttribLocation(pr, 'p'); gl.enableVertexAttribArray(loc); gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);
  tex = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 2);
  for (const [k, v] of [[gl.TEXTURE_MIN_FILTER, gl.LINEAR], [gl.TEXTURE_MAG_FILTER, gl.LINEAR], [gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE], [gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE]])
    gl.texParameteri(gl.TEXTURE_2D, k, v);
  gl.clearColor(0, 0, 0, 1); gl.clear(gl.COLOR_BUFFER_BIT);
})();
function resizeCanvas() {          // backing store = displayed size (sharp at any window size), 1280x480 minimum detail
  if (remote) return;               // GPU replay draws the 1280x480 screen 1:1
  const r = canvas.getBoundingClientRect(), d = window.devicePixelRatio || 1;
  const w = Math.max(320, Math.round(r.width * d)), h = Math.max(120, Math.round(r.height * d));
  if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; gl.viewport(0, 0, w, h); if (haveFrame) gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4); }
}
new ResizeObserver(resizeCanvas).observe(canvas);
function drawFrame() {             // only the newest frame is uploaded, once per display refresh
  drawQueued = false; const s = slots[pendingSlot]; pendingSlot = -1; if (!s || remote) return;
  if (s.w !== texW || s.h !== texH) { gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, s.w, s.h, 0, gl.RGB, gl.UNSIGNED_SHORT_5_6_5, s.u16); texW = s.w; texH = s.h; }
  else gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, s.w, s.h, gl.RGB, gl.UNSIGNED_SHORT_5_6_5, s.u16);
  gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  if (!haveFrame) { haveFrame = true; $('boot').classList.add('hide'); }
}

/* ---------------- GPU replay of the HMI's GL command stream ---------------- */
let glU8 = null, glQueue = [], shadersReady = false, glDone = 0, glFrames = 0;
GLR.init(gl, canvas, m => { console.warn(m); post('jslog ' + m); }, n => { glFrames = n; });
function glPump() {
  if (!shadersReady || !glU8) return;
  while (glQueue.length) {
    const m = glQueue.shift();
    if (m.reset) { remote = true; GLR.reset(); $('boot').classList.add('hide'); haveFrame = true; $('screenInfo').textContent = '1280 × 480 · GPU rendering · wheel = rotate, click = push'; continue; }
    try { GLR.exec(glU8, m.off, m.len); } catch (err) { post('jslog glreplay exception: ' + err); }
    glDone = m.end; post('glack ' + glDone);
  }
}

/* ---------------- messages from the host ---------------- */
if (wv) {
  wv.addEventListener('sharedbufferreceived', e => {
    const m = e.additionalData || {}; const buf = e.getBuffer();
    if (m.t === 'glbuf') { glU8 = new Uint8Array(buf); glPump(); return; }
    slots[m.slot] = { u16: new Uint16Array(buf), w: m.w, h: m.h };
    $('screenInfo').textContent = `${m.w} × ${m.h} · wheel = rotate, click = push`;
  });
  wv.addEventListener('message', e => {
    const m = e.data;
    if (m.t === 'gl') { glQueue.push(m); glPump(); return; }
    if (m.t === 'serial') { const s = atob(m.b64), b = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i); serAdd(m.unit, m.dir, b); return; }
    if (m.t === 'report') { reportDone(m); return; }
    if (m.t === 'nav') { navEnd(m.code); return; }
    if (m.t === 'hud') { HUD.feedB64(m.b64, m.tx); return; }
    if (m.t === 'hudreset') { HUD.reset(); return; }
    if (m.t === 'glreset') { glQueue.push({ reset: true }); glPump(); return; }
    if (m.t === 'shaders') { GLR.setShaders(m.list); shadersReady = true; glPump(); return; }
    if (m.t === 'frame') { pendingSlot = m.slot; if (!drawQueued) { drawQueued = true; requestAnimationFrame(drawFrame); } }
    else if (m.t === 'status') status(m);
    else if (m.t === 'log') { const l = $('log'); l.textContent = m.text; l.scrollTop = l.scrollHeight; }
  });
}

/* ---------------- status ---------------- */
const fpsHist = [];
function fmtTime(s) { const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60, x = s % 60; return (h ? h + ':' : '') + String(m).padStart(2, '0') + ':' + String(x).padStart(2, '0'); }
function status(m) {
  const st = $('state'), dot = $('navDot'), conn = $('conn');
  if (!m.running) { st.textContent = 'Stopped'; st.className = 'badge b-stop'; dot.className = 'live-dot'; $('bootText').textContent = `The emulator stopped (exit code ${m.exit}).`; $('bootSub').textContent = 'Press Make log for a bug report.'; $('boot').classList.remove('hide'); }
  else if (!m.frames) { st.textContent = 'Starting'; st.className = 'badge b-boot'; dot.className = 'live-dot on';
    $('bootBar').style.width = Math.min(97, m.uptime / 80 * 100) + '%';
    $('bootSub').textContent = m.uptime > 180 ? 'This takes longer than usual. Press Make log for a bug report.' : m.uptime < 15 ? 'QNX kernel and drivers' : m.uptime < 40 ? 'system services (starter, MOST, DSI)' : 'HMI starting (about 60–90 s in total)'; }
  else { st.textContent = 'Running'; st.className = 'badge b-run'; dot.className = 'live-dot on'; }
  conn.className = 'conn ' + (m.running ? 'ok' : 'bad'); $('connText').textContent = m.running ? 'connected' : 'stopped';
  $('uptime').textContent = 'Uptime ' + fmtTime(m.uptime);
  $('fps').textContent = (m.frames ? m.fps.toFixed(0) : '—') + ' fps';
  $('lat').textContent = 'latency ' + (m.latencyMedian >= 0 ? Math.round(m.latencyMedian) + ' ms' : '—');
  $('lastCmd').textContent = m.lastCmd ? 'last: ' + m.lastCmd : '';
  // media
  $('soundState').textContent = m.muted ? 'muted' : m.sound;
  $('meter').style.width = Math.min(100, m.level * 400) + '%';
  $('labels').textContent = m.labels || '—';
  $('auxStatus').textContent = m.aux + (m.auxActive ? ' · AUX source active in the HU' : '');
  $('usbAuto').checked = m.usbAuto; $('usbStatus').textContent = m.usb || '';
  const sticks = $('sticks');
  const html = m.sticks.length ? m.sticks.map(s => `<div class="stick"><svg viewBox="0 0 24 24"><rect x="7" y="2" width="10" height="9" rx="1"/><rect x="5" y="11" width="14" height="11" rx="2"/></svg><span>${s.replace(/</g, '&lt;')}</span></div>`).join('')
                               : '<div class="muted">no USB stick · drop-in folders with “Plug in a folder…”</div>';
  if (sticks.innerHTML !== html) sticks.innerHTML = html;
  // stats
  $('sFps').textContent = m.frames ? m.fps.toFixed(0) : '—'; $('sFrames').textContent = m.frames;
  $('sLat').textContent = m.latency >= 0 ? Math.round(m.latency) : '—'; $('sLatMed').textContent = m.latencyMedian >= 0 ? Math.round(m.latencyMedian) : '—';
  fpsHist.push(m.frames ? m.fps : 0); if (fpsHist.length > 240) fpsHist.shift(); spark();
  if (m.serial) { ser.status = m.serial; if ($('pane-serial').classList.contains('on')) {
    const st = ser.status.find(s => s.unit === ser.unit);
    if (st) $('serInfo').textContent = `/dev/ser${st.unit} · TCP 127.0.0.1:${5560 + st.unit} · ${st.connected ? 'connected' : 'not connected (start NBTemu-Live)'} · rx ${st.rx} B, tx ${st.tx} B`; } }
}
function spark() {
  const c = $('spark'), x = c.getContext('2d'), w = c.width, h = c.height, max = Math.max(30, ...fpsHist);
  x.clearRect(0, 0, w, h); x.strokeStyle = '#ffffff14'; x.beginPath();
  for (const v of [10, 20, 30]) { const y = h - v / max * (h - 10) - 4; x.moveTo(0, y); x.lineTo(w, y); } x.stroke();
  x.strokeStyle = '#ff7a1f'; x.lineWidth = 2; x.beginPath();
  fpsHist.forEach((v, i) => { const px = w - (fpsHist.length - 1 - i) * (w / 240), py = h - v / max * (h - 10) - 4; i ? x.lineTo(px, py) : x.moveTo(px, py); }); x.stroke();
  x.fillStyle = '#98989f'; x.font = '11px Segoe UI'; x.fillText('fps (last minute)', 8, 14);
}

/* ---------------- input ---------------- */
function flash(el) { if (!el) return; el.classList.add('flash'); setTimeout(() => el.classList.remove('flash'), 140); }
function cmd(c, el) { post('cmd ' + c); flash(el); }
let rotAcc = 0, rotTimer = 0;
function rot(n) {                     // first step goes out at once (latency), quick follow-ups are merged
  if (!rotTimer) { cmd('ROT ' + n); rotTimer = setTimeout(flushRot, 30); return; }
  rotAcc += n;
}
function flushRot() { rotTimer = 0; if (rotAcc) { const n = rotAcc; rotAcc = 0; cmd('ROT ' + n); rotTimer = setTimeout(flushRot, 30); } }
const keyEl = k => document.querySelector(`.hk[data-key="${k}"]`);
/* press / hold / release like the real controller: the press goes out on pointer/key down, the release on up, and the
   HMI itself decides between a short press and a long press (e.g. holding BACK, MENU or the knob) */
const held = new Map();               // control id -> {base, el}
function press(id, base, el) {
  if (held.has(id)) return;
  held.set(id, { base, el }); post('cmd ' + base + ' DOWN'); if (el) el.classList.add('held');
}
function release(id) {
  const h = held.get(id); if (!h) return;
  held.delete(id); post('cmd ' + h.base + ' UP'); if (h.el) h.el.classList.remove('held');
}
function releaseAll() { for (const id of [...held.keys()]) release(id); }
window.addEventListener('blur', releaseAll);
function holdable(el, id, base, fx) {      // pointer press on an element, released wherever the pointer goes up
  el.addEventListener('pointerdown', e => {
    if (e.button !== 0) return;
    e.preventDefault(); e.stopPropagation(); el.setPointerCapture(e.pointerId); press(id, base, fx || el);
  });
  const up = () => release(id);
  el.addEventListener('pointerup', up); el.addEventListener('pointercancel', up); el.addEventListener('lostpointercapture', up);
}
document.querySelectorAll('.hk').forEach(b => holdable(b, 'key:' + b.dataset.key, 'KEY ' + b.dataset.key));
document.querySelectorAll('[data-tilt]').forEach(p => holdable(p, 'tilt:' + p.dataset.tilt, 'TILT ' + p.dataset.tilt));
holdable($('press'), 'push', 'PUSH', $('pressRing'));
document.querySelectorAll('[data-cmd]').forEach(b => b.addEventListener('click', () => cmd(b.dataset.cmd)));

// rotor: chrome ring ticks + drag to turn (one detent per 15 degrees) + wheel
(function () {
  const g = $('ticks'), r1 = 92, r2 = 100;
  for (let i = 0; i < 120; i++) { const a = i * 3 * Math.PI / 180, l = document.createElementNS('http://www.w3.org/2000/svg', 'line');
    l.setAttribute('x1', 110 + r1 * Math.cos(a)); l.setAttribute('y1', 110 + r1 * Math.sin(a)); l.setAttribute('x2', 110 + r2 * Math.cos(a)); l.setAttribute('y2', 110 + r2 * Math.sin(a)); g.appendChild(l); }
  const rotor = $('rotor'); let dragA = null, turned = 0;
  const ang = e => { const r = rotor.getBoundingClientRect(); return Math.atan2(e.clientY - r.top - r.height / 2, e.clientX - r.left - r.width / 2) * 180 / Math.PI; };
  rotor.addEventListener('pointerdown', e => { dragA = ang(e); rotor.setPointerCapture(e.pointerId); });
  rotor.addEventListener('pointermove', e => {
    if (dragA === null) return; let d = ang(e) - dragA; if (d > 180) d -= 360; if (d < -180) d += 360;
    if (Math.abs(d) >= 15) { const n = Math.trunc(d / 15); rot(n); dragA += n * 15; turned += n * 15; g.setAttribute('transform', `rotate(${turned} 110 110)`); }
  });
  rotor.addEventListener('pointerup', () => { dragA = null; });
})();
let wheelAcc = 0;
function onWheel(e) { e.preventDefault(); wheelAcc += e.deltaY; const s = Math.trunc(wheelAcc / 100); if (s) { wheelAcc -= s * 100; rot(s); } }
$('rotor').addEventListener('wheel', onWheel, { passive: false });
canvas.addEventListener('wheel', onWheel, { passive: false });
// on the screen: left button = knob push, right button = BACK (both held while the mouse button is down)
canvas.addEventListener('pointerdown', e => {
  if (e.button === 0) { canvas.setPointerCapture(e.pointerId); press('scr-push', 'PUSH', $('pressRing')); }
  else if (e.button === 2) { canvas.setPointerCapture(e.pointerId); press('scr-back', 'KEY BACK', keyEl('BACK')); }
});
canvas.addEventListener('pointerup', e => release(e.button === 2 ? 'scr-back' : 'scr-push'));
canvas.addEventListener('lostpointercapture', () => { release('scr-push'); release('scr-back'); });
canvas.addEventListener('contextmenu', e => e.preventDefault());

// keyboard: the key's own down/up are the press and release (auto-repeat is ignored, rotation repeats)
const KEYS = { m: 'MENU', b: 'BACK', escape: 'BACK', backspace: 'BACK', o: 'OPTION', r: 'K5', c: 'K4', n: 'K7', t: 'K6' };
function keyControl(e) {
  const k = e.key.toLowerCase();
  // tilt bits as the HMI decodes them (key code 9 + n): 1 = north/up, 4 = south/down, 8 = west/left, 2 = east/right
  if ((k === 'arrowleft' || k === 'arrowright') && e.shiftKey) { const d = k === 'arrowleft' ? 8 : 2; return { id: 'kb:tilt' + d, base: 'TILT ' + d, el: document.querySelector(`[data-tilt="${d}"]`) }; }
  if (k === 'arrowup' || k === 'arrowdown') { const d = k === 'arrowup' ? 1 : 4; return { id: 'kb:tilt' + d, base: 'TILT ' + d, el: document.querySelector(`[data-tilt="${d}"]`) }; }
  if (k === 'enter' || k === ' ') return { id: 'kb:push', base: 'PUSH', el: $('pressRing') };
  if (KEYS[k]) return { id: 'kb:' + KEYS[k], base: 'KEY ' + KEYS[k], el: keyEl(KEYS[k]) };
  return null;
}
document.addEventListener('keydown', e => {
  if (e.target && e.target.closest && e.target.closest('input,textarea')) return;
  const k = e.key.toLowerCase();
  if (e.key === 'F11') { e.preventDefault(); toggleFull(); return; }
  if ((k === 'arrowleft' || k === 'arrowright') && !e.shiftKey) { e.preventDefault(); rot(k === 'arrowleft' ? -1 : 1); return; }
  const c = keyControl(e); if (!c) return;
  e.preventDefault(); if (!e.repeat) press(c.id, c.base, c.el);
});
document.addEventListener('keyup', e => {
  const c = keyControl(e); if (c) { e.preventDefault(); release(c.id); }
  if (e.key === 'Shift') { release('kb:tilt8'); release('kb:tilt2'); }
});

/* ---------------- serial ports (guest /dev/ser3, ser4: ISA UARTs on TCP 5563/5564) ---------------- */
const ser = { unit: 3, view: 'text', data: { 3: [], 4: [] }, status: [] };
const SERMAX = 4000;                               // chunks kept per port
function serRender() {
  const l = $('serLog'), chunks = ser.data[ser.unit], atEnd = l.scrollTop + l.clientHeight >= l.scrollHeight - 4;
  let out = '';
  for (const c of chunks) {
    if (ser.view === 'hex') out += (c.dir === 'tx' ? '> ' : '< ') + Array.from(c.b, x => x.toString(16).padStart(2, '0')).join(' ') + '\n';
    else out += Array.from(c.b, x => x === 10 || x === 13 || x === 9 || (x >= 32 && x < 127) ? String.fromCharCode(x) : '·').join('');
  }
  l.textContent = out || '(nothing received on ser' + ser.unit + ' yet)'; if (atEnd) l.scrollTop = l.scrollHeight;
  const st = ser.status.find(s => s.unit === ser.unit);
  $('serInfo').textContent = st ? `/dev/ser${st.unit} · TCP 127.0.0.1:${5560 + st.unit} · ${st.connected ? 'connected' : 'not connected (start NBTemu-Live)'} · rx ${st.rx} B, tx ${st.tx} B` : '—';
}
function serAdd(unit, dir, b) {
  const a = ser.data[unit]; if (!a) return;
  a.push({ dir, b }); if (a.length > SERMAX) a.splice(0, a.length - SERMAX);
  if (unit === ser.unit && $('pane-serial').classList.contains('on')) serRender();
}
function serSend() {
  const v = $('serIn').value; let bytes;
  if (ser.view === 'hex') bytes = (v.match(/[0-9a-f]{2}/gi) || []).map(h => parseInt(h, 16));
  else bytes = Array.from(new TextEncoder().encode(v + $('serEol').value.replace('\\r', '\r').replace('\\n', '\n')));
  if (!bytes.length) return;
  post('serial-send ' + ser.unit + ' ' + btoa(String.fromCharCode(...bytes))); $('serIn').value = '';
}
seg('serSeg', v => { ser.unit = +v; serRender(); });
seg('serView', v => { ser.view = v; serRender(); });
$('serClear').onclick = () => { ser.data[ser.unit] = []; serRender(); };
$('serSend').onclick = serSend;
$('serIn').addEventListener('keydown', e => { e.stopPropagation(); if (e.key === 'Enter') serSend(); });
$('serIn').addEventListener('keyup', e => e.stopPropagation());

/* ---------------- panels / buttons ---------------- */
function showTab(t) {
  document.querySelectorAll('#tabs button').forEach(b => b.classList.toggle('on', b.dataset.tab === t));
  document.querySelectorAll('.pane').forEach(p => p.classList.toggle('on', p.id === 'pane-' + t));
  if (t === 'stats') post('log');
  if (t === 'serial') serRender();
  if (t === 'hud') HUD.render();
}
document.querySelectorAll('#tabs button').forEach(b => b.addEventListener('click', () => showTab(b.dataset.tab)));
document.querySelectorAll('.nav[data-tab]').forEach(a => a.addEventListener('click', () => showTab(a.dataset.tab)));
function seg(id, on) { const s = $(id); s.querySelectorAll('button').forEach(b => b.addEventListener('click', () => { s.querySelectorAll('button').forEach(x => x.classList.toggle('on', x === b)); on(b.dataset.v); })); }
seg('bezelSeg', v => { $('display').classList.toggle('bezel', v === '1'); try { localStorage.setItem('nbtemu.bezel', v); } catch (e) {} });
seg('auxSeg', v => post('aux ' + v));
seg('powerSeg', v => cmd('POWER ' + v));
try { if (localStorage.getItem('nbtemu.bezel') === '0') document.querySelector('#bezelSeg [data-v="0"]').click(); } catch (e) {}
$('usbFolder').onclick = () => post('usb-folder');
$('usbEject').onclick = () => post('usb-eject');
$('usbAuto').onchange = e => post('usb-auto ' + (e.target.checked ? 1 : 0));
$('mute').onchange = e => post('mute ' + (e.target.checked ? 1 : 0));
$('logBtn').onclick = () => post('log');
$('openFolder').onclick = () => post('open-folder');
/* "Make log": MakeReport in NbtHost.cs writes a zip into the folder logs; the button is also on the start picture, for a head unit that does not come up */
const logBtns = document.querySelectorAll('.makelog');
logBtns.forEach(b => { for (const ev of ['pointerdown', 'click', 'wheel']) b.addEventListener(ev, e => e.stopPropagation());
  b.addEventListener('click', () => { logBtns.forEach(x => { x.disabled = true; x.textContent = 'Making log...'; }); post('report'); }); });
function reportDone(m) {
  logBtns.forEach(x => { x.disabled = false; x.textContent = m.error ? 'Log failed' : 'Log made'; }); setTimeout(() => logBtns.forEach(x => { if (!x.disabled) x.textContent = 'Make log'; }), 4000);
  $('reportInfo').textContent = m.error ? 'That did not work: ' + m.error : `Saved in the NBTemu folder: logs\\${m.file}. Look through it before you share it.`;
  if (!m.error) { $('showLog').hidden = false; post('report-show'); }
}
$('showLog').onclick = () => post('report-show');
$('stopBtn').onclick = () => { if (confirm('Stop the emulator and close NBTemu?')) post('stop'); };
function toggleFull() { document.body.classList.toggle('full'); post('fullscreen'); }
$('fullBtn').onclick = toggleFull;

if (!wv) {                              // opened in a normal browser (design preview): show a placeholder
  $('bootText').textContent = 'Preview: open NBTemu-Live.bat to connect to the emulator';
  status({ running: true, frames: 0, uptime: 42, fps: 0, latency: -1, latencyMedian: -1, lastCmd: '', sound: 'no sound yet', level: 0, muted: false,
           aux: 'AUX: off', auxActive: false, labels: '', usb: '', usbAuto: true, sticks: [] });
}

/* ---------------- cluster / HUD ---------------- */
HUD.attach($('hudCanvas'), $('hudLog'));
$('hudClear').addEventListener('click', () => HUD.reset());
/* "Test drawing": asks emu-jacinto to feed HUD_Terminal calls through the same path a nav/mod would use
 * (HUDIN lines: create an image instance, colours, an arrow polygon, a circle, visibility, a text area) */
$('hudDemo').addEventListener('click', () => {
  const L = [['200', '0101', '0000 01 00 01 41525257 00'], ['218', '0102', '0001 02'], ['21B', '0103', '0001 01'], ['21C', '0104', '0001 01'],
    ['219', '0105', '0001 03'], ['21D', '0106', '0001 01 01 00C80028 00F00078 00DC0078 00DC00C8 00B400C8 00B40078 00A00078'],
    ['21E', '0107', '0001 02 00C8 00B4 000C 00000000 00000168'], ['204', '0108', '0001 01'],
    ['200', '0109', '0000 02 00 01 54455854 00'], ['210', '010A', '0002 01 3330306D 00'], ['204', '010B', '0002 01']];
  for (const [f, sh, d] of L) cmd(`HUDIN 2005 0100 ${f} 6 ${(sh + d).replace(/ /g, '')}`);
});

/* cluster + HUD screens and the driving simulator (car.js; pictures and signals: kombi.js); the simulated values are not sent to the head unit */
KOMBI.attach($('icView'), $('hudView'));
KOMBI.onstate = s => { $('icState').textContent = s.state ? `BMW 6WB software running · ${s.fps} fps` : 'cluster software not running'; };
seg('icSeg', v => { $('icCard').dataset.show = v; });
seg('simSel', v => { CAR.s.sel = v; }); seg('simAssist', v => { CAR.s.assist = v; }); seg('simLane', v => { CAR.s.lane = +v; }); seg('simAhead', v => { CAR.s.ahead = +v;      // only ACC shows the car ahead: switch it on, if this car has it
  if (+v && EQUIP.e.acc) { if (CAR.s.assist !== 'acc') document.querySelector('#simAssist [data-v="acc"]').click(); if (CAR.s.standby) document.querySelector('[data-sim="standby"]').click(); } });
const selShow = () => document.querySelectorAll('#simSel button').forEach(b => b.classList.toggle('on', b.dataset.v === CAR.s.sel));
$('simUp').addEventListener('click', () => { CAR.shift(1); selShow(); }); $('simDown').addEventListener('click', () => { CAR.shift(-1); selShow(); });
$('simRear').addEventListener('change', e => { CAR.s.rear = e.target.value; }); $('simPass').addEventListener('change', e => { CAR.s.pass = +e.target.value; });
$('simNivi').addEventListener('change', e => { CAR.s.nivi = e.target.value; }); seg('simNiviPos', v => { CAR.s.niviPos = +v; });
$('simDist').addEventListener('input', e => { CAR.s.dist = +e.target.value; });
$('simBc').addEventListener('click', () => { CAR.s.bc = true; setTimeout(() => { CAR.s.bc = false; }, 200); });
$('simLang').addEventListener('change', e => { CAR.s.lang = e.target.value; }); $('simUnits').addEventListener('change', e => { CAR.s.units = e.target.value; });
$('simWarn').addEventListener('change', e => { CAR.s.warn = e.target.value; $('simWarnNo').value = ''; });
$('simWarnNo').addEventListener('change', e => { const v = e.target.value.trim(); $('simWarn').value = ''; CAR.s.warn = /^[0-9a-f]{1,4}$/i.test(v) ? v.toLowerCase().padStart(4, '0') : ''; });
const lvlBtns = document.querySelectorAll('[data-warnlvl]'); lvlBtns.forEach(b => b.addEventListener('click', () => { const n = +b.dataset.warnlvl; CAR.s.brakeWarn = CAR.s.brakeWarn === n ? 0 : n; lvlBtns.forEach(x => x.classList.toggle('on', +x.dataset.warnlvl === CAR.s.brakeWarn)); }));
/* equipment: a change reaches the cluster with the next signals (kombi.js, coding) */
{ const e = EQUIP.e, put = () => EQUIP.save();
  const split = b => b.name.match(/^(.*) \((\w+)\)$/), boxes = {}, el = (t, c, x) => { const n = document.createElement(t); if (c) n.className = c; if (x) n.textContent = x; return n; };
  const pick = (body, engine) => { EQUIP.choose(body, engine); const r = !'67'.includes(e.body); if (body !== shown && e.rear3 !== r) { e.rear3 = r; boxes.rear3.checked = r; } show(); put(); };     // coupé and convertible: two rear seats
  let shown = '';
  function show() {
    const c = EQUIP.car(), [, name, code] = split(c.body), hp = Math.round(c.kw * 1.35962);
    document.querySelectorAll('#carTiles button').forEach(b => { const on = b.dataset.v === c.body.id; b.classList.toggle('on', on); b.setAttribute('aria-pressed', on); });
    if (shown !== c.body.id) $('carEngines').replaceChildren(...[['Diesel', true], ['Petrol', false]].flatMap(([n, d]) => { const w = el('div', 'engw'); for (const g of c.body.engines.filter(g => g.diesel === d)) { const b = el('button', 'eng', g.name); b.dataset.v = g.name; b.append(el('span', '', g.kw + ' kW')); b.addEventListener('click', () => pick(e.body, g.name)); w.append(b); } return [el('div', 'muted small', n), w]; }));
    shown = c.body.id; document.querySelectorAll('#carEngines button').forEach(b => { const on = b.dataset.v === c.name; b.classList.toggle('on', on); b.setAttribute('aria-pressed', on); });
    $('eqInfo').textContent = `${hp} hp. Rev counter to ${c.diesel ? 6 : 7}, red from ${c.red.toLocaleString('en')} rpm. Power gauge in Sport to ${80 + 80 * c.gauge} kW.`;
    const t = { short: `${code} ${c.name}`, long: `BMW ${name} (${code}) ${c.name}, ${c.diesel ? 'diesel' : 'petrol'}, ${c.kw} kW` }; document.querySelectorAll('[data-car]').forEach(x => { x.textContent = t[x.dataset.car]; });
  }
  for (const b of EQUIP.BODY) {
    const [, name, code] = split(b), t = el('button', 'cartile'); t.dataset.v = b.id;
    t.innerHTML = `<svg viewBox="0 0 96 36"><path d="M4 26${EQUIP.SIDE[b.id]}H81a7 7 0 0 0-14 0H29a7 7 0 0 0-14 0z"/><circle cx="22" cy="27" r="5"/><circle cx="74" cy="27" r="5"/></svg>`;
    t.append(el('span', '', name), el('span', 'muted small', code)); t.addEventListener('click', () => pick(b.id, e.engine)); $('carTiles').append(t);
  }
  for (const [id, k, l] of [['eqLogo', 'badge', EQUIP.LOGO], ['eqModes', 'modes', EQUIP.MODES]]) { for (const [v, n] of l) $(id).add(new Option(n, v)); $(id).value = e[k]; $(id).addEventListener('change', x => { e[k] = x.target.value; put(); }); }
  for (const g of new Set(EQUIP.LIST.map(x => x[3]))) {
    const w = el('div', 'eqlist'); $('eqList').append(el('div', 'eqh', g), w);
    for (const [k, n] of EQUIP.LIST.filter(x => x[3] === g)) { const l = el('label'), c = el('input'); c.type = 'checkbox'; c.checked = e[k]; boxes[k] = c; c.addEventListener('change', () => { e[k] = c.checked; put(); }); l.append(c, ' ' + n); w.append(l); }
  }
  const all = v => { for (const k in boxes) if (k !== 'rear3') e[k] = boxes[k].checked = v; put(); }; $('eqAll').addEventListener('click', () => all(true)); $('eqNone').addEventListener('click', () => all(false));
  $('toCar').addEventListener('click', () => showTab('vehicle')); show(); }
/* any signal of the cluster firmware by its name; the emulator ignores a wrong length, so check it here */
{ let len = null; const load = async () => { if (len) return true; try { const t = await (await fetch(KOMBI.base + '/signals')).text(), m = {}; for (const l of t.split('\n')) { const [n, c] = l.split(' '); if (n) m[n] = +c; } if (!Object.keys(m).length) return false; len = m; $('sigNames').append(...Object.keys(m).sort().map(n => new Option(`${m[n]} bytes`, n))); return true; } catch { return false; } };
  $('sigName').addEventListener('focus', load); $('sigName').addEventListener('input', async e => { await load(); const n = len && len[e.target.value]; if (n) $('sigInfo').textContent = `${n} byte${n > 1 ? 's' : ''}`; });
  const send = async () => { const n = $('sigName').value.trim(), h = $('sigHex').value.replace(/\s/g, '').toLowerCase(), i = $('sigInfo');
    if (!await load()) { i.textContent = 'The cluster is not running.'; return; } if (!len[n]) { i.textContent = 'The cluster has no signal with this name.'; return; }
    if (!/^[0-9a-f]*$/.test(h) || h.length !== 2 * len[n]) { i.textContent = `This signal needs ${len[n]} byte${len[n] > 1 ? 's' : ''} (${2 * len[n]} hex digits).`; return; }
    KOMBI.set(n, h); i.textContent = 'Held: ' + Object.keys(KOMBI.extra).join(', '); };
  $('sigSend').addEventListener('click', send); $('sigHex').addEventListener('keydown', e => { if (e.key === 'Enter') send(); });
  $('sigClear').addEventListener('click', () => { const l = Object.keys(KOMBI.extra); if (l.length) fetch(KOMBI.base + '/signal', { method: 'POST', body: l.map(n => `${n} ${'00'.repeat(len[n])}`).join('\n') }).catch(() => {}).then(() => { for (const n of l) KOMBI.set(n, null); }); $('sigInfo').textContent = 'Released: back to what the simulated car sends, the rest to 0.'; }); } seg('simMode', v => { CAR.s.mode = v; });
/* directions of the sample route -> nbt-aacp on the head unit, once a second, as its phone session would write them (NbtHost.cs, tools/mods/nav_guest.sh) */
let navTimer = 0;
const NAV_HINT = $('navInfo').textContent;
const navSend = () => { post('nav ' + btoa(NAV.state())); const [d, u] = NAV.dist(); $('navInfo').textContent = `${d} ${u === 1 ? 'm' : 'km'}: ${NAV.step().road}`; };
function navSet(on) {
  if (on === !!navTimer) return;
  if (on) { NAV.reset(); navTimer = setInterval(navSend, 1000); navSend(); } else { clearInterval(navTimer); navTimer = 0; post('nav-stop'); $('navInfo').textContent = NAV_HINT; }
  $('simNav').classList.toggle('on', on);
}
function navEnd(code) {                 // the connection ended by itself
  if (!navTimer) return; navSet(false);
  $('navInfo').textContent = code === 3 ? 'nbt-aacp is not running on the head unit. Install it first (README, "Installing a mod").' : 'No connection to the head unit for the directions. Wait until iDrive is up and try again.';
}
$('simNav').addEventListener('click', () => navSet(!navTimer));
$('simAuto').addEventListener('click', () => { const s = CAR.s; s.auto = !s.auto; NAV.reset(); navSet(s.auto); if (s.auto) { s.on = true; s.sel = 'D'; $('simEngine').textContent = 'Engine off'; document.querySelectorAll('#simSel button').forEach(b => b.classList.toggle('on', b.dataset.v === 'D')); } else { s.cruise = 0; $('simLimit').value = String(s.limit); }
  $('simAuto').textContent = s.auto ? 'Stop demo drive' : 'Start demo drive'; $('simCruise').value = 0; $('simCruiseV').textContent = 'off'; });
$('simEngine').addEventListener('click', () => { CAR.s.on = !CAR.s.on; CAR.s.door = 0; $('simEngine').textContent = CAR.s.on ? 'Engine off' : 'Engine on'; });
/* the head unit knows the ignition too (Vehicle 05.00.21F TerminalStatus: 0D engine runs, 08 radio): some settings, like those of the HUD, are only open with it on */
let ign = true, ignN = 0; setInterval(() => { const on = CAR.s.on; if (on === ign && (on || ++ignN % 10)) return; ign = on; cmd('PROP 0100 05 00 21F ' + (on ? '0D0000' : '080000')); }, 1000);
$('simDoor').addEventListener('click', () => { const s = CAR.s; if (s.auto) $('simAuto').click(); s.on = false; s.speed = 0; s.door = 0; $('simEngine').textContent = 'Engine on'; setTimeout(() => { if (!s.on) s.door = 1; }, 100); });
$('simCruise').addEventListener('input', e => { CAR.s.cruise = CAR.s.auto ? CAR.s.cruise : +e.target.value; $('simCruiseV').textContent = +e.target.value ? e.target.value + ' km/h' : 'off'; });
$('simLimit').addEventListener('change', e => { CAR.s.limit = +e.target.value; });
$('simFuel').addEventListener('input', e => { CAR.s.fuel = e.target.value / 100; });
document.querySelectorAll('[data-sim]').forEach(b => b.addEventListener('click', () => { const k = b.dataset.sim; CAR.s[k] = !CAR.s[k]; if (CAR.s[k] && (k === 'left' || k === 'right')) { const o = k === 'left' ? 'right' : 'left'; CAR.s[o] = false; document.querySelector(`[data-sim="${o}"]`).classList.remove('on'); } b.classList.toggle('on', CAR.s[k]); }));
for (const [id, k] of [['simGas', 'throttle'], ['simBrake', 'brake']]) { const b = $(id); b.addEventListener('pointerdown', e => { b.setPointerCapture(e.pointerId); CAR.s[k] = 1; }); for (const ev of ['pointerup', 'lostpointercapture']) b.addEventListener(ev, () => { CAR.s[k] = 0; }); }
const simKey = (e, v) => { if (e.ctrlKey || (e.target && e.target.closest && e.target.closest('input,textarea,select'))) return; const k = e.key.toLowerCase(); if (k === 'w') CAR.s.throttle = v; else if (k === 's') CAR.s.brake = v; };
document.addEventListener('keydown', e => simKey(e, 1)); document.addEventListener('keyup', e => simKey(e, 0)); window.addEventListener('blur', () => { CAR.s.throttle = CAR.s.brake = 0; });
/* steering-wheel roller = MOST ControlElementsMFL 15.02: C31 RotaryPress, C30 RotarySteps (signed) */
document.querySelectorAll('[data-mfl]').forEach(b => b.addEventListener('click', () => {
  const [f, v] = { push: ['C31', '01'], up: ['C30', 'FF'], down: ['C30', '01'] }[b.dataset.mfl];
  cmd(`PROP 0100 15 02 ${f} ${v}`, b); cmd('WAIT 150'); cmd(`PROP 0100 15 02 ${f} 00`);
  /* the list is only up for 2-3 s; no list = the HMI has none for its current source (isModeAccessable 0) */
  clearTimeout(mflTimer); const t0 = performance.now(), info = $('mflInfo'); info.textContent = 'Waiting for the head unit...';
  const look = () => {
    if (KI.l.open) info.textContent = 'The head unit opened its list: see the head-up display.';
    else if (performance.now() - t0 < 1800) mflTimer = setTimeout(look, 60);
    else info.textContent = 'The head unit has no list for the current source. Click "Go to saved stations" first.';
  };
  look();
}));
let mflTimer = 0;
$('mflRadio').addEventListener('click', e => {   // Radio key twice = radio menu, then its second entry
  clearTimeout(mflTimer); const b = e.currentTarget, info = $('mflInfo'); b.disabled = true; info.textContent = 'Opening Radio > Saved stations...';
  for (const c of ['KEY K5', 'WAIT 3000', 'KEY K5', 'WAIT 3000', 'ROT 1', 'WAIT 1000', 'PUSH']) cmd(c);
  setTimeout(() => { b.disabled = false; info.textContent = 'Saved stations should be on the car display now. Press the roller.'; }, 11000);
});
