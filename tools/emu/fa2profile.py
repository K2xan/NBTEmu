#!/usr/bin/env python3
"""fa2profile.py FA.xml [--out PROFILE] [--report]

Turns a vehicle order (FA, as saved by E-Sys: faList/fa/standardFA with saCodes, eCodes, hoCodes, typeKey,
timeCriteria) into an emulator coding profile (FEATURE=option lines) for tools/emu/mkcoding.py --profile.

BMW derives the real HU_NBT coding from the FA with rules in the encrypted CAFD, which we cannot read; the RULES
table below is our own mapping of option codes to the HMI-relevant coding features (option names: mkcoding.py
--list).  Codes without HMI effect are listed in the report so nothing is silently ignored.
"""
import sys, re, argparse, xml.etree.ElementTree as ET

# settings every NBT profile gets (not tied to an option code)
BASE = [
    ('DEFAULT_ZEIT_EINHEIT', '24h', ''),
    ('HMI_BRAND', 'bmw', ''),
    ('AUDIO_SYSTEM', 'stereo', 'no 676/688/6F1 HiFi option'),
    ('RADIO_DAB', 'nicht_aktiv', 'no 654 DAB option'),
    ('CDMM_AUX_HU', 'aktiv', 'front AUX jack (armrest); MMI-box style audio input'),
    ('CDMM_AUX_SIMPLE_1', 'aktiv', 'plain analog front AUX: without it the HMI has no "AUX vorn" entry'),
]

# type key -> drivetrain (extend as needed)
TYPEKEYS = {
    '5K11': ('F11 530d Touring', [('ECO_TYPE_DRIVETRAIN', 'konv_diesel'), ('TYPE_OF_FUEL', 'diesel'),
                                  ('CAR_TYPE_POI', 'benzin_diesel'), ('EFF_DYN_TYPE_DRIVETRAIN', 'heck')]),
}

