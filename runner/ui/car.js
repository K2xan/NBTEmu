/* Simulated car for the instrument cluster and head-up display.
 *   CAR   throttle/brake or cruise target -> speed, gear, rpm, fuel, temperatures (kombi.js turns these into signals)
 *   KI    decoder of the head unit's cluster list (CStbKombiMiscFkts, MOST FBlock CA.00: C01 info, C02 content, C03 position) */
'use strict';

const CAR = (() => {
  const RATIO = [4.71, 3.14, 2.11, 1.67, 1.29, 1.0, 0.84, 0.67], FINAL = 2.81, CIRC = 2.05, IDLE = 720;
  const s = { on: true, speed: 0, rpm: IDLE, gear: 1, sel: 'D', throttle: 0, brake: 0, cruise: 0, auto: false, fuel: 0.62, oil: 60, odo: 123456, trip: 0,
              avg: 6.4, limit: 0, mode: 'comfort', left: false, right: false, high: false, outside: 8, hudOn: true, t: 0, power: 0 };   // power: -1 full braking .. 1 full throttle
  let autoT = 0, shiftT = 0;
  // demo drive: [seconds, target speed, speed limit]
  const ROUTE = [[6, 0, 50], [16, 50, 50], [10, 30, 30], [14, 70, 70], [20, 100, 100], [24, 130, 130], [12, 80, 80], [12, 50, 50], [10, 0, 50]];
  const rpmAt = (v, g) => v / 3.6 / CIRC * 60 * RATIO[g - 1] * FINAL;
  function step(dt) {
    s.t += dt;
    if (!s.on) { s.rpm += (0 - s.rpm) * Math.min(1, dt * 5); s.speed = Math.max(0, s.speed - 12 * dt); s.throttle = 0; return; }
    if (s.auto) {
      autoT += dt; let t = autoT % ROUTE.reduce((a, r) => a + r[0], 0);
      for (const r of ROUTE) { if (t < r[0]) { s.cruise = r[1]; s.limit = r[2]; break; } t -= r[0]; }
    }
    let thr = s.throttle, brk = s.brake;
    if ((s.cruise > 0 || s.auto) && !thr && !brk) { const e = s.cruise - s.speed; thr = Math.max(0, Math.min(1, e * 0.12 + s.speed / 420)); brk = e < -2 ? Math.min(0.5, -e * 0.03) : 0; }
    if (s.sel !== 'D') thr = s.sel === 'R' && s.speed < 25 ? thr * 0.4 : 0;
    { const p = thr - Math.min(1, brk * 2) - (!thr && !brk && s.speed > 5 ? 0.12 : 0); s.power += (p - s.power) * Math.min(1, dt * 6); }
    const v = s.speed / 3.6, drive = s.sel === 'D' || s.sel === 'R';
    const acc = (drive ? thr * Math.min(4.6, 95 / Math.max(6, v)) : 0) - 0.12 - 0.00042 * v * v - brk * 8.5;
    s.speed = Math.max(0, Math.min(250, s.speed + acc * 3.6 * dt));
    if (s.sel === 'P') s.speed = Math.max(0, s.speed - 40 * dt);
    shiftT -= dt;
    if (s.sel === 'D' && shiftT <= 0) {
      const up = 1700 + thr * 2500 + (s.mode === 'sport' ? 700 : 0), down = 1050 + thr * 900 + (s.mode === 'sport' ? 400 : 0);
      if (s.gear < 8 && rpmAt(s.speed, s.gear) > up) { s.gear++; shiftT = 0.45; }
      else if (s.gear > 1 && rpmAt(s.speed, s.gear) < down && rpmAt(s.speed, s.gear - 1) < up - 150) { s.gear--; shiftT = 0.3; }
    }
    if (s.sel !== 'D') s.gear = 1;
    const target = Math.max(IDLE + (s.sel === 'D' ? thr * 500 : s.throttle * 3200), drive ? rpmAt(s.speed, s.gear) : 0);
    s.rpm += (Math.min(5400, target) - s.rpm) * Math.min(1, dt * 9);
    s.oil += ((92 + thr * 14) - s.oil) * dt * 0.02;
    const km = s.speed / 3600 * dt; s.odo += km; s.trip += km;
    s.fuel = Math.max(0, s.fuel - km * s.avg / 100 / 70);
    if (s.speed > 5) s.avg += ((3.2 + thr * 14) - s.avg) * dt * 0.01;
  }
  const range = () => Math.round(s.fuel * 70 / Math.max(3, s.avg) * 100 / 10) * 10;
  return { s, step, range };
})();

/* ---- the head unit's cluster list ---- */
const KI = (() => {
  const l = { open: false, info: null, pos: null, rows: [], seen: 0 };
  function str(d, o) {                                     // MOST string: coding byte, text, terminator
    const code = d[o++]; let s = '';
    if (code === 0) { while (o + 1 < d.length && (d[o] || d[o + 1])) { s += String.fromCharCode(d[o] << 8 | d[o + 1]); o += 2; } return [s, o + 2]; }
    const a = o; while (o < d.length && d[o]) o++;
    const b = d.subarray(a, o);
    try { s = new TextDecoder(code === 1 ? 'iso-8859-15' : 'utf-8', { fatal: true }).decode(b); } catch { s = new TextDecoder('iso-8859-15').decode(b); }
    return [s, o + 1];
  }
  /* C02 status: u16 tag, u8 column (0 = whole rows), then rows { u16 tag, u8 active, u8 a, u8 b, u8 c, string text, u8 d }
   * (row writer 0x82aa66c in HmiMain3D; the array writer 0x82aa950 sends every row when tag = 0) */
  function content(d) {
    const tag = d[0] << 8 | d[1], col = d[2]; if (d.length < 3 || col !== 0) return null;
    const rows = []; let o = 3;
    while (o + 6 < d.length) { const t = d[o] << 8 | d[o + 1]; const [text, n] = str(d, o + 6); rows.push({ tag: t, active: d[o + 2], a: d[o + 3], b: d[o + 4], c: d[o + 5], text, d: d[n] }); o = n + 1; }
    return { tag, rows };
  }
  function feed(fkt, op, d) {
    if (op !== 0xC) return; l.seen++;
    if (fkt === 0xC01) { l.info = Array.from(d); l.open = d[1] === 1; }
    else if (fkt === 0xC03 && d.length >= 7) l.pos = { count: d[0], first: d[1] << 8 | d[2], second: d[3] << 8 | d[4], third: d[5] << 8 | d[6] };
    else if (fkt === 0xC02) {
      const c = content(d); if (!c) return;
      if (c.tag === 0) l.rows = c.rows; else for (const r of c.rows) { const i = l.rows.findIndex(x => x.tag === r.tag); if (i >= 0) l.rows[i] = r; else l.rows.push(r); }
    }
  }
  function reset() { l.open = false; l.info = l.pos = null; l.rows = []; }
  return { l, feed, content, reset };
})();
