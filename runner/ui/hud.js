/* Virtual cluster/HUD: decodes MOST HUD_Terminal (FBlock 0x82) telegrams and draws them.
 * Telegrams arrive from NbtHost.cs as {"t":"hud","tx":0|1,"b64":...}: the raw SIPC telegram (0x1c header + data),
 * tx=0 = sent by a head-unit process (nav, or a mod) to the cluster/HUD, tx=1 = our reply (emu-jacinto).
 * Parameter layouts come from the nav's own HUD_Terminal proxy declarations (NavNBTHighController, per function
 * CHBParaNumber<u16/u8/s16/s32/s8>, CHBParaBool, CHBParaString, CHBParaStream members, see NOTES 2026-12-19).
 * The TYPES are from the firmware; the MEANING of some fields (marked ?) is a guess until real traffic confirms it. */
const HUD = (() => {
  const T = { t: ['u16', 2], h: ['u8', 1], s: ['s16', 2], i: ['s32', 4], a: ['s8', 1], b: ['bool', 1], S: ['str'], X: ['stream'] };
  // function: [name, request params "type:name", result params]
  const F = {
    0x200: ['CreateInstance', ['t:parent?', 'h:type?', 'h:arg?', 'S:name'], ['t:instance']],
    0x201: ['GetInstanceId', ['S:name'], ['t:instance']],
    0x203: ['ReleaseInstance', ['t:instance'], []],
    0x204: ['SetVisibility', ['t:instance', 'b:visible'], []],
    0x205: ['IsVisible', ['t:instance'], ['b:visible']],
    0x20E: ['SwitchVisibility', ['t:hide?', 't:show?'], []],
    0x210: ['TextareaSetText', ['t:instance', 'S:text'], ['h:result']],
    0x211: ['KOMBITextareaSetFormat', ['t:instance', 'h:font?', 'h:halign?', 'h:valign?', 'h:style?', 'h:color?'], []],
    0x215: ['ImageSetRotation', ['t:instance', 's:cx', 's:cy', 's:angle', 't:arg?'], []],
    0x218: ['ImageSetLineColor', ['t:instance', 'h:color'], []],
    0x219: ['ImageSetLineWidth', ['t:instance', 'h:width'], []],
    0x21B: ['ImageSetFillColor', ['t:instance', 'h:color'], []],
    0x21C: ['ImageSetFillMode', ['t:instance', 'h:mode'], []],
    0x21D: ['ImageAddPolygon', ['t:instance', 'h:type', 'h:index', 'X:points'], []],
    0x21E: ['ImageAddCircle', ['t:instance', 'h:index?', 's:x', 's:y', 't:radius', 'i:start?', 'i:end?'], []],
    0x21F: ['ImageRemoveItem', ['t:instance', 't:item?', 't:arg?'], []],
    0x220: ['ImageRemoveAllItems', ['t:instance'], []],
    0x226: ['PotentiometerSetType', ['t:instance', 'h:align', 'b:visible'], []],
    0x227: ['PotentiometerSetValue', ['t:instance', 'i:value', 'a:exp'], []],
    0x229: ['PotentiometerSetRange', ['t:instance', 'h:unit', 'i:min', 'a:minExp', 'i:max', 'a:maxExp', 'i:incr', 'a:incrExp'], []],
    0x22B: ['FrameAddItem', ['t:frame', 't:item', 'h:arg?', 't:arg2?'], []],
    0x300: ['TerminalInterface', ['X:data'], []],
    0xC03: ['ImageSetTextareaFormat', ['t:instance', 'h:a?', 'h:b?', 'h:c?', 'h:d?', 't:e?', 'h:f?'], []],
    0xC04: ['ImageGetSize', ['t:instance'], ['t:width', 't:height']],
    0xC05: ['ImageAddBitmap', ['t:instance', 't:bitmapId', 't:arg?', 'h:fileType', 'h:segment', 'h:segments', 'h:arg2?', 'X:data'], []],
    0xC07: ['AnimationSetGuidingStep', ['t:instance', 't:step?', 'h:arg?'], []],
    0xC09: ['ImageAddCircleDiameter', ['t:instance', 'h:index?', 's:x', 's:y', 't:diameter', 'i:start?', 'i:end?'], []],
  };
  const OPS = { 0: 'Set', 1: 'Get', 2: 'Start', 3: 'Inc', 4: 'Dec', 6: 'StartResultAck', 0xC: 'Status/Result', 0xD: 'ResultAck', 0xF: 'Error', 0xB: 'Processing' };
  // guessed colour table for the 12 colour codes (0..11) until real traffic shows what the nav uses
  const COLORS = ['#000000', '#ffffff', '#f0a020', '#e03030', '#30c050', '#3080ff', '#909090', '#ffd040', '#40e0e0', '#c060ff', '#606060', '#ff8080'];

  function rd(d, o, ty) {
    switch (ty) {
      case 't': return [d[o] << 8 | d[o + 1], o + 2];
      case 'h': case 'b': return [d[o], o + 1];
      case 'a': return [(d[o] << 24) >> 24, o + 1];
      case 's': return [((d[o] << 8 | d[o + 1]) << 16) >> 16, o + 2];
      case 'i': return [(d[o] << 24 | d[o + 1] << 16 | d[o + 2] << 8 | d[o + 3]), o + 4];
      case 'S': {   // MOST string: encoding byte, characters, 0 terminator (UTF-16BE for encoding 0x00)
        const enc = d[o]; let p = o + 1, s = '';
        if (enc === 0x00) { while (p + 1 < d.length && (d[p] || d[p + 1])) { s += String.fromCharCode(d[p] << 8 | d[p + 1]); p += 2; } p += 2; }
        else { const st = p; while (p < d.length && d[p]) p++; s = new TextDecoder(enc === 0x01 ? 'iso-8859-15' : 'utf-8').decode(d.subarray(st, p)); p++; }
        return [s, Math.min(p, d.length)];
      }
      case 'X': return [d.subarray(o), d.length];
    }
  }
  function decode(spec, d, o) {
    const out = {}; let ok = true;
    for (const p of spec) {
      const [ty, name] = p.split(':');
      if (o >= d.length && ty !== 'X') { ok = false; break; }
      const [v, n] = rd(d, o, ty); out[name] = v; o = n;
    }
    return { v: out, ok, rest: d.length - o };
  }
  // polygon points: s16 x,y pairs; an optional u16 count/length prefix is detected and skipped
  function points(x) {
    let o = 0;
    if (x.length >= 2 && ((x[0] << 8 | x[1]) * 4 === x.length - 2 || (x[0] << 8 | x[1]) === x.length - 2)) o = 2;
    const pts = [];
    for (; o + 3 < x.length; o += 4) pts.push([((x[o] << 8 | x[o + 1]) << 16) >> 16, ((x[o + 2] << 8 | x[o + 3]) << 16) >> 16]);
    return pts;
  }

  /* ---- model ---- */
  let inst = new Map(), byName = new Map(), log = [], canvas = null, logEl = null, dirty = false, nCalls = 0;
  function I(id) { let e = inst.get(id); if (!e) inst.set(id, e = { id, name: '', type: null, parent: null, visible: true, items: [], line: 1, fill: 1, fillMode: 0, width: 2, text: '', pot: null, rot: null }); return e; }
  function reset() { inst = new Map(); byName = new Map(); log = []; nCalls = 0; pending.clear(); if (typeof KI !== 'undefined') KI.reset(); dirty = true; render(); }

  function apply(fkt, v, res) {
    switch (fkt) {
      case 0x200: if (res && res.instance !== undefined) { const e = I(res.instance); e.name = v.name; e.type = v['type?']; e.parent = v['parent?']; byName.set(v.name, e.id); } break;
      case 0x201: if (res && res.instance !== undefined) { const e = I(res.instance); e.name = v.name; byName.set(v.name, e.id); } break;
      case 0x203: inst.delete(v.instance); break;
      case 0x204: I(v.instance).visible = !!v.visible; break;
      case 0x20E: if (inst.has(v['hide?'])) I(v['hide?']).visible = false; I(v['show?']).visible = true; break;
      case 0x210: I(v.instance).text = v.text; break;
      case 0x215: I(v.instance).rot = { cx: v.cx, cy: v.cy, a: v.angle }; break;
      case 0x218: I(v.instance).line = v.color; break;
      case 0x219: I(v.instance).width = v.width; break;
      case 0x21B: I(v.instance).fill = v.color; break;
      case 0x21C: I(v.instance).fillMode = v.mode; break;
      case 0x21D: { const e = I(v.instance); e.items = e.items.filter(it => it.index !== v.index); e.items.push({ k: 'poly', index: v.index, type: v.type, pts: points(v.points), line: e.line, fill: e.fill, fillMode: e.fillMode, width: e.width }); break; }
      case 0x21E: case 0xC09: { const e = I(v.instance); const r = fkt === 0xC09 ? v.diameter / 2 : v.radius;
        e.items.push({ k: 'circle', index: v['index?'], x: v.x, y: v.y, r, line: e.line, fill: e.fill, fillMode: e.fillMode, width: e.width }); break; }
      case 0x21F: { const e = I(v.instance); e.items = e.items.filter(it => it.index !== v['item?']); break; }
      case 0x220: I(v.instance).items = []; break;
      case 0x226: { const e = I(v.instance); e.pot = Object.assign(e.pot || {}, { align: v.align, visible: !!v.visible }); break; }
      case 0x227: { const e = I(v.instance); e.pot = Object.assign(e.pot || {}, { value: v.value * Math.pow(10, v.exp) }); break; }
      case 0x229: { const e = I(v.instance); e.pot = Object.assign(e.pot || {}, { min: v.min * Math.pow(10, v.minExp), max: v.max * Math.pow(10, v.maxExp) }); break; }
    }
    dirty = true;
  }

  /* pending requests (by sender handle) so the result can complete them (CreateInstance gets its id in the result) */
  const pending = new Map();
  function feed(b, tx) {
    if (b.length < 0x1c) return;
    const src = b[0xe] | b[0xf] << 8, tgt = b[0xc] | b[0xd] << 8, fb = b[0x10], fi = b[0x11], fkt = b[0x12] | b[0x13] << 8, op = b[0x14];
    const d = b.subarray(0x1c), f = F[fkt];
    if (fb === 0xCA && !tx && typeof KI !== 'undefined') KI.feed(fkt, op, d);
    let text = `${tx ? '<-' : '->'} ${hex(src, 4)}->${hex(tgt, 4)} ${hex(fb, 2)}.${hex(fi, 2)}.${hex(fkt, 3)} ${f && fb === 0x82 ? f[0] : '?'} ${OPS[op] || 'op ' + op}`;
    if (fb === 0x82 && f) {
      const ack = op === 6 || op === 0xD, sh = ack && d.length >= 2 ? d[0] << 8 | d[1] : null, o = ack ? 2 : 0;
      if (!tx && (op === 2 || op === 6 || op === 0)) {
        const r = decode(f[1], d, o); text += ' ' + fmt(r.v) + (r.ok ? '' : ' (short)') + (r.rest > 0 && !f[1].some(p => p[0] === 'X') ? ` (+${r.rest} bytes)` : '');
        if (f[2].length && sh !== null) pending.set(fkt + ':' + sh, r.v); else apply(fkt, r.v, null);
        if (!f[2].length && sh === null) {}
      } else if (tx && (op === 0xC || op === 0xD)) {
        const r = decode(f[2], d, o); text += ' ' + fmt(r.v);
        const key = fkt + ':' + sh, req = pending.get(key);
        if (req) { pending.delete(key); apply(fkt, req, r.v); }
      } else if (d.length) text += ' ' + Array.from(d.subarray(0, 32), x => hex(x, 2)).join(' ') + (d.length > 32 ? ' …' : '');
    } else if (d.length) text += ' ' + Array.from(d.subarray(0, 32), x => hex(x, 2)).join(' ') + (d.length > 32 ? ' …' : '');
    nCalls++; log.push(text); if (log.length > 400) log.splice(0, log.length - 400);
    dirty = true; schedule();
  }
  function hex(v, n) { return v.toString(16).toUpperCase().padStart(n, '0'); }
  function fmt(v) {
    return Object.entries(v).map(([k, x]) => k + '=' + (x instanceof Uint8Array ? (k === 'points' ? JSON.stringify(points(x)) : x.length + ' bytes') : typeof x === 'string' ? JSON.stringify(x) : x)).join(' ');
  }

  /* ---- drawing ---- */
  let raf = 0;
  function schedule() { if (!raf) raf = requestAnimationFrame(() => { raf = 0; render(); }); }
  /* draws all visible instances in a W x H coordinate space (the size ImageGetSize reports: 400 x 240) */
  function scene(c, W, H) {
    for (const e of inst.values()) {
      if (!e.visible) continue;
      c.save();
      if (e.rot) { c.translate(e.rot.cx, e.rot.cy); c.rotate(-e.rot.a * Math.PI / 180); c.translate(-e.rot.cx, -e.rot.cy); }
      for (const it of e.items) {
        c.beginPath();
        if (it.k === 'poly') { it.pts.forEach(([x, y], i) => i ? c.lineTo(x, y) : c.moveTo(x, y)); if (it.type !== 0) c.closePath(); }
        else c.arc(it.x, it.y, Math.max(0, it.r), 0, 2 * Math.PI);
        if (it.fillMode) { c.fillStyle = COLORS[it.fill % 12]; c.fill(); }
        c.strokeStyle = COLORS[it.line % 12]; c.lineWidth = Math.max(1, it.width); c.lineJoin = 'round'; c.stroke();
      }
      c.restore();
      if (e.text) { c.fillStyle = '#e8eef5'; c.font = '600 20px system-ui, sans-serif'; c.fillText(e.text, 10, 24 + 26 * (e.id % 8)); }
      if (e.pot && e.pot.visible !== false && e.pot.max !== undefined && e.pot.value !== undefined) {
        const f = Math.max(0, Math.min(1, (e.pot.value - e.pot.min) / ((e.pot.max - e.pot.min) || 1)));
        c.fillStyle = '#26303c'; c.fillRect(W - 24, 20, 10, H - 40); c.fillStyle = '#f0a020'; c.fillRect(W - 24, 20 + (H - 40) * (1 - f), 10, (H - 40) * f);
      }
    }
  }
  function draw(c, x, y, w, h) { const k = Math.min(w / 400, h / 240); c.save(); c.translate(x + (w - 400 * k) / 2, y + (h - 240 * k) / 2); c.scale(k, k); c.beginPath(); c.rect(0, 0, 400, 240); c.clip(); c.textAlign = 'left'; c.textBaseline = 'alphabetic'; scene(c, 400, 240); c.restore(); }
  const hasDrawing = () => { for (const e of inst.values()) if (e.visible && (e.items.length || e.text || e.pot)) return true; return false; };
  function render() {
    if (!canvas || !dirty) return; dirty = false;
    const c = canvas.getContext('2d'), W = canvas.width, H = canvas.height;
    c.setTransform(1, 0, 0, 1, 0, 0); c.fillStyle = '#05070a'; c.fillRect(0, 0, W, H);
    c.strokeStyle = '#1b2430'; c.lineWidth = 1; c.strokeRect(0.5, 0.5, W - 1, H - 1);
    scene(c, W, H);
    if (!inst.size) { c.fillStyle = '#5b6878'; c.font = '14px system-ui, sans-serif'; c.textAlign = 'center';
      c.fillText('no HUD_Terminal drawing yet', W / 2, H / 2 - 8);
      c.fillText('(nav guidance or a mod drawing on FBlock 0x82)', W / 2, H / 2 + 14); c.textAlign = 'left'; }
    if (logEl) { logEl.textContent = log.slice(-200).join('\n'); logEl.scrollTop = logEl.scrollHeight; }
    const n = document.getElementById('hudCount'); if (n) n.textContent = `${nCalls} telegrams · ${inst.size} instances`;
  }
  function attach(cv, lg) { canvas = cv; logEl = lg; dirty = true; render(); }
  function feedB64(s, tx) { const r = atob(s), b = new Uint8Array(r.length); for (let i = 0; i < r.length; i++) b[i] = r.charCodeAt(i); feed(b, tx); }
  return { feed, feedB64, reset, attach, render, draw, hasDrawing, state: () => ({ inst, log }) };
})();