# option code -> (description, [(feature, option), ...])
RULES = {
    '801': ('Germany version', [('COUNTRY', 'deutschland'), ('RADIO_COUNTRY', 'ece')]),
    '851': ('language German', [('LANGUAGE_MASTER', 'deutsch'), ('LANGUAGE_GERMAN', 'master'),
            ('LANGUAGE_ENGLISH_UK', 'list'), ('LANGUAGE_ENGLISH_US', 'list'), ('LANGUAGE_DUTCH', 'list'),
            ('LANGUAGE_FRENCH', 'list'), ('LANGUAGE_1', 'deutsch'), ('LANGUAGE_2', 'english_uk'),
            ('LANGUAGE_3', 'niederlaendisch'), ('LANGUAGE_4', 'english_us')]),
    '548': ('km speedometer', [('DEFAULT_WEG_EINHEIT', 'km')]),
    '609': ('Navigation system Professional', [('NAVI_VARIANTE', 'ece'), ('FBM_NAVI', 'aktiv'),
            ('SETTINGS_TIME_AUTOMATIC', 'navigation'), ('ZIN_SEMI_PERMANENT_DISPLAYS_NAVI', 'aktiv'),
            ('DISPLAY_SIZE_RESOLUTION', '10_25_1280x480'), ('DISPLAY_VARIANTE', 'breites_display')]),
    '6AM': ('Real Time Traffic Information', [('NAVI_TRAFFIC_INFO_MAP', 'aktiv')]),
    '610': ('Head-Up Display', [('HUD_GENERATION', 'apix'), ('HUD_ACTIVATION', 'aktiv'), ('HUD_POSITION', 'aktiv'),
            ('HUD_ROTATION', 'aktiv'), ('HUD_ENTERTAINMENTLIST', 'aktiv'), ('HUD_DISTANCE_INFO', 'aktiv'),
            ('NAVI_HUD_AVAILABLE', 'aktiv'), ('COMINGSTREET_KOMBI_HUD', 'aktiv'), ('JUNCTION_VIEW_HUD', 'aktiv'),
            ('HEADUP_DISPLAY', 'aktiv')]),      # = the page Settings > Head-up display
    '6WB': ('instrument cluster with extended contents', [('GUIDING_KOMBI_HUD', 'l6_kombi_hud'),
            # the page Settings > Instr. cluster display and its entries
            ('SETTINGS_INFO_DISPLAY', 'aktiv'), ('LOUPE_TACHO_KOMBI', 'aktiv'), ('DRIVE_MODE_KOMBI', 'aktiv'),
            ('CALMING_KOMBI', 'aktiv'), ('MFID_KOMBI_VARIANT', 'aktiv'), ('KOMBIGUIDING_SCHALTBAR', 'aktiv')]),
    '8TH': ('Speed Limit Info', [('HUD_VZA', 'aktiv'), ('SLI_NAVI_DISPLAY', 'aktiv'), ('SPEEDLIMIT_INFO', 'aktiv')]),
    '5DF': ('Active Cruise Control with Stop&Go', [('ACC_SGN', 'aktiv'), ('HUD_SPEEDCONTROL', 'aktiv')]),
    '6NS': ('enhanced telephony with USB', [('PHONE_TYPE', 'internal_phone'), ('BT_MODUL_ON_OFF', 'aktiv'),
            ('TWO_PHONES_PARALLEL', 'aktiv'), ('CE_DEVICE_SPEECH_RECOGNITION', 'aktiv'),
            ('PHONE_CONFERENCE_CALL', 'aktiv'), ('PHONE_RESPONSE_HOLD', 'aktiv'), ('USB_AVAILABLE', 'aktiv'),
            ('CDMM_USB_AUDIO', 'all'), ('ZIN_SEMI_PERMANENT_DISPLAYS_TELEPHONE', 'aktiv'),
            ('ZIN_SEMI_PERMANENT_DISPLAYS_USB_BLUETOOTH', 'aktiv'), ('AUDIO_PLAYER_ON_OFF', 'aktiv'),
            ('API_MTP_EIN_AUS', 'aktiv'), ('API_IPOD_EIN_AUS', 'aktiv'), ('API_USB_READ_WRITE', 'aktiv'),
            ('API_MSD_EIN_AUS', 'aktiv'), ('CDMM_USB_COVER_ART', 'aktiv'), ('CDMM_USB_COVER_ART_IPOD', 'aktiv')]),
    '6NR': ('BMW Apps', [('API_TYPE', 'nbt'), ('A4A_REMOTE_APPS', 'aktiv')]),
    '6AK': ('ConnectedDrive services', [('CONNECTED_DRIVE', 'aktiv'), ('ONLINE_SERVICES', 'aktiv'),
            ('ONLINE_BROWSER', 'nur_bmw_online_aktiv')]),
    '3AG': ('rear view camera', [('CAMERA_SYSTEM', 'rvc_standalone')]),
    '508': ('Park Distance Control', [('MACRO_PDC', 'aktiv'), ('PDC_SENSOR_VORN', '4_sensoren'),
            ('PDC_SENSOR_HINTEN', '4_sensoren'), ('ZIN_SEMI_PERMANENT_DISPLAYS_PDC_PMA', 'aktiv')]),
    '5DP': ('Parking Assistant', [('MACRO_PMA_EINPARKEN', 'gen1'), ('COMMUNICATION_PARKMASTER', 'gen1')]),
    '494': ('seat heating driver/passenger', [('HVAC_SEATHEAT_DISTR_FRONT', 'aktiv'), ('SEAT_HEATING_CONSUMER', 'aktiv')]),
    '534': ('automatic air conditioning', [('IHKA_VARIANTE', 'ihka_basis_l4'), ('ZIN_SEMI_PERMANENT_DISPLAYS_CLIMATE', 'aktiv')]),
    '4U2': ('Driving Experience Control incl. ECO PRO', [('ECO_MODE', 'aktiv'), ('ECO_TIPPS', 'aktiv'),
            ('ECO_ROUTE', 'aktiv'), ('ECO_INFO_DISPLAY', 'aktiv'), ('DSC_MENUE', 'aktiv')]),
    '1CC': ('Auto Start Stop', [('ZIN_SEMI_PERMANENT_DISPLAYS_MSA', 'aktiv'), ('HVAC_MSA_EFFICIENCY', 'aktiv')]),
    '258': ('run-flat tyres (tyre puncture indicator)', [('REIFENUEBERWACHUNG_RDC_RPA', 'rpa'), ('RPA', 'aktiv'),
            ('RDC', 'nicht_aktiv')]),
    '316': ('automatic tailgate', [('KEY_CONF_TAILGATE', 'aktiv'), ('KEY_CONF_TAILGATE_NAME', 'tailgate')]),
    'LEDE': ('LED headlights (E-word)', [('HEADLIGHT_SETTING', 'aktiv'), ('LIGHT_CONTROL', 'aktiv'),
            ('DAYDRIVING_LIGHT', 'standard'), ('WELCOME_LIGHT', 'aktiv')]),
}

