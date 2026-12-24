#!/usr/bin/env python3
"""Generate the emulator's starter.cfg from BMW's original one.

    python3 gen_starter_cfg.py [--hmi-autostart] [--keep-shutdown] [--out DIR]

Reads  firmware/rootfs_hu/istep/opt/sys/etc/starter.cfg.0x10ee (+ sysregs2-nbt-B069.cfg)
Writes emu/ifs_extra/starter.cfg.emu    the config the starter runs with (goes to /boot/bin)
       emu/ifs_extra/emu-sysregs.txt    register defaults for the /dev/sysregs stand-in
       emu/starter_cfg_report.txt       every change, process by process

Process numbers stay the same as in the original (packages refer to them by number).
A process is switched off by giving it a variant code that never matches, so the
starter reports it as 'DISCARDED' instead of failing on it.
"""
import os, sys, re, argparse, xml.etree.ElementTree as ET

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
FW = os.path.join(ROOT, 'firmware', 'rootfs_hu', 'istep')
SRC = os.path.join(FW, 'opt/sys/etc/starter.cfg.0x10ee')
SYSREGS_CFG = os.path.join(FW, 'opt/sys/etc/sysregs2-nbt-B069.cfg')
VARIANT = 0x328806          # what libnbt_starter_plugin.so computes on the emulator (normal mode, not bootloader)
OFF = '40000000'            # variant bit that is never set -> process discarded at runtime
STUB = '/boot/bin/emu-stubdev'

