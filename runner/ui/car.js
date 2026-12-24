/* Simulated car for the instrument cluster and head-up display.
 *   CAR   throttle/brake or cruise target -> speed, gear, rpm, fuel, temperatures (kombi.js turns these into signals)
 *   NAV   sample route: the demo drive follows it, and its directions can go to nbt-aacp on the head unit (see app.js)
 *   KI    decoder of the head unit's cluster list (CStbKombiMiscFkts, MOST FBlock CA.00: C01 info, C02 content, C03 position) */
'use strict';

/* the sample route: type = Android's Maneuver TYPE_* number, m = length of the leg, v = its speed limit, turn = speed at its end (km/h),
 * lanes = shape + h (take) or o (other), as in tools/mods/navsim.py */
const NAV = (() => {
  const ROUTE = [
    { type: 7, road: 'Station Road', m: 350, lanes: '4h,1o', v: 50, turn: 25 },
    { type: 34, road: 'Ring Road', m: 500, angle: 90, v: 70, turn: 30 },
    { type: 4, road: 'North Road', m: 900, lanes: '1o,1h', v: 100, turn: 95 },
    { type: 8, road: 'Church Street', m: 2000, lanes: '1o,5h', v: 130, turn: 40 },
    { type: 39, road: 'Market Square', m: 600, v: 50, turn: 0 }];
  let i = 0, left = ROUTE[0].m, wait = 0, seq = 0;
  const step = () => ROUTE[i];
  function reset() { i = 0; left = ROUTE[0].m; wait = 0; }
  function move(m, dt) {                                    // called with every metre the car drives
    if (wait > 0) { wait -= dt; if (wait <= 0) reset(); return; }
    left -= m;
    if (left > (step().turn ? 0 : 4)) return;
    if (i + 1 < ROUTE.length) { i++; left += ROUTE[i].m; } else { left = 0; wait = 8; }     // arrived: a pause, then again from the start
  }
  const target = () => wait > 0 ? 0 : Math.min(step().v, Math.sqrt(step().turn ** 2 + 2 * 1.4 * Math.max(0, left - 2) * 12.96));   // demo drive: brake in time for the turn
  function dist() {                                         // the way Google Maps rounds it; unit 1 = m, 2 = km
    if (left >= 1000) return [(left / 1000).toFixed(1), 2];
    const r = left >= 300 ? 50 : 10; return [String(Math.floor(left / r) * r), 1];
  }
  function state() {                                        // aacp's nav.state file
    const s = step(), n = ROUTE[i + 1], [txt, unit] = dist();
    return [`seq=${++seq}`, 'status=1', `type=${s.type}`, `angle=${s.angle || 0}`, `has_angle=${s.angle === undefined ? 0 : 1}`, `dist_m=${Math.floor(left)}`,
      `dist_text=${txt}`, `unit=${unit}`, `road=${s.road}`, `type2=${n ? n.type : -1}`, `road2=${n ? n.road : ''}`, `lanes=${s.lanes || ''}`].join('\n');
  }
  return { step, reset, move, target, state, dist, get left() { return left; } };
})();