# known codes with no HMI coding effect (documented so the report shows them as handled)
NO_HMI = {
    '1CA': 'COP relevant vehicle selection', '1CB': 'CO2 scope', '1CD': 'brake energy regeneration',
    '230': 'EU specific equipment', '255': 'sport leather steering wheel', '2FV': '19" light alloy wheels',
    '2TB': 'sport automatic transmission', '3AT': 'equipment (no HMI effect known)', '402': 'panorama glass roof',
    '423': 'floor mats', '428': 'warning triangle + first aid kit', '481': 'sport seats', '4B9': 'interior trim',
    '502': 'headlight washers', '575': 'additional 12 V sockets', '5A1': 'LED fog lights',
    '698': 'area code 2 (DVD region)', '6AC': 'Intelligent Emergency Call', '6AE': 'Teleservices',
    '6AN': 'Concierge services', '6AP': 'Remote services', '761': 'trim/colour', '775': 'anthracite headliner',
    '7S2': 'package', '7XP': 'navigation package (covered by 609)', '879': 'German owner literature',
    '8KA': 'oil service interval', '8TF': 'active pedestrian protection', '8V1': 'country equipment',
    'A090': 'E-word', 'UAGD': 'HO-word',
}

def text(e): return (e.text or '').strip()

def parse(path):
    root = ET.parse(path).getroot()
    fa = {}
    for el in root.iter():
        tag = el.tag.split('}')[-1]
        if tag == 'header': fa['vin'] = el.get('vinLong', '')
        elif tag == 'standardFA':
            for k in ('series', 'typeKey', 'timeCriteria', 'colourCode', 'fabricCode'): fa[k] = el.get(k, '')
        elif tag in ('saCode', 'eCode', 'hoCode'): fa.setdefault(tag, []).append(text(el))
    return fa

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('fa'); ap.add_argument('--out'); ap.add_argument('--report', action='store_true')
    o = ap.parse_args(); fa = parse(o.fa)
    codes = fa.get('saCode', []) + fa.get('eCode', []) + fa.get('hoCode', [])
    tk = fa.get('typeKey', '')
    out = ['# Coding profile generated by tools/emu/fa2profile.py from %s' % o.fa.replace('\\', '/').split('/')[-1],
           '# series %s, type key %s, time criteria %s (MMYY), %d option codes' % (fa.get('series'), tk, fa.get('timeCriteria'), len(codes)),
           '# Regenerate instead of editing; add mappings to RULES in fa2profile.py.', '']
    seen = {}
    def put(feat, opt, why):
        if feat in seen and seen[feat] != opt: out.append('# NOTE %s: %s overrides %s' % (feat, opt, seen[feat]))
        seen[feat] = opt; out.append('%-40s # %s' % ('%s=%s' % (feat, opt), why) if why else '%s=%s' % (feat, opt))
    out.append('# --- base'); [put(f, v, w) for f, v, w in BASE]
    if tk in TYPEKEYS:
        out.append('# --- type key %s: %s' % (tk, TYPEKEYS[tk][0])); [put(f, v, tk) for f, v in TYPEKEYS[tk][1]]
    used, nohmi, unknown = [], [], []
    for c in codes:
        if c in RULES:
            out.append('# --- %s %s' % (c, RULES[c][0])); [put(f, v, c) for f, v in RULES[c][1]]; used.append(c)
        elif c in NO_HMI: nohmi.append(c)
        else: unknown.append(c)
    out += ['', '# option codes without HMI coding effect: ' + ' '.join(nohmi)]
    if unknown: out.append('# UNKNOWN option codes (add to RULES or NO_HMI): ' + ' '.join(unknown))
    txt = '\n'.join(out) + '\n'
    if o.out: open(o.out, 'w').write(txt)
    else: sys.stdout.write(txt)
    if o.report or o.out:
        print('FA %s type %s: %d codes -> %d mapped, %d without HMI effect, %d unknown%s'
              % (fa.get('series'), tk, len(codes), len(used), len(nohmi), len(unknown), (': ' + ' '.join(unknown)) if unknown else ''),
              file=sys.stderr)

if __name__ == '__main__': main()