# ---------------------------------------------------------------------------------------------
# Rules, keyed by process number. Each: (action, reason, details)
#   off      - board hardware or binary not on our disk; nothing we need depends on it
#   stub     - replaced by emu-stubdev serving the paths it provides
#   args     - same binary, new arguments
#   replace  - different binary/script
# ---------------------------------------------------------------------------------------------
RULES = {
    0:  ('stub', 'ziploader: binaries on our disk are already unpacked; only its status interface is waited for',
         dict(args='-d /dev/ziploader/status')),
    7:  ('stub', 'dev-sysregs2 maps ConneXt/FPGA PCI registers that QEMU does not have',
         dict(args='-d -f /boot/bin/emu-sysregs.txt -s /dev/shmem/ExtNetworkConfigured /dev/sysregs',
              drop_provides=['/proc/mount/dev/io-net/en5'])),
    10: ('off', 'dev-i2c (ConneXt I2C) - binary not in the HU packages, no I2C devices'),
    11: ('off', 'dev-ssi-hbfpga: APIX display links in the FPGA'),
    13: ('stub', 'NVIDIA KD/WAL server: our libwal_nvidia/libEGL replacements work in-process',
         dict(args='-d /dev/WAL', drop_requires=['/proc/mount/dev/socket'])),
    14: ('off', 'screen (Intel SGX graphics, video path) - binary not in the HU packages'),
    15: ('args', 'io-pkt: no typed memory /ram/dma, no mmipc/MLB hardware, no Qnet (so no /net, /dev/netmgr)',
         dict(args='-S -ptcpip-v6 stacksize=16384,mclbytes=4096,forward -ppf-v6',
              drop_provides=['/proc/mount/dev/io-net/mhp0', '/proc/mount/net', '/proc/mount/dev/netmgr'])),
    17: ('args', 'io-usb: the generic EHCI driver for QEMU\'s usb-ehci (ICH4) instead of the ST ConneXt one, plus OHCI for '
                 'QEMU\'s pci-ohci (full-speed usb-net = network/SSH, see tests/live.sh); no typed memory /ram/dma',
         dict(args='-d ehci -d ohci', onterm='IGNORE')),
    19: ('args', 'vdev-medialaunch: emulator copy of umass-enum.cfg without mem=name=/ram/dma (no such typed memory here)',
         dict(args='-n2 -z -x port=0,port=1 -f /boot/bin/umass-enum.cfg.emu -C -H hub_detect,maxhubs=2 -vvvv')),
    20: ('args', 'vdev-medialaunch, other hardware variants (this one is started here since the coding of 2026-12): emulator copy of umass-enum.cfg without mem=name=/ram/dma (no such typed memory here)',
         dict(args='-n2 -z -x port=0,port=1 -f /boot/bin/umass-enum.cfg.emu -C -H hub_detect,maxhubs=2 -vvvv')),
    21: ('args', 'vdev-medialaunch, other hardware variants: emulator copy of umass-enum.cfg without mem=name=/ram/dma (no such typed memory here)',
         dict(args='-n2 -z -f /boot/bin/umass-enum.cfg.emu -C -H hub_detect,maxhubs=2 -vvvv')),
    24: ('off', 'USB ethernet adapter setup (needs en5 from the real sysregs)'),
    12: ('replace', 'devc-serpl011-pci: the ConneXt UARTs (/dev/ser2-4) do not exist in QEMU; emu-serpl011 serves them '
                    'from a "-device pci-serial-4x" card with devc-ser8250 (original driver if there is no card)',
         dict(name='/boot/bin/emu-serpl011', startparam='DETACHED_DAEMON',     # original args: used only without the card
              args='-u 2 -b115200 -c48000000/8 -d vid=0x104a,did=0xcc03,pindex=0,dma_rx=2 -u 3 -E -F -b115200 -c48000000/8 '
                   '-d vid=0x104a,did=0xcc04,pindex=0 -u 4 -E -F -b115200 -c48000000/8 -d vid=0x104a,did=0xcc04,pindex=1')),
    25: ('replace', 'mmipc0 network setup -> emulator network: loopback with the HU/Jacinto DSI addresses',
         dict(name='/boot/bin/emu-net.sh', args='')),
    26: ('off', 'ifconfig mhp0 (mmipc link to Jacinto)'),
    35: ('replace', 'most is not in any HU package (only clients of its DSI service are); most-bl, the bootloader build '
                    'of the same MOSTSubSystemServer, stands in',
         dict(name='/opt/sys/bin/most-bl', args='--dsiwaitforboot=1 --trccachesize=500 --maxTrcLenConsoleB=20 '
              '--bp=/opt/sys/etc --bp=/var/opt/sys --poweron=true --devmode=client --serverRoleName=MOSTSubSystemServer '
              '--mapMOSTSubSystem.DSYSMOSTServer=MOSTSubSystemIntel.DSYSMOSTServer --SIPCProtocol=raw --heartbeat-interval=2')),
    39: ('args', 'srv-hddmgr: -a (no waiting for the OnOff FullyOperable permit before mounting the HDD partitions)',
         dict(args='-v 2 -z -a -l=/var/opt/sys/hddcred.txt')),
    40: ('replace', 'dev-ioamp-router (not in the HU packages) forwards /dev/io-amp to the Jacinto\'s audio server over USB; '
                    'emu-ioamp is a local A2I audio server that mixes everything into the live window\'s audio ring',
         dict(name='/boot/bin/emu-ioamp', args='-d', startparam='DETACHED_DAEMON', drop_requires=[])),
    44: ('stub', 'devc-navsens reads GPS/gyro/wheel ticks through the FPGA',
         dict(args='-d -r 100 /dev/nav/gps /dev/nav/sensors')),
    52: ('off', 'DisplayManagerScreen (video path) - binary not in the HU packages'),
    53: ('off', 'NVIDIA video capture (nvideocapture)'),
    55: ('off', 'VideoApp - binary not in the extracted HU packages'),
    60: ('args', 'mcd: verbose (messages to sloginfo) while the USB -> MME path is being brought up',
         dict(args='-vvv -L /boot/bin/mcd.cfg.emu')),
    43: ('off', 'HiQnet audio tuning server (development tool)'),
    47: ('off', 'natp speech engine: speech data packages not installed'),
    48: ('off', 'natp speech engine (JP): speech data packages not installed'),
    49: ('off', 'Speech: speech data packages not installed'),
    57: ('off', 'IPCE (car IP communication) startup script'),
    64: ('off', 'RPM package manager (software update)'),
    91: ('off', 'rpcbind (NFS)'),
    92: ('off', 'nfsd'),
    84: ('stub', 'devg-NVRmlite (NVIDIA GPU resource manager)',
         dict(args='-d /dev/nvrmlite0')),
    89: ('off', 'styx - binary not in the HU packages'),
}
# HmiMain3D gets its own LD_LIBRARY_PATH with the graphics replacements in /boot/lib first.
HMI_PROC = 42
HMI_LDPATH = '/boot/lib:/opt/hmi/lib:/opt/hmi/otf:/lib:/opt/sys/lib:/opt/car/lib'

