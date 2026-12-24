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
    { type: 34, road: 'Ring Road', m: 500, angle: 90, exitno: 1, exits: '180,270', v: 70, turn: 30 },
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
  function dist(m = left) {                                 // the way Google Maps rounds it; unit 1 = m, 2 = km
    if (m >= 1000) return [(m / 1000).toFixed(1), 2];
    const r = m >= 300 ? 50 : 10; return [String(Math.floor(m / r) * r), 1];
  }
  function rest() {                                         // to the destination: metres, seconds
    let m = left, t = left / step().v; for (const s of ROUTE.slice(i + 1)) { m += s.m; t += s.m / s.v; } return [m, Math.round(t * 3.6)];
  }
  /* aacp's nav.state file. A roundabout has the number of the exit and the angles of its other roads (90 = right, 180 = straight on, 270 = left; a phone sends them over
     CarPlay only). The arrival is what a phone sends over Android Auto; the cluster program of aacp 2026.12.24.150 does not read it */
  function state() {
    const s = step(), n = ROUTE[i + 1], [txt, unit] = dist(), [m, sec] = rest(), [dt, du] = dist(m), eta = new Date(Date.now() + sec * 1000), p2 = v => String(v).padStart(2, '0');
    return [`seq=${++seq}`, 'status=1', `type=${s.type}`, `angle=${s.angle || 0}`, `has_angle=${s.angle === undefined ? 0 : 1}`, `dist_m=${Math.floor(left)}`,
      `dist_text=${txt}`, `unit=${unit}`, `road=${s.road}`, `type2=${n ? n.type : -1}`, `road2=${n ? n.road : ''}`, `lanes=${s.lanes || ''}`,
      `exits=${s.exits || ''}`, `exitno=${s.exitno || 0}`, `eta_text=${p2(eta.getHours())}:${p2(eta.getMinutes())}`, `eta_sec=${sec}`, `dest_dist=${dt}`, `dest_unit=${du}`].join('\n');
  }
  return { step, reset, move, target, state, dist, get left() { return left; } };
})();

