/* BMW's own instrument cluster firmware (kombi-emu, kombi/) on the page: shows its two pictures and feeds it the simulated car.
 * The pictures are drawn by the firmware itself; nothing is drawn here.  Signals: names of the firmware's PDURouter_write_* functions. */
'use strict';
const KOMBI = (() => {
  let base = 'http://127.0.0.1:5570', on = false, extra = {}, mode = null, modeT = 0, ignS = '', hudOn = null, hudT = 0, ignT = 0, accD = 0, accT = 0, hudN = null, hudNT = 0; const MODE_LIST = 400, DIST_VIEW = 3000, sent = {}, s0 = CAR.s, stat = { fps: 0, state: null };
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
  /* the HUD settings of iDrive: on/off (the HUD button here is the same switch), then rotation, brightness and height, which in the car the HUD unit does and not the picture */
  function hudSync(v) {
    if (v === undefined || performance.now() - hudT < 2000 || (v = !!v) === hudOn) return;
    s0.hudOn = hudOn = v; const b = document.querySelector('[data-sim="hudOn"]'); if (b) b.classList.toggle('on', v);
  }
  function unit(a) {
    const v = i => a[i] < 128 ? a[i] / 127 : (128 - a[i]) / 126, cv = document.getElementById('hudView'); if (!a || !cv) return;
    const f = `brightness(${(1 + (v(1) > 0 ? 0.6 : 0.7) * v(1)).toFixed(3)})`, t = `translateY(${(-9 * v(2)).toFixed(2)}%) rotate(${(3 * v(0)).toFixed(2)}deg)`; if (cv.style.filter !== f) cv.style.filter = f; if (cv.style.transform !== t) cv.style.transform = t;
  }

  /* ---- coding: the equipment (car.js) as the three data groups of the cluster; sources of each bit: NOTES.md, part 11 ---- */
  function coding(o) {
    const e = EQUIP.e, b = v => v ? 1 : 0, h = a => a.map(v => v.toString(16).padStart(2, '0')).join('');
    const a = new Array(25).fill(0), k = new Array(32).fill(0), p = new Array(42).fill(0);
    a[0] = 0xff; a[1] = b(e.power) * 4 | b(e.hudNight); a[2] = parseInt(e.body, 16) << 4 | 0xd; a[3] = b(e.msa);
    a[4] = (e.acc ? 2 : b(e.cruise || e.sld)) | b(e.hdc) << 2 | b(e.lane) << 3 | b(e.nivi) << 4 | 0x60;
    a[5] = b(e.hud) << 1; a[6] = b(e.sld) | b(e.ibrake) << 4; a[7] = b(e.eco); a[8] = a[13] = b(e.ibrake); a[9] = a[10] = 1; a[11] = e.sign ? 3 : 0; a[15] = b(e.shift); a[16] = a[17] = b(e.lane); a[18] = a[19] = 1;
    k[0] = 0x30; k[1] = 0x86; k[2] = 7; k[3] = 1; k[7] = 0x15 + b(e.rear3) * 0x10; k[14] = k[15] = b(e.nivi); k[16] = 1; k[17] = k[18] = b(e.zoom); k[19] = k[20] = k[21] = 1; k[23] = b(e.digi); k[25] = +(e.badge || EQUIP.car().logo); k[28] = b(e.hud); k[31] = 1;
    p[17] = b(EQUIP.car().diesel); p[25] = p[26] = 0x60; p[27] = p[28] = p[29] = p[30] = 1; p[40] = b(e.hud);                                               // 25..30: times of the welcome picture
    o.Blk300C_ECO_FDS_Codierdatengruppe = '00'.repeat(14) + '0' + e.modes + '51423425760000000000000000000001' + (e.eco ? '011f' : '0100');            // 14 = entries of the mode list, 32 = the Eco Pro tips
    o.Blk3003_FZG_Ausstattung_Codierdatengruppe = h(a); o.Blk3000_Anzeige_Konfiguration_Codierdatengruppe = h(k); o.Blk300B_KI_Parameter_Codierdatengruppe = h(p);
  }

  /* ---- signals ---- */
  function signals() {
    const s = CAR.s, d = new Date(), o = {};
    // ignition: 00 asleep, 01 awake, 0f engine runs.  A door that opens while the car wakes up starts the welcome picture and the dials
    const st = s.on ? 'on' : s.door ? 'door' : 'off'; if (st !== ignS) { ignS = st; ignT = performance.now(); } const since = performance.now() - ignT;
    o.pTerminalState_TerminalState = s.on ? '0f' : since > 900 ? '01' : '00'; o.CC_CAS_STAT_ZV_KLAPPEN = st === 'door' && since > 1500 ? '4000' : '0000';
    o.CC_DME1_DT_PT_2 = s.on ? '22000000' : '00000000';                                                                                                 // the drive is ready: from here on the rear seat belts are watched
    const v = hx(s.on ? s.speed * 10 : 0, 2), rpm = s.on ? s.rpm : 0;
    const mph = s.units ? s.units === 'km' ? 1 : 0.621371 : 1, us = s.units === 'us', w = hx(s.on ? s.speed * mph * 10 : 0, 2);                                   // the needle takes km/h, the numbers are shown as they come
    o.pSpeedometer_SpeedometerData = v + '00'; o.pSpeedometer_DisplayedSpeed = w; o.pSpeedometer_EffectiveSpeed = v; o.pBcInstSpeed_BcInstSpeed = v; o.pBcInstSpeed_BcInstSpeedHMI = w; o.pBcInstDigiSpeed_DigiSpeed = w + w;
    o.TachometerRPMData_EngineRPM = hx(rpm / 10, 2);
    o.Clock_TimeDate = hx(d.getFullYear(), 2) + hx(d.getHours(), 1) + hx(d.getMinutes(), 1) + '00' + hx(d.getDate(), 1) + hx(d.getMonth() + 1, 1) + '02';
    o.pATempData_ATempData = us ? hx(s.outside * 18 + 320, 2) + '01' : hx(s.outside * 10, 2) + '00';
    o.pOdoData_OdoData = '00' + hx(s.odo, 4) + hx(s.trip * 10, 4); o.pOdoData_Odo_KM = hx(s.odo, 4);
    // gear: 3 = show, position 1..4 = P R N D; the digits after it: program 1 = S, 2 = M, and the gear (needs a real gear start-up sequence first: kombi/start.sig)
    const pos = s.on ? { P: 1, R: 2, N: 3, D: 4, S: 4, M: 4 }[s.sel] || 0 : 0; o.pGear_GearData = '00003' + pos + ({ S: '1', M: '2' }[s.sel] ? { S: '1', M: '2' }[s.sel] + s.gear : '00') + '000040000000';
    // driving mode switch: 7 = Eco Pro, 2 = Comfort+, 3 = Comfort, 4 = Sport, 5 = Sport+; second byte 1 = button pressed, opens the list of modes in the right dial
    if (mode !== s.mode) { if (mode) modeT = performance.now(); mode = s.mode; }
    o.CC_ICM_QL_SU_SW_DRDY = ({ eco: '07', 'sport+': '05', sport: '04', 'comfort+': '02' }[s.mode] || '03') + (modeT && performance.now() - modeT < MODE_LIST ? '01' : '00');
    o.CC_DME1_ST_COSP_FU_ENG = '010000000000' + hx(s.on ? 100 + s.power * 100 : 100, 1) + '0000';      // Eco Pro needle: 0 charge .. 100 middle .. 200 power
    // road signs: overtaking (1 not allowed, 2 allowed again) and 2 = American signs; 1 = km/h, 5 = mph (written on American signs); the limit in steps of 5
    o.CC_KAFAS_RCOG_TRSG = s.limit > 0 || s.pass ? s.pass + (us ? '20005' : '00001') + '00' + hx(s.limit * mph / 5, 1) : '0000000000';
    assist(o, s, mph, us); coding(o);
    // the cluster looks at the coding for the HUD at night only when day changes to night: show it one short day after a change
    if (hudN !== EQUIP.e.hudNight) { hudN = EQUIP.e.hudNight; hudNT = performance.now(); } if (performance.now() - hudNT < 400) o.pStNightMode_StNightMode = '00';
    const km = CAR.range(); o.pBcRange_BcRangeHMI = hx(km, 2);
    return Object.assign(o, extra);
  }
  /* driver assistance, warnings and the rest of the displays */
  function assist(o, s, mph, us) {
    const e = EQUIP.e, on = s.on, hold = s.auto ? s.limit : s.cruise || 100, set = hx(on ? hold * mph * 10 : 0, 2);
    const a = !on ? 'off' : s.assist === 'acc' && e.acc || s.assist === 'cruise' && (e.cruise || e.acc) || s.assist === 'limit' && e.sld || s.assist === 'hdc' && e.hdc ? s.assist : 'off', acc = a === 'acc';
    o.pLdmMode_LdmMode = { off: '00', cruise: '01', hdc: '02', acc: '03', limit: '05' }[a]; o.pCruiseControlColour_CruiseControlColour = a === 'off' ? '00' : s.standby ? '04' : '01';      // 1 = active (green), 4 = interrupted (orange, only in the cluster)
    const main = a === 'cruise' || acc ? set : '0000'; o.pCruiseControlSpeed_CruiseControlSpeed = a === 'limit' ? set : main; o.pCruiseControlSpeedkmh_CruiseControlSpeedkmh = a === 'limit' || main !== '0000' ? hx(hold * 10, 2) : '0000';
    o.pCruiseCtrlSymKi_CruiseCtrlSymKi = o.pCruiseCtrlSymHud_CruiseCtrlSymHud = main; o.pSldSymKi_SldSymKi = a === 'limit' ? set : '0000'; o.pSldLamp_SldLamp = '00'; o.pSLDmode_SLDmode = a === 'limit' ? '01' : '00';
    o.pHdcSymKi_HdcSymKi = a === 'hdc' ? hx(Math.max(6, Math.min(25, Math.round(s.speed))) * mph * 10, 2) : '0000';
    // distance: bits 0-3 = bars, 0x80 = the lines of the lane next to them, 0x40 = the big view with both cars, for a moment after the distance was set
    const run = acc && !s.standby, d = run ? s.dist : 0; if (d !== accD) { accT = d ? performance.now() : 0; accD = d; }
    o.pAccBarsHud_AccBarsHud = run ? hx(0x80 | (1 << d) - 1, 1) : '00'; o.pAccBarsKi_AccBarsKi = run ? hx(0x80 | (accT && performance.now() - accT < DIST_VIEW ? 0x40 : 0) | (1 << d) - 1, 1) : '00';
    o.pAccSymHud_AccSymHud = run ? { 0: '01', 1: '04', 2: '03', 3: '05' }[s.ahead] : '00';                                                                // car ahead: 1 none, 4 orange, 3 red, 5 red and big = take over
    o.pStaState_StaState = hx(on && e.lane ? s.lane : 0, 1);
    o.pIBrakeWarnHud_IBrakeWarnHud = hx(on && e.ibrake ? s.brakeWarn : 0, 1); 
    // night vision: digit 1 = seen, then one digit for each place (4 = left, 2 = middle, 6 = right): 5 person, 6 person in danger, 9 animal, a animal in danger (BMW has no animal in the middle)
    { const n = Array(10).fill(0); if (on && e.nivi && s.nivi) { n[0] = 1; n[1 + (s.nivi === 'animal' && s.niviPos === 2 ? 4 : s.niviPos)] = ({ person: 5, animal: 9 }[s.nivi] + (s.niviNow ? 1 : 0)).toString(16); } o.CC_NiVi_STAT_OBJ_COOR = n.join(''); }
    // rear seat belts, two bits for each seat: 0 = open (red), 1 = fastened (green), 2 = nobody there
    o.CC_ACSM_ST_BLT_CT_SOCCU = { belted: '2801', open: '2001' }[s.rear] || '5002';
    o.CC_DME1_STAT_ENG_STA_AUTO = on && s.stop ? '04' : '00';                                                                                         // start/stop: 4 = engine stopped, 2 = not available now
    // shift lights: 8 steps with the petrol scale, 6 with the diesel one, 0x10 = flash; the cluster shows them in Sport only
    const n = EQUIP.car().diesel ? 6 : 8, top = CAR.limit() - 300, st = Math.max(0, Math.min(n, Math.ceil((s.rpm - (top - 1500)) / 1500 * n))); o.CC_DME1_CTR_SHLI = hx(on ? st | (st === n ? 0x10 : 0) : 0, 1);
    o.CC_DME1_DISP_SW_DRDY_S = hx(EQUIP.car().gauge, 1) + hx(on && !s.stop ? Math.max(0, Math.min(100, s.power * Math.min(1, s.rpm / CAR.limit() * 1.3) * EQUIP.car().kw / (80 + 80 * EQUIP.car().gauge) * 100)) : 0, 1);  // power gauge: end of the scale (0..4 = 80..400 kW), per cent of it
    // Eco Pro: foresight before the next turn of the sample route (13 roundabout, 15 junction, 9 lower limit) and the range gained
    const eco = on && e.eco && s.mode === 'eco', tip = eco && s.auto && s.speed > 30 && NAV.target() < NAV.step().v - 3 ? { 34: 13, 7: 15, 8: 15 }[NAV.step().type] || 9 : !eco || s.auto ? 0 : s.throttle > 0.6 ? 1 : s.sel === 'M' ? 5 : s.speed > 130 ? 2 : s.sel === 'D' && s.speed < 1 && !s.stop ? 6 : 0;   // without the route: 1 less throttle, 5 to D, 2 slower, 6 to N
    o.pEcoTipDisplayed_EcoTipDisplayed = hx(tip === 9 && mph < 1 ? 10 : tip, 1); o.CC_ICM_QL_DISP_DCRN_ASST = tip > 8 ? '0000' : '00ff';
    o.pObtainedRange_ObtainedRange = hx(s.gain * mph * 10, 2) + '02'; o.pEcoValidationFlags_EcoValidationFlags = eco ? '01' : '00';
    o.pCCDisplayedWarning_CCDisplayedWarning = (on && s.warn ? s.warn : '0000') + '00'.repeat(61); o.pWarnIcon_Warnicon = on && s.warn ? '02' : '00';                                                     // Check Control message number
    o.Telltale_LedStatusBitfield = (on && s.belt ? '04' : '00') + '00'.repeat(6); o.pStNightMode_StNightMode = s.night ? '01' : '00';
    o.CC_SZL_LWS_BEDIENUNG_LENKSTOCK = s.bc ? '40' : '00'; o.pBcAvCons1_BcAvCons1 = hx(s.avg * 10, 2); o.pBcAvSpeed1_BcAvSpeed1HMI = o.pBcAvSpeed1_BcAvSpeed1 = hx(s.avgv * mph * 10, 2);
    if (s.units) { o.ProfileLangAndUnits_ProfileDistanceUnit = mph < 1 ? '02' : '01'; o.ProfileLangAndUnits_ProfileCospUnit = us ? '03' : mph < 1 ? '02' : '01'; o.ProfileLangAndUnits_ProfileTimeFormat = us ? '01' : '02'; }
    if (s.lang) o.ProfileLangAndUnits_ProfileLanguage = s.lang;  // otherwise as the head unit says
  }
  async function pump() {
    let all = 0;
    for (;; await sleep(33)) {
      if (!on) continue; const o = signals(), l = []; if (++all % 90 === 0) for (const k in sent) delete sent[k];             // everything again every 3 s
      for (const k in o) if (sent[k] !== o[k]) l.push(`${k} ${o[k]}`), sent[k] = o[k];
      if (hudOn !== null && s0.hudOn !== hudOn) { hudOn = s0.hudOn; hudT = performance.now(); l.push('HudOn ' + (hudOn ? '01' : '00')); }      // the same switch as the tick box in iDrive
      if (l.length) try { await fetch(base + '/signal', { method: 'POST', body: l.join('\n') }); } catch { on = false; }
    }
  }
  async function watch() {
    for (;; await sleep(1000)) {
      try { stat.state = await (await fetch(base + '/state')).json(); unit(stat.state.adjust); hudSync(stat.state.hud); if (stat.state.run && stat.state.t > 0.4 && !on) { for (const k in sent) delete sent[k]; hudN = null; on = true; } } catch { stat.state = null; on = false; }
      stat.fps = frames; frames = 0; if (api.onstate) api.onstate(stat);
    }
  }
  function attach(ic, hud, url) {
    if (url !== undefined) base = url; screen(0, ic); screen(1, hud); pump(); watch();
    let last = performance.now(); setInterval(() => { const t = performance.now(); CAR.step(Math.min(0.1, (t - last) / 1000)); last = t; hud.style.opacity = s0.hudOn === false ? 0 : 1;      /* off = the lamp of the HUD unit is off, the picture itself goes on */ }, 16);
  }
  const api = { attach, stat, onstate: null, get base() { return base; }, get extra() { return extra; }, set(name, hex) { if (hex === null) delete extra[name]; else extra[name] = hex; } };
  return api;
})();