def hx(v): return -1 if v.strip() == '-1' else int(v, 16)

def enabled(p):
    c, m = hx(p.findtext('VariantCode')), hx(p.findtext('VariantMask'))
    return m == -1 or (VARIANT & m) == c

def exists_on_disk(name):
    if name.startswith('/boot/') or '/' not in name: return True     # IFS or PATH lookup
    return any(os.path.exists(os.path.join(ROOT, 'firmware', fs, 'istep') + name) for fs in ('rootfs_hu', 'rootfs_cmcn'))

def uses_egl(name):
    # processes that link the NVIDIA EGL/WAL libraries must load our replacements instead
    if not name or name.startswith('/boot/') or not os.path.isfile(FW + name): return False
    data = open(FW + name, 'rb').read()
    return b'libEGL.so' in data or b'libwal.so' in data

def set_text(e, tag, val):
    x = e.find(tag); x.text = val

MEDIA_CFG = os.path.join(ROOT, 'firmware', 'rootfs_cmcn', 'istep', 'opt/mm/bin/Media.cfg')
def gen_media(out, preload_procs, preload_lib, report):
    raw = open(MEDIA_CFG, 'rb').read().decode('utf-8').replace('\r\n', '\n')
    r = ET.fromstring(raw)
    ifnum = {i.findtext('Name'): i.findtext('Number') for i in r.iter('Interface')}
    procs = {int(p.findtext('Number')): p for p in r.find('ProcessTable')}
    gn = ifnum.get('/proc/mount/dev/gracenote')
    for n, p in procs.items():
        if 'if-test' in p.findtext('Name') and gn in [e.text for e in p.findall('ProvidesInterface')]:
            set_text(p, 'VariantCode', OFF); set_text(p, 'VariantMask', OFF)
            report.append('  M%-3d %-34s OFF      no Gracenote DB on the emulator disk' % (n, 'if-test/gracenote_srvr'))
        if p.findtext('Name').endswith('/mmlauncher.sh'):  # same launcher, but its console output goes to a log file
            set_text(p, 'Name', '/boot/bin/emu-mmlauncher.sh')
            report.append('  M%-3d %-34s REPLACE  emu-mmlauncher.sh (log /fs/sda1/mmlauncher.log)' % (n, 'mmlauncher.sh'))
        if p.findtext('Name') == '/opt/mm/bin/io-nme':   # Cinemo player; no Screen server: private fake libscreen.so.1
            set_text(p, 'Name', '/boot/bin/emu-nme-wrap')
            report.append('  M%-3d %-34s REPLACE  emu-nme-wrap (fake libscreen for the video renderer)' % (n, 'io-nme'))
        if p.findtext('Name') == '/opt/share/bin/io-fs-media-qdb':   # /fs/ram3: already started by the boot script, before the HMI
            set_text(p, 'Name', '/boot/bin/emu-ram3.sh'); set_text(p, 'OnTerminate', 'IGNORE_ALL')
            report.append('  M%-3d %-34s REPLACE  emu-ram3.sh (starts it only if /fs/ram3 is missing)' % (n, 'io-fs-media-qdb'))
        if p.findtext('Name').endswith('/io-msvdx'):    # Intel GMA video decoder: no such hardware in QEMU
            set_text(p, 'Name', STUB); set_text(p, 'Args', '-d /dev/msvdx'); set_text(p, 'ResArgs', '-d /dev/msvdx')
            report.append('  M%-3d %-34s STUB     no GMA500/MSVDX video decoder -> emu-stubdev /dev/msvdx' % (n, 'io-msvdx'))
        for e in list(p.findall('RequiresInterface')):
            if gn and e.text == gn:
                p.remove(e); report.append('  M%-3d %-34s ARGS     does not wait for /dev/gracenote' % (n, p.findtext('Name').split('/')[-1]))
        if not any(e.text for e in p.findall('RequiresInterface')) and p.find('RequiresInterface') is None:
            p.append(ET.Element('RequiresInterface'))
    pl = [int(x) for x in preload_procs.split(',') if x]
    if pl and preload_lib:
        envt = r.find('EnvironmentTable'); num = str(len(list(envt)))
        env = ET.SubElement(envt, 'Environment')
        for tag, val in (('Number', num), ('Name', 'Emu_LD_PRELOAD_MEDIA'), ('EnvName', 'LD_PRELOAD'), ('Value', preload_lib), ('Overwrite', '1')):
            ET.SubElement(env, tag).text = val
        num2 = str(len(list(envt))); env = ET.SubElement(envt, 'Environment')    # trace every scope of the media app
        for tag, val in (('Number', num2), ('Name', 'Emu_MTRACE_MATCH_MEDIA'), ('EnvName', 'EMU_MTRACE_MATCH'), ('Value', os.environ.get('EMU_MEDIA_MTRACE_MATCH', '_')), ('Overwrite', '1')):
            ET.SubElement(env, tag).text = val
        set_text(r, 'EnvironmentCount', str(len(list(envt))))
        for n in pl:
            p = procs[n]; re_ = p.findall('RequiresEnvironment')
            for v in (num2, num):
                x = ET.Element('RequiresEnvironment'); x.text = v; p.insert(list(p).index(re_[-1]) + 1, x)
            report.append('  M%-3d %-34s ENV      LD_PRELOAD=%s' % (n, p.findtext('Name').split('/')[-1], preload_lib))
    open(out, 'w', newline='\n').write('<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(r, encoding='unicode') + '\n')

NAV_CFG = os.path.join(ROOT, 'firmware', 'rootfs_cmcn', 'istep', 'opt/nav/eceusa/bin/NavigationEceUsa.cfg')
NAV_CFG_EMU = '/opt/nav/eceusa/bin/NavigationEceUsa.cfg.emu'   # path-manager link (ln -sP) to /boot/bin/NavigationEceUsa.cfg.emu,
# made by the test script: the domain's process names and args are relative to /opt/nav/eceusa/bin
def gen_nav(out, preload_procs, preload_lib, report):
    raw = open(NAV_CFG, 'rb').read().decode('utf-8').replace('\r\n', '\n')
    r = ET.fromstring(raw)
    procs = {int(p.findtext('Number')): p for p in r.find('ProcessTable')}
    pl = [int(x) for x in preload_procs.split(',') if x]
    if pl and preload_lib:
        envt = r.find('EnvironmentTable'); nums = []
        for name, var, val in (('Emu_LD_PRELOAD_NAV', 'LD_PRELOAD', preload_lib),
                               ('Emu_MTRACE_NAV', 'EMU_MTRACE', '1'),
                               ('Emu_MTRACE_MATCH_NAV', 'EMU_MTRACE_MATCH', os.environ.get('EMU_NAV_MTRACE_MATCH',
                                'database,mediadetector,onoff,OnOff,swt,Swt,usb,Usb,removable,Removable,media,Media,mcd,Mcd,'
                                'dbu,navstd_nav,Update,update,comm_most'))):
            num = str(len(list(envt))); nums.append(num); env = ET.SubElement(envt, 'Environment')
            for tag, v in (('Number', num), ('Name', name), ('EnvName', var), ('Value', val), ('Overwrite', '1')):
                ET.SubElement(env, tag).text = v
        set_text(r, 'EnvironmentCount', str(len(list(envt))))
        for n in pl:
            p = procs[n]; re_ = p.findall('RequiresEnvironment')
            for v in reversed(nums):
                x = ET.Element('RequiresEnvironment'); x.text = v; p.insert(list(p).index(re_[-1]) + 1, x)
            report.append('  N%-3d %-34s ENV      LD_PRELOAD=%s' % (n, p.findtext('Name').split('/')[-1], preload_lib))
    open(out, 'w', newline='\n').write('<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(r, encoding='unicode') + '\n')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--hmi-autostart', action='store_true',
                    help='same as --autostart HMI_APPLICATION')
    ap.add_argument('--autostart', default='',
                    help='packages to request at boot (comma list), plus the packages they depend on; normally '
                         'stage1/stage2 request these at runtime')
    ap.add_argument('--keep-shutdown', action='store_true',
                    help="keep SHUTDOWN_SYSTEM final actions (default: IGNORE, so one crash doesn't stop the boot)")
    ap.add_argument('--off', default='', help='extra process numbers to switch off, e.g. 31,102 (for bisecting)')
    ap.add_argument('--hmi-preload', default='', help='LD_PRELOAD for HmiMain3D (e.g. /boot/lib/libemu-opentrace.so)')
    ap.add_argument('--msgtrace-procs', default='', help='process numbers that get LD_PRELOAD=/boot/lib/libemu-msgtrace.so (shim + QNX Msg* tracing) instead')
    ap.add_argument('--preload-procs', default='', help='extra process numbers that also get the --hmi-preload LD_PRELOAD (e.g. 3,4)')
    ap.add_argument('--media-preload', default='0', help='Media.cfg process numbers that get the trace shim (default 0 = NBTMediaMainApp)')
    ap.add_argument('--nav-preload', default='0,1,4', help='NavigationEceUsa.cfg process numbers that get the trace shim '
                    '(default 0,1,4 = NavigationOnOff x2, NavNBTHighController; "" = stock nav domain config)')
    ap.add_argument('--out', default=os.path.join(ROOT, 'emu'))
    o = ap.parse_args()

    raw = open(SRC, 'rb').read().decode('utf-8').replace('\r\n', '\n')
    root = ET.fromstring(raw)
    ifnum = {i.findtext('Name'): i.findtext('Number') for i in root.iter('Interface')}
    ifname = {v: k for k, v in ifnum.items()}
    procs = {int(p.findtext('Number')): p for p in root.find('ProcessTable')}
    report = []
    log = lambda n, p, what: report.append('%3d %-34s %s' % (n, p.findtext('Name').split('/')[-1][:34], what))

    for x in filter(None, o.off.split(',')):
        RULES[int(x)] = ('off', 'switched off on the command line (--off)')
    for n, p in sorted(procs.items()):
        if not enabled(p) and n not in (19, 20, 21):      # the variant of vdev-medialaunch depends on the coding
            continue
        name = p.findtext('Name')
        rule = RULES.get(n)
        if rule is None and not exists_on_disk(name):
            rule = ('off', 'binary not on the emulator disk (not in the extracted HU packages)')
        if rule is None:
            continue
        action, why = rule[0], rule[1]; d = rule[2] if len(rule) > 2 else {}
        if action == 'off':
            set_text(p, 'VariantCode', OFF); set_text(p, 'VariantMask', OFF)
            log(n, p, 'OFF      ' + why)
            continue
        if action == 'stub':
            set_text(p, 'Name', STUB)
            set_text(p, 'StartParam', 'DETACHED_DAEMON')
        elif action == 'replace':
            set_text(p, 'Name', d['name'])
        set_text(p, 'Args', d['args']); set_text(p, 'ResArgs', d['args'])
        if 'onterm' in d: set_text(p, 'OnTerminate', d['onterm'])
        if 'startparam' in d: set_text(p, 'StartParam', d['startparam'])
        for tag, key in (('ProvidesInterface', 'drop_provides'), ('RequiresInterface', 'drop_requires')):
            for e in list(p.findall(tag)):
                if e.text and ifname.get(e.text) in d.get(key, []):
                    p.remove(e)
            if not any(e.text for e in p.findall(tag)) and p.find(tag) is None:
                p.append(ET.Element(tag))
        log(n, p if action != 'stub' else p, '%-8s %s -> %s %s' % (action.upper(), why, p.findtext('Name'), d['args']))

    # HMI: own LD_LIBRARY_PATH (new environment entry), optional autostart
    envt = root.find('EnvironmentTable')
    newnum = str(len(list(envt)))
    env = ET.SubElement(envt, 'Environment')
    for tag, val in (('Number', newnum), ('Name', 'Emu_LD_LIBRARY_PATH_HMI'), ('EnvName', 'LD_LIBRARY_PATH'),
                     ('Value', HMI_LDPATH), ('Overwrite', '1')):
        ET.SubElement(env, tag).text = val
    set_text(root, 'EnvironmentCount', str(len(list(envt))))
    ldenv = {e.findtext('Number') for e in envt if e.findtext('EnvName') == 'LD_LIBRARY_PATH' and e.findtext('Number') != newnum}
    for n, pr in sorted(procs.items()):
        nm = pr.findtext('Name')
        if n != HMI_PROC and not uses_egl(nm):
            continue
        hit = False
        for e in pr.findall('RequiresEnvironment'):
            if e.text in ldenv: e.text = newnum; hit = True
        if not hit:
            ET.SubElement(pr, 'RequiresEnvironment').text = newnum
        log(n, pr, 'ENV      LD_LIBRARY_PATH=%s (graphics replacements first)' % HMI_LDPATH)
    if o.hmi_preload:
        pnum = str(len(list(envt)))
        env = ET.SubElement(envt, 'Environment')
        for tag, val in (('Number', pnum), ('Name', 'Emu_LD_PRELOAD_HMI'), ('EnvName', 'LD_PRELOAD'),
                         ('Value', o.hmi_preload), ('Overwrite', '1')):
            ET.SubElement(env, tag).text = val
        set_text(root, 'EnvironmentCount', str(len(list(envt))))
        mtp = [int(x) for x in o.msgtrace_procs.split(',') if x]
        if mtp:
            mnum = str(len(list(envt)))
            env = ET.SubElement(envt, 'Environment')
            for tag, val in (('Number', mnum), ('Name', 'Emu_LD_PRELOAD_MSGTRACE'), ('EnvName', 'LD_PRELOAD'),
                             ('Value', '/boot/lib/libemu-msgtrace.so'), ('Overwrite', '1')):
                ET.SubElement(env, tag).text = val
            set_text(root, 'EnvironmentCount', str(len(list(envt))))
        for pn in [HMI_PROC] + [int(x) for x in o.preload_procs.split(',') if x] + mtp:
            if pn in mtp and pn not in [HMI_PROC] + [int(x) for x in o.preload_procs.split(',') if x]: pnum_use = mnum
            elif pn in mtp: continue
            else: pnum_use = pnum
            hp = procs[pn]
            re_ = hp.findall('RequiresEnvironment'); last = re_[-1]
            if len(re_) == 1 and not (last.text or '').strip():
                last.text = pnum_use                   # placeholder <RequiresEnvironment/> -> use it
            else:
                x = ET.Element('RequiresEnvironment'); x.text = pnum_use
                hp.insert(list(hp).index(last) + 1, x)
            log(pn, hp, 'ENV      LD_PRELOAD=%s' % ('/boot/lib/libemu-msgtrace.so' if pnum_use != pnum else o.hmi_preload))
    auto = [x for x in o.autostart.split(',') if x] + (['HMI_APPLICATION'] if o.hmi_autostart else [])
    if auto:
        pkgs = {pk.findtext('Name'): pk for pk in root.find('PackageTable')}
        pknum = {pk.findtext('Number'): pk.findtext('Name') for pk in pkgs.values()}
        provider = {}                       # interface number -> package hosting an enabled process providing it
        for pk in pkgs.values():
            for h in [h for h in pk.findall('HostsProcess') if h.text]:
                pr = procs[int(h.text)]
                if enabled(pr):
                    for e in pr.findall('ProvidesInterface'):
                        if e.text: provider.setdefault(e.text, pk.findtext('Name'))
        todo, seen = list(auto), []
        while todo:
            name = todo.pop(0)
            if name in seen: continue
            seen.append(name); pk = pkgs[name]
            deps = [pknum[r.text] for r in pk.findall('RequiresPackage') if r.text]
            for h in [h for h in pk.findall('HostsProcess') if h.text]:
                pr = procs[int(h.text)]
                if not enabled(pr): continue
                for e in pr.findall('RequiresInterface'):
                    if e.text and e.text in provider: deps.append(provider[e.text])
            todo += [d for d in deps if d not in seen]
        for name in seen:
            pk = pkgs[name]
            if pk.findtext('RequestState') != 'RUN':
                set_text(pk, 'RequestState', 'RUN')
                report.append('    pkg    %-34s AUTOSTART (requested at boot%s)' % (name, '' if name in auto else ', dependency'))
    if not o.keep_shutdown:
        k = 0
        for p in procs.values():
            if p.findtext('FinalAction') == 'SHUTDOWN_SYSTEM':
                set_text(p, 'FinalAction', 'IGNORE'); k += 1
        report.append('    (all)  FinalAction SHUTDOWN_SYSTEM -> IGNORE on %d processes (--keep-shutdown to keep)' % k)

    # APS partition budgets: in the car the HMI renders on the GPU; here it renders in software, the CPU is
    # saturated and softrt_MME (1 %) starved -> USB mass storage timeouts, media stack crawling.  Rebalance.
    budgets = {'System': 30, 'softrt_CONN': 3, 'softrt_NAV': 5, 'interaction': 30, 'softrt_SYS': 10, 'softrt_MME': 20, 'bulk': 2}
    for pt in root.find('PartitionTable'):
        n = pt.findtext('Name')
        if n in budgets:
            report.append('    APS    %-34s budget %s -> %d %%' % (n, pt.findtext('Budget'), budgets[n])); set_text(pt, 'Budget', str(budgets[n]))
    extra = os.path.join(o.out, 'ifs_extra'); os.makedirs(extra, exist_ok=True)
    # Media domain: emulator copy (no Gracenote DB on our disk -> if-test off, mdsctrl does not wait for it;
    # optional LD_PRELOAD of the trace shim into media processes, --media-preload)
    for d in root.find('DomainTable'):
        if d.findtext('Name') == 'Media':
            gen_media(os.path.join(extra, 'Media.cfg.emu'), o.media_preload, o.hmi_preload, report)
            set_text(d, 'Path', '/boot/bin/Media.cfg.emu')
        if d.findtext('Name') == 'NavigationEceUsa' and o.nav_preload and o.hmi_preload:
            gen_nav(os.path.join(extra, 'NavigationEceUsa.cfg.emu'), o.nav_preload, o.hmi_preload, report)
            set_text(d, 'Path', NAV_CFG_EMU)
    xml = '<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(root, encoding='unicode') + '\n'
    open(os.path.join(extra, 'starter.cfg.emu'), 'w', newline='\n').write(xml)

    # register defaults for the sysregs stand-in: NAME=hex value, width from numbits
    regs = {}
    for line in open(SYSREGS_CFG, 'rb').read().decode('utf-8', 'replace').splitlines():
        m = re.match(r'\s*<device>\s*(.*?)\s*</device>', line)
        if not m: continue
        f = [x.strip() for x in m.group(1).split(',')]
        if len(f) < 6 or f[0] in regs: continue
        bits = int(f[3], 16); val = int(f[5], 16)
        regs[f[0]] = '%0*X' % (max(1, (bits + 3) // 4), val)
    regs['ETH_ON'] = '1'
    with open(os.path.join(extra, 'emu-sysregs.txt'), 'w', newline='\n') as f:
        f.write('# generated by tools/emu/gen_starter_cfg.py from sysregs2-nbt-B069.cfg defaults\n')
        for k in sorted(regs): f.write('%s=%s\n' % (k, regs[k]))

    hdr = ['starter.cfg.emu generated from %s' % os.path.relpath(SRC, ROOT),
           'variant 0x%X; processes discarded by the variant are not listed' % VARIANT, '']
    open(os.path.join(o.out, 'starter_cfg_report.txt'), 'w', newline='\n').write('\n'.join(hdr + report) + '\n')
    print('\n'.join(hdr + report))
    print('\n%d sysregs defaults; wrote %s' % (len(regs), extra))

if __name__ == '__main__':
    main()
