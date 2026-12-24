/* BMW's own instrument cluster firmware (kombi-emu, kombi/) on the page: shows its two pictures and feeds it the simulated car.
 * The pictures are drawn by the firmware itself; nothing is drawn here.  Signals: names of the firmware's PDURouter_write_* functions. */
'use strict';
const KOMBI = (() => {
  let base = 'http://127.0.0.1:5570', on = false, extra = {}, mode = null, modeT = 0; const MODE_LIST = 400, sent = {}, stat = { fps: 0, state: null };
  const hx = (v, n) => (Math.max(0, Math.round(v)) >>> 0).toString(16).padStart(2 * n, '0').slice(-2 * n);
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  /* ---- pictures: only the rows that changed since the last one are sent ---- */
  async function screen(d, cv) {
    const c = cv.getContext('2d', { alpha: false }); let n = 0;
    for (;;) {
      try {
        const b = await (await fetch(`${base}/frame?d=${d}&after=${n}`)).arrayBuffer(), h = new Uint32Array(b, 0, 5);
        if (h[0] !== n && h[4]) { if (cv.width !== h[1] || cv.height !== h[2]) { cv.width = h[1]; cv.height = h[2]; } c.putImageData(new ImageData(new Uint8ClampedArray(b, 20), h[1], h[4]), 0, h[3]); if (!d) frames++; }
        n = h[0]; if (!n) await sleep(200);
      } catch { n = 0; await sleep(700); }
    }
  }
  let frames = 0;

  /* ---- signals ---- */
  function signals() {
    const s = CAR.s, d = new Date(), o = {};
    o.pTerminalState_TerminalState = s.on ? '0f' : '01';
    const v = hx(s.on ? s.speed * 10 : 0, 2), rpm = s.on ? s.rpm : 0;
    o.pSpeedometer_SpeedometerData = v + '00'; o.pSpeedometer_DisplayedSpeed = v; o.pSpeedometer_EffectiveSpeed = v; o.pBcInstSpeed_BcInstSpeed = v; o.pBcInstSpeed_BcInstSpeedHMI = v; o.pBcInstDigiSpeed_DigiSpeed = v + v;
    o.TachometerRPMData_EngineRPM = hx(rpm / 10, 2);
    o.Clock_TimeDate = hx(d.getFullYear(), 2) + hx(d.getHours(), 1) + hx(d.getMinutes(), 1) + '00' + hx(d.getDate(), 1) + hx(d.getMonth() + 1, 1) + '02';
    o.pATempData_ATempData = hx(s.outside * 10, 2) + '00';
    o.pOdoData_OdoData = '00' + hx(s.odo, 4) + hx(s.trip * 10, 4); o.pOdoData_Odo_KM = hx(s.odo, 4);
    // gear: 3 = show, position 1..4 = P R N D; the digit after it 1 = program S (needs a real gear start-up sequence first: kombi/start.sig)
    const pos = { P: 1, R: 2, N: 3, D: 4 }[s.sel] || 0; o.pGear_GearData = '00003' + pos + '00000040000000';
    // driving mode switch: 7 = Eco Pro, 3 = Comfort, 4 = Sport; second byte 1 = button pressed, opens the list of modes in the right dial
    if (mode !== s.mode) { if (mode) modeT = performance.now(); mode = s.mode; }
    o.CC_ICM_QL_SU_SW_DRDY = ({ eco: '07', sport: '04' }[s.mode] || '03') + (modeT && performance.now() - modeT < MODE_LIST ? '01' : '00');
    o.CC_DME1_ST_COSP_FU_ENG = '010000000000' + hx(s.on ? 100 + s.power * 100 : 100, 1) + '0000';      // Eco Pro needle: 0 charge .. 100 middle .. 200 power
    o.CC_KAFAS_RCOG_TRSG = s.limit > 0 ? '00000100' + hx(s.limit / 5, 1) : '0000000000';      // speed limit sign, 5 km/h steps
    o.pPiaHudSelection_PiaHudSelection = s.hudOn ? '7fff' : '7fbf';      // what the HUD shows; bit 6 = lists: without it they open in the right dial
    const km = CAR.range(); o.pBcRange_BcRangeHMI = hx(km, 2);
    return Object.assign(o, extra);
  }
  async function pump() {
    let all = 0;
    for (;; await sleep(33)) {
      if (!on) continue; const o = signals(), l = []; if (++all % 90 === 0) for (const k in sent) delete sent[k];             // everything again every 3 s
      for (const k in o) if (sent[k] !== o[k]) l.push(`${k} ${o[k]}`), sent[k] = o[k];
      if (l.length) try { await fetch(base + '/signal', { method: 'POST', body: l.join('\n') }); } catch { on = false; }
    }
  }
  async function watch() {
    for (;; await sleep(1000)) {
      try { stat.state = await (await fetch(base + '/state')).json(); if (stat.state.run && stat.state.t > 0.4 && !on) { for (const k in sent) delete sent[k]; on = true; } } catch { stat.state = null; on = false; }
      stat.fps = frames; frames = 0; if (api.onstate) api.onstate(stat);
    }
  }
  function attach(ic, hud, url) {
    if (url !== undefined) base = url; screen(0, ic); screen(1, hud); pump(); watch();
    let last = performance.now(); setInterval(() => { const t = performance.now(); CAR.step(Math.min(0.1, (t - last) / 1000)); last = t; hud.style.opacity = CAR.s.hudOn === false ? 0 : 1;   /* off = the projector is off */ }, 16);
  }
  const api = { attach, stat, onstate: null, set(name, hex) { if (hex === null) delete extra[name]; else extra[name] = hex; } };
  return api;
})();