const CAR = (() => {
  const RATIO = [4.71, 3.14, 2.11, 1.67, 1.29, 1.0, 0.84, 0.67], FINAL = 2.81, CIRC = 2.05, IDLE = 720;
  const s = { on: true, speed: 0, rpm: IDLE, gear: 1, sel: 'D', throttle: 0, brake: 0, cruise: 0, auto: false, fuel: 0.62, oil: 60, odo: 123456, trip: 0,
              avg: 6.4, avgv: 48, limit: 0, mode: 'comfort', left: false, right: false, high: false, outside: 8, hudOn: true, t: 0, power: 0,
              stop: false, gain: 0, assist: 'off', dist: 3, ahead: 0, standby: false, lane: 0, brakeWarn: 0, nivi: '', niviPos: 2, niviNow: false, warn: '', belt: false, rear: '', pass: 0,
              door: 0, night: false, units: '', lang: '', bc: false };     // power: -1 full braking .. 1 full throttle
  let shiftT = 0, stand = 0;
  const limit = () => EQUIP.e.diesel ? 5400 : 7000, fwd = () => s.sel === 'D' || s.sel === 'S' || s.sel === 'M';
  function shift(d) { if (!fwd()) return; s.sel = 'M'; const g = s.gear + d; if (g >= 1 && g <= 8 && rpmAt(s.speed, g) < limit()) { s.gear = g; shiftT = 0.45; } }
  const rpmAt = (v, g) => v / 3.6 / CIRC * 60 * RATIO[g - 1] * FINAL;
  function step(dt) {
    s.t += dt;
    if (!s.on) { s.rpm += (0 - s.rpm) * Math.min(1, dt * 5); s.speed = Math.max(0, s.speed - 12 * dt); s.throttle = 0; return; }
    if (s.auto) { s.cruise = NAV.target(); s.limit = NAV.step().v; }
    let thr = s.throttle, brk = s.brake;
    if ((s.cruise > 0 || s.auto) && !thr && !brk) { const e = s.cruise - s.speed; thr = Math.max(0, Math.min(1, e * 0.12 + s.speed / 420)); brk = e < -2 ? Math.min(0.5, -e * 0.03) : 0; }
    if (fwd() && rpmAt(s.speed, s.gear) > limit() - 100) thr = 0;
    if (!fwd()) thr = s.sel === 'R' && s.speed < 25 ? thr * 0.4 : 0;
    { const p = thr - Math.min(1, brk * 2) - (!thr && !brk && s.speed > 5 ? 0.12 : 0); s.power += (p - s.power) * Math.min(1, dt * 6); }
    const v = s.speed / 3.6, drive = fwd() || s.sel === 'R', sporty = s.mode === 'sport' || s.mode === 'sport+' || s.sel === 'S';
    const acc = (drive ? thr * Math.min(4.6, 95 / Math.max(6, v)) : 0) - 0.12 - 0.00042 * v * v - brk * 8.5;
    s.speed = Math.max(0, Math.min(250, s.speed + acc * 3.6 * dt));
    if (s.sel === 'P') s.speed = Math.max(0, s.speed - 40 * dt);
    shiftT -= dt;
    if ((s.sel === 'D' || s.sel === 'S') && shiftT <= 0) {
      const up = 1700 + thr * 2500 + (sporty ? 700 : 0), down = 1050 + thr * 900 + (sporty ? 400 : 0);
      if (s.gear < 8 && rpmAt(s.speed, s.gear) > up) { s.gear++; shiftT = 0.45; }
      else if (s.gear > 1 && rpmAt(s.speed, s.gear) < down && rpmAt(s.speed, s.gear - 1) < up - 150) { s.gear--; shiftT = 0.3; }
    }
    if (!fwd()) s.gear = 1;
    // start/stop: the engine stops while the car is held at a standstill with the brake (or by the demo drive at its end), not in Sport
    stand = EQUIP.e.msa && fwd() && !sporty && s.speed < 0.3 && !thr && (s.brake || s.auto && NAV.target() < 1) ? stand + dt : 0; s.stop = stand > 1.2;
    const target = s.stop ? 0 : Math.max(IDLE + (fwd() ? thr * 500 : s.throttle * 3200), drive ? rpmAt(s.speed, s.gear) : 0);
    s.rpm += (Math.min(limit(), target) - s.rpm) * Math.min(1, dt * 9);
    s.oil += ((92 + thr * 14) - s.oil) * dt * 0.02;
    const km = s.speed / 3600 * dt; s.odo += km; s.trip += km; if (s.mode === 'eco') s.gain += km * 0.08; if (s.sel !== 'R') NAV.move(km * 1000, dt);
    s.fuel = Math.max(0, s.fuel - km * s.avg / 100 / 70);
    if (s.speed > 1) s.avgv += (s.speed - s.avgv) * dt * 0.01;
    if (s.speed > 5) s.avg += ((3.2 + thr * 14) - s.avg) * dt * 0.01;
  }
  const range = () => Math.round(s.fuel * 70 / Math.max(3, s.avg) * 100 / 10) * 10;
  return { s, step, range, shift, limit };
})();

/* ---- equipment: what the car has.  kombi.js makes the cluster's coding data from it, and the cluster takes it while it runs ---- */
const EQUIP = (() => {
  const LIST = [                                            // key, name, fitted at first
    ['cruise', 'Cruise control', 1], ['acc', 'Active cruise control (distance bars)', 1], ['sld', 'Speed limiter', 1], ['hdc', 'Hill descent control', 1], ['lane', 'Lane and traffic assist', 1],
    ['ibrake', 'Collision warning', 1], ['nivi', 'Night vision', 1], ['sign', 'Road signs (speed limit, no overtaking)', 1], ['msa', 'Start/stop', 1], ['eco', 'Eco Pro foresight and gained range', 1],
    ['shift', 'Shift lights (Sport)', 1], ['power', 'Power gauge (Sport)', 1], ['zoom', 'Number zoom', 1], ['rear3', 'Rear seat belts: three seats (off = two)', 1], ['digi', 'Digital speed', 1], ['hud', 'Head-up display', 1]];
  const BODY = [['5', '5 Series Touring'], ['4', '5 Series saloon'], ['2', '5 Series Gran Turismo'], ['6', '6 Series coupé'], ['7', '6 Series convertible'], ['1', '6 Series Gran Coupé'], ['3', '7 Series'], ['9', 'X5'], ['a', 'X6']];
  const LOGO = [['0', 'BMW'], ['1', 'M550d'], ['2', 'M50d'], ['8', 'X5 M50d'], ['9', 'X6 M50d']];              // welcome picture, and the badge in the rev counter
  const MODES = [['5', 'Sport+, Sport, Comfort, Comfort+, Eco Pro'], ['3', 'Sport+, Sport, Comfort, Eco Pro'], ['4', 'Sport, Comfort, Eco Pro'], ['2', 'Sport+, Sport, Comfort, Comfort+'], ['1', 'Sport+, Sport, Comfort'], ['0', 'no list']];
  const e = { body: '5', diesel: false, logo: '0', modes: '5' }; for (const [k, , d] of LIST) e[k] = !!d;
  try { Object.assign(e, JSON.parse(localStorage.getItem('nbtemu.equip') || '{}')); } catch { }
  const save = () => { try { localStorage.setItem('nbtemu.equip', JSON.stringify(e)); } catch { } };
  return { LIST, BODY, LOGO, MODES, e, save };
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