const CAR = (() => {
  const RATIO = [4.71, 3.14, 2.11, 1.67, 1.29, 1.0, 0.84, 0.67], IDLE = 720;          // 8-speed automatic; the rest comes from the chosen car (EQUIP.car)
  const s = { on: true, speed: 0, rpm: IDLE, gear: 1, sel: 'D', throttle: 0, brake: 0, cruise: 0, auto: false, fuel: 0.62, oil: 60, odo: 123456, trip: 0,
              avg: 6.4, avgv: 48, limit: 0, mode: 'comfort', left: false, right: false, high: false, outside: 8, hudOn: true, t: 0, power: 0,
              stop: false, gain: 0, assist: 'off', dist: 3, ahead: 0, standby: false, lane: 0, brakeWarn: 0, nivi: '', niviPos: 2, niviNow: false, warn: '', belt: false, rear: '', pass: 0,
              door: 0, night: false, units: '', lang: '', bc: false };     // power: -1 full braking .. 1 full throttle
  let shiftT = 0, stand = 0;
  const car = () => EQUIP.car(), limit = () => car().red, fwd = () => s.sel === 'D' || s.sel === 'S' || s.sel === 'M';
  function shift(d) { if (!fwd()) return; s.sel = 'M'; const g = s.gear + d; if (g >= 1 && g <= 8 && rpmAt(s.speed, g) < limit()) { s.gear = g; shiftT = 0.45; } }
  const rpmAt = (v, g) => v / 3.6 / car().circ * 60 * RATIO[g - 1] * car().final;
  const drag = v => 0.12 + 0.00022 * v * v, pull = v => Math.min(6.5, 0.85 * car().kw / car().mass / Math.max(6, v));       // m/s2, v in m/s
  function step(dt) {
    s.t += dt;
    if (!s.on) { s.rpm += (0 - s.rpm) * Math.min(1, dt * 5); s.speed = Math.max(0, s.speed - 12 * dt); s.throttle = 0; return; }
    if (s.auto) { s.cruise = NAV.target(); s.limit = NAV.step().v; }
    let thr = s.throttle, brk = s.brake;
    if ((s.cruise > 0 || s.auto) && !thr && !brk) { const e = s.cruise - s.speed; thr = Math.max(0, Math.min(1, e * 0.12 + (s.speed > 1 ? drag(s.speed / 3.6) / pull(s.speed / 3.6) : 0))); brk = e < -2 ? Math.min(0.5, -e * 0.03) : 0; }
    if (fwd() && rpmAt(s.speed, s.gear) > limit() - 100) thr = 0;
    if (!fwd()) thr = s.sel === 'R' && s.speed < 25 ? thr * 0.4 : 0;
    { const p = thr - Math.min(1, brk * 2) - (!thr && !brk && s.speed > 5 ? 0.12 : 0); s.power += (p - s.power) * Math.min(1, dt * 6); }
    const v = s.speed / 3.6, drive = fwd() || s.sel === 'R', sporty = s.mode === 'sport' || s.mode === 'sport+' || s.sel === 'S';
    const acc = (drive ? thr * pull(v) : 0) - drag(v) - brk * 8.5;
    s.speed = Math.max(0, Math.min(250, s.speed + acc * 3.6 * dt));
    if (s.sel === 'P') s.speed = Math.max(0, s.speed - 40 * dt);
    shiftT -= dt;
    if ((s.sel === 'D' || s.sel === 'S') && shiftT <= 0) {
      const dsl = car().diesel, push = s.throttle ? thr : thr * 0.55, low = (dsl ? 1500 : 1700) + (sporty ? 600 : 0);            // full throttle: up to just before the red
      const up = low + push * ((dsl ? 4800 : 6700) - low), down = (dsl ? 1000 : 1050) + push * (dsl ? 700 : 1300) + (sporty ? 400 : 0);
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
    if (s.speed > 5) s.avg += ((3.2 + thr * 14) * car().thirst - s.avg) * dt * 0.01;
  }
  const range = () => Math.round(s.fuel * 70 / Math.max(3, s.avg) * 100 / 10) * 10;
  return { s, step, range, shift, limit };
})();

/* ---- equipment: what the car has.  kombi.js makes the cluster's coding data from it, and the cluster takes it while it runs ---- */
const EQUIP = (() => {
  const LIST = [                                            // key, name, fitted at first, group
    ['cruise', 'Cruise control', 1, 'Driver assistance'], ['acc', 'Active cruise control (distance bars)', 1, 'Driver assistance'], ['sld', 'Speed limiter', 1, 'Driver assistance'], ['hdc', 'Hill descent control', 1, 'Driver assistance'], ['lane', 'Lane and traffic assist', 1, 'Driver assistance'],
    ['ibrake', 'Collision warning', 1, 'Driver assistance'], ['nivi', 'Night vision', 1, 'Driver assistance'], ['sign', 'Road signs (speed limit, no overtaking)', 1, 'Driver assistance'], ['msa', 'Start/stop', 1, 'Engine and driving modes'], ['eco', 'Eco Pro foresight and gained range', 1, 'Engine and driving modes'],
    ['shift', 'Shift lights (Sport)', 1, 'Engine and driving modes'], ['power', 'Power gauge (Sport)', 1, 'Engine and driving modes'], ['zoom', 'Number zoom', 1, 'Displays and seats'], ['rear3', 'Third rear seat', 1, 'Displays and seats'], ['digi', 'Digital speed', 1, 'Displays and seats'], ['hud', 'Head-up display', 1, 'Displays and seats'], ['hudNight', 'Head-up display: orange at night', 1, 'Displays and seats']];
  /* the cars that came with a 6WB and their engines (kW).  Code of the car picture in the cluster, name, weight in t, diesels, petrols.  Weight, final
   * drive and wheels are rounded and only for the feel of driving; what the cluster shows (dial, red, badge) is BMW's own */
  const BODY = [
    ['5', '5 Series Touring (F11)', 1.82, '518d 110, 520d 140, 525d 160, 530d 190, 535d 230, M550d 280', '520i 135, 528i 180, 535i 225, 550i 330'],
    ['4', '5 Series saloon (F10)', 1.70, '518d 110, 520d 140, 525d 160, 530d 190, 535d 230, M550d 280', '520i 135, 528i 180, 535i 225, 550i 330'],
    ['2', '5 Series Gran Turismo (F07)', 1.98, '520d 135, 530d 190, 535d 230', '535i 225, 550i 330'],
    ['6', '6 Series coupé (F13)', 1.75, '640d 230', '640i 235, 650i 330'],
    ['7', '6 Series convertible (F12)', 1.87, '640d 230', '640i 235, 650i 330'],
    ['1', '6 Series Gran Coupé (F06)', 1.80, '640d 230', '640i 235, 650i 330'],
    ['3', '7 Series (F01)', 1.88, '730d 190, 740d 230, 750d 280', '730i 190, 740i 235, 750i 330, 760i 400'],
    ['9', 'X5 (F15)', 2.08, '25d 170, 30d 190, 40d 230, M50d 280', '35i 225, 50i 330'],
    ['a', 'X6 (F16)', 2.08, '30d 190, 40d 230, M50d 280', '35i 225, 50i 330']].map(([id, name, t, d, p]) => ({ id, name, t, x: id === '9' || id === 'a',
      engines: [[d, true], [p, false]].flatMap(([l, diesel]) => l.split(', ').map(x => x.split(' ')).map(([n, kw]) => ({ name: n, kw: +kw, diesel }))) }));
  /* side views of the tiles (own drawings, front on the left): the line from the front bumper over the roof to the rear one */
  const SIDE = { 5: 'v-6q0-2 3-3l20-3 11-7q2-1.5 6-1.5h30q6 0 9 3l6 7q3 1 3 3.5v7', 4: 'v-6q0-2 3-3l20-3 11-7q2-1.5 6-1.5h15q5 0 9 3l9 5.5 11 1q4 .5 4 3v8', 2: 'v-6.5q0-2 3-3l20-3 11-7q2-2 6-2h14q10 0 19 6l11 3.5q4 1 4 4v8',
    6: 'v-6q0-2 3-3l23-3 12-6.5q2-1.5 6-1.5h8q10 0 20 6.5l12 1.5q4 1 4 4v8', 7: 'v-6q0-2 3-3l22-3 9-6 2 .8-5 5.7h15v-3h3v3h7v-3h3v3h12l12 .5q5 .5 5 3.5v7.5', 1: 'v-6q0-2 3-3l21-3 12-6.8q2-1.2 6-1.2h14q9 0 17 5.500l11 2.5q4 1 4 4v8',
    3: 'v-6.5q0-2 3-3l19-2.5 10-7q2-1.5 6-1.5h18q5 0 9 3l9 5.5 10 1q4 .5 4 3v8', 9: 'v-9q0-2 3-3l19-3 9-7q2-1.5 6-1.5h33q5 0 8 3.5l6 7q4 1 4 4v9', a: 'v-9q0-2 3-3l19-3 9-7q2-1.5 6-1.5h15q11 0 21 6l11 3.5q4 1 4 4v10' };
  const LOGO = [['', 'of the car'], ['0', 'BMW'], ['1', 'M550d'], ['2', 'M50d'], ['8', 'X5 M50d'], ['9', 'X6 M50d']];              // welcome picture, and the badge in the rev counter
  const MODES = [['5', 'Sport+, Sport, Comfort, Comfort+, Eco Pro'], ['3', 'Sport+, Sport, Comfort, Eco Pro'], ['4', 'Sport, Comfort, Eco Pro'], ['2', 'Sport+, Sport, Comfort, Comfort+'], ['1', 'Sport+, Sport, Comfort'], ['0', 'no list']];
  const e = { body: '5', engine: '530d', badge: '', modes: '5' }; for (const [k, , d] of LIST) e[k] = !!d;
  try { Object.assign(e, JSON.parse(localStorage.getItem('nbtemu.equip') || '{}')); } catch { }
  const save = () => { try { localStorage.setItem('nbtemu.equip', JSON.stringify(e)); } catch { } };
  const body = () => BODY.find(b => b.id === e.body) || BODY[0]; let now = null;
  /* another car keeps the engine if it exists there, else the one of the same fuel that is nearest in power */
  function choose(b, engine) {
    const was = now || { kw: 190, diesel: true }; e.body = b; const l = body().engines, d = x => Math.abs(x.kw - was.kw) + (x.diesel === was.diesel ? 0 : 1000);
    const g = l.find(x => x.name === engine) || l.reduce((a, x) => d(x) < d(a) ? x : a); e.engine = g.name; const x = body().x, big = g.kw >= 165;
    now = { ...g, body: body(), red: g.diesel ? 5400 : 7000, mass: body().t + (g.kw - 140) * 0.0012, circ: x ? 2.32 : 2.05,
            final: (g.diesel ? big ? 2.47 : 2.81 : g.kw < 200 ? 3.23 : g.kw < 300 ? 3.08 : 2.81) * (x ? 1.18 : 1), thirst: (g.diesel ? 0.85 : 1.15) * Math.pow(g.kw / 190, 0.35),
            logo: g.name === 'M550d' ? '1' : g.name === 'M50d' ? e.body === '9' ? '8' : '9' : '0', gauge: [80, 160, 240, 320, 400].findIndex(k => k >= g.kw) };
    return now;
  }
  if (+e.logo) e.engine = e.logo === '1' ? 'M550d' : 'M50d';                    // logo, diesel: saved by older versions
  choose(e.body, e.engine); delete e.diesel; delete e.logo;
  return { LIST, BODY, SIDE, LOGO, MODES, e, save, choose, car: () => now };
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
