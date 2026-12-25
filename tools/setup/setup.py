#!/usr/bin/env python3
"""NBTemu setup: builds everything the emulator needs from the user's own psdzdata folder.

  setup.py --psdz FOLDER [--language english|german|dutch|french] [--qemu qemu-system-x86_64.exe] [--keep-tar]
  setup.py --check FOLDER         is this one usable?

No BMW file comes with NBTemu and none leaves this PC: the packages are only read, the results go below the NBTemu folder.
Output for NBTemu.exe: "@STEP n total text", "@PCT 0..100", "@ERROR text", "@DONE"; everything else is log."""
import argparse, collections, ctypes, glob, hashlib, io, os, re, shutil, socket, struct, subprocess, sys, tarfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
for d in ('tools', os.path.join('tools', 'build'), os.path.join('tools', 'emu')): sys.path.insert(0, os.path.join(ROOT, d))
HU_VER, KOMBI_VER = '003_013_001', '007_000_001'
# head unit HU_NBT, in the order they go onto its disk:  (class, id, what)
HU = [('btld', '00001275', 'operating system'), ('swfl', '00001280', 'iDrive'), ('swfl', '000021d2', 'iDrive (common)'), ('swfl', '0000127f', 'system services'),
      ('swfl', '00001fa1', 'graphics'), ('swfl', '00001fa5', 'graphics'), ('swfl', '00001fab', 'graphics'), ('swfl', '00001e6b', 'media, navigation, connectivity'),
      ('swfl', '0000127d', 'speech libraries')]
KOMBI = ['000016e6', '000016e7', '000016e8']            # instrument cluster 6WB (L6), with the head-up display
KEYFILES = {'opt/hmi/bin/zipped/HmiMain3D': '43e2d674bd1c3fe4ebff343571445b95ea472b4e', 'opt/sys/bin/zipped/stage1': '7faed5e7fd23426864a7b70e437d17fb7d5c9201'}   # the emulator uses fixed addresses in these
P = lambda *a: os.path.join(ROOT, *a)
NOWIN = 0x08000000 if os.name == 'nt' else 0

class Fail(Exception): pass
def say(*a): print(*a, flush=True)
def pct(x): say('@PCT %d' % max(0, min(100, int(x))))

# ---- the psdzdata folder ----
def pkg(folder, cls, i, ver, ext='bin'): return os.path.join(folder, 'swe', cls, '%s_%s.%s.%s' % (cls, i, ext, ver))
def missing(folder):
    m = [pkg(folder, c, i, HU_VER) for c, i, _ in HU] + [pkg(folder, 'swfl', i, KOMBI_VER, e) for i in KOMBI for e in ('bin', 'xml')]
    return [os.path.basename(f) for f in m if not os.path.isfile(f)]
def resolve(folder):
    """the folder the user chose, or the psdzdata folder inside it (at most 3 levels down, e.g. when they chose ISTA); nowhere else"""
    folder = os.path.abspath(folder.strip().strip('"')); cand = [folder] + ([os.path.dirname(folder)] if os.path.basename(folder).lower() == 'swe' else [])
    level = [folder]
    for _ in range(3):
        nxt = []
        for d in level:
            try: subs = [e.path for e in os.scandir(d) if e.is_dir(follow_symlinks=False)]
            except OSError: continue
            nxt += subs[:400]
        cand += [d for d in nxt if os.path.isdir(os.path.join(d, 'swe'))]; level = [d for d in nxt if os.path.basename(d).lower() not in ('swe', 'mainseries', 'kiswb')]
        if len(level) > 4000: break
    best = None
    for c in cand:
        if not os.path.isdir(os.path.join(c, 'swe')): continue
        n = len(missing(c))
        if best is None or n < best[1]: best = (c, n)
    return best
def explain(folder):
    r = resolve(folder)
    if not r: return None, 'There is no "swe" folder in or below %s. Choose the folder named psdzdata.' % folder
    f, n = r
    if not n: return f, None
    miss = missing(f); others = []
    for c, i, _ in HU[:1]: others = sorted(x.split('.bin.')[1] for x in os.listdir(os.path.join(f, 'swe', c)) if x.startswith('%s_%s.bin.' % (c, i))) if os.path.isdir(os.path.join(f, 'swe', c)) else []
    if len(miss) == len(HU) + 2 * len(KOMBI) and not others:
        return None, 'The psdzdata in %s has none of the 15 files NBTemu needs (a "lite" psdzdata leaves them out). The README lists them; ISTA usually keeps them in PSdZ\\Data_swi\\psdzdata.' % f
    t = '%d of the needed files are missing in %s: %s.' % (len(miss), f, ', '.join(miss[:4]) + (' ...' if len(miss) > 4 else '') + '. The README lists all 15')
    if others and HU_VER not in others: t += ' It has head unit versions %s, but NBTemu needs %s: the 24-11 data has it.' % (', '.join(others), HU_VER)
    return None, t

# ---- decompression ----
_dll = None
def dll():
    global _dll
    if _dll is None: _dll = ctypes.CDLL(os.path.join(HERE, 'nbtnative.dll' if os.name == 'nt' else 'nbtnative.so'))
    return _dll
def lzo(b, size):
    o = ctypes.create_string_buffer(size); n = dll().lzo1x(b, len(b), o, size, None)
    if n < 0: raise Fail('damaged data in a package (LZO)')
    return o.raw[:n]
def nrv(mode, b, size):
    o = ctypes.create_string_buffer(size); n = dll().nrv(ord(mode), b, len(b), o, size); return o.raw[:n] if n >= 0 else None
def unzip_exe(b):
    """executables are stored as  xx E9 LZO ..., total size at 28, then blocks {u32 size, u32 packed size, data} from 32"""
    if b[1:5] != b'\xe9LZO': return b
    total, = struct.unpack_from('<I', b, 28); p = 32; out = []; n = 0
    while n < total:
        ul, cl = struct.unpack_from('>II', b, p); p += 8; blk = b[p:p + cl]; p += cl
        out.append(blk if cl == ul else lzo(blk, ul)); n += ul
    return b''.join(out)[:total]

# ---- steps ----
def extract(folder, tar_name):
    from swfl import records
    g = lambda k, m: (re.search(k + r'=([^;]*)', m) or [None, ''])[1]
    pre = '/fs/sda0/repository/istep'; dirs = {'cmcn': '00001e6b', 'speech': '0000127d'}
    total = sum(os.path.getsize(pkg(folder, c, i, HU_VER)) for c, i, _ in HU); done = 0; seen = set(); count = 0
    with tarfile.open(tar_name, 'w', format=tarfile.GNU_FORMAT) as tar:
        def add_dirs(p):
            parts = p.split('/')[:-1]
            for k in range(1, len(parts) + 1):
                d = '/'.join(parts[:k])
                if d not in seen: seen.add(d); t = tarfile.TarInfo(d); t.type = tarfile.DIRTYPE; t.mode = 0o755; tar.addfile(t)
        def flush(m, buf, out):
            nonlocal count
            tp, nm, tag = g('TargetPath', m), g('Name', m), g('Tag', m)
            if tag != 'FIL': return
            b = unzip_exe(b''.join(buf)); path = tp + nm
            if path.startswith(pre):
                rel = path[len(pre):].lstrip('/'); add_dirs(rel)
                t = tarfile.TarInfo(rel); t.size = len(b); t.mode = 0o755; tar.addfile(t, io.BytesIO(b)); dst = os.path.join(out, 'istep', *rel.split('/')); count += 1
            else: dst = os.path.join(out, '_other', *path.lstrip('/').split('/'))
            os.makedirs(os.path.dirname(dst), exist_ok=True); open(dst, 'wb').write(b)
        for c, i, what in HU:
            f = pkg(folder, c, i, HU_VER); say('  %s (%s)' % (os.path.basename(f), what))
            out = P('firmware', 'rootfs_' + next((k for k, v in dirs.items() if v == i), 'hu')); cur = None; buf = []
            with open(f, 'rb') as h:
                for m, o, l in records(f):
                    same = cur is not None and 'Append=On' in m and (g('TargetPath', m), g('Name', m)) == (g('TargetPath', cur), g('Name', cur))
                    if not same:
                        if cur is not None: flush(cur, buf, out)
                        cur = m; buf = []; pct(100 * (done + o) / total)
                    h.seek(o); buf.append(h.read(l))
            if cur is not None: flush(cur, buf, out)
            done += os.path.getsize(f)
        for d in ('var', 'fs'): add_dirs(d + '/x')
    say('  %d files' % count)
    for f, sha in KEYFILES.items():
        if hashlib.sha1(open(P('firmware', 'rootfs_hu', 'istep', *f.split('/')), 'rb').read()).hexdigest() != sha: raise Fail('%s is not the version NBTemu was made for.' % f)

def boot_tools():
    """the parts of the boot image that come from the firmware"""
    hu, cm, dst = P('firmware', 'rootfs_hu', 'istep'), P('firmware', 'rootfs_cmcn', 'istep'), P('tools', 'build', 'files'); os.makedirs(dst, exist_ok=True)
    for n in 'chkqnx6fs cp devb-ahci-hb devb-ram df fdisk ksh ls mkdosfs mkqnx6fs mount on pipe slay sleep sloginfo'.split(): shutil.copyfile(os.path.join(hu, 'bin', n), os.path.join(dst, n))
    shutil.copyfile(os.path.join(hu, 'bin', 'on'), os.path.join(dst, 'waitfor'))              # one program with several names
    shutil.copyfile(os.path.join(cm, 'bin', 'tar'), os.path.join(dst, 'tar'))
    for b, n in ((hu, 'fs-dos.so'), (hu, 'libz.so.2'), (cm, 'libbz2.so.1')): shutil.copyfile(os.path.join(b, 'lib', n), os.path.join(dst, n))
    d = bytearray(open(os.path.join(dst, 'devb-ahci-hb'), 'rb').read())
    if d[0x5de6] != 0x90: raise Fail('unexpected disk driver version')
    d[0x5de6] = 0; open(os.path.join(dst, 'devb-ahci-qemu'), 'wb').write(d)                   # the car's PCI bridge maps memory at 0x90000000, a PC at 0
    a = open(P('firmware', 'rootfs_hu', '_other', 'fs', 'sda2', 'appimage.ifs'), 'rb').read(); open(P('tools', 'build', 'appimage.ifs'), 'wb').write(a)
    p, = struct.unpack_from('<I', a, 0x20); out = []
    while True:
        n, = struct.unpack_from('>H', a, p); p += 2
        if not n: break
        out.append(lzo(a[p:p + n], 0x20000)); p += n
    open(P('tools', 'build', 'imagefs.raw'), 'wb').write(b''.join(out))

def run_py(*a, env=None):
    r = subprocess.run([sys.executable] + list(a), cwd=ROOT, env=dict(os.environ, **(env or {})), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=NOWIN)
    if r.returncode: raise Fail('%s failed:\n%s' % (os.path.basename(a[0]), r.stdout.decode('utf-8', 'replace')[-1500:]))
    return r.stdout.decode('utf-8', 'replace')

LANG = {'english': 'english_uk', 'german': 'deutsch', 'dutch': 'niederlaendisch', 'french': 'franzoesisch'}
FEAT = {'english': 'LANGUAGE_ENGLISH_UK', 'german': 'LANGUAGE_GERMAN', 'dutch': 'LANGUAGE_DUTCH', 'french': 'LANGUAGE_FRENCH'}
def configs(language):
    x = P('emu', 'ifs_extra'); os.makedirs(x, exist_ok=True); etc = P('firmware', 'rootfs_hu', 'istep')
    for f in glob.glob(P('emu', 'prebuilt', '*')): shutil.copyfile(f, os.path.join(x, os.path.basename(f)))
    order = [language] + [l for l in ('english', 'german', 'dutch') if l != language]
    sets = ['LANGUAGE_MASTER=' + LANG[language]] + ['%s=%s' % (FEAT[l], 'master' if l == language else 'list') for l in FEAT] + ['LANGUAGE_%d=%s' % (k + 1, LANG[l]) for k, l in enumerate(order[:3])]
    say(run_py(P('tools', 'emu', 'mkcoding.py'), '--profile', P('emu', 'cars', 'f11.txt'), *[y for s in sets for y in ('--set', s)], '--out', x).strip())
    run_py(P('tools', 'dsi', 'mksync.py'), '--coding', x, '--out', os.path.join(x, 'emu-syset-sync.bin'))
    t = open(os.path.join(etc, 'opt', 'sys', 'etc', 'umass-enum.cfg'), encoding='latin1', newline='').read()
    t = t.replace('mem=name=/ram/dma,', '').replace('disk=timeout=4:5:4:4@0:0:0', 'disk=timeout=20:20:20:20@0:0:0').replace('cmd_timeout=2', 'cmd_timeout=15')
    t = ''.join(l for l in t.splitlines(True) if 'type=OAP' not in l).replace('vendor=0xffff,device=0xffff,type=MSD,driver=devb-umass,', 'vendor=0xffff,device=0xffff,type=MSD,driver=/boot/bin/emu-umass-delay,')
    open(os.path.join(x, 'umass-enum.cfg.emu'), 'w', encoding='latin1', newline='').write(t)
    t = open(os.path.join(etc, 'etc', 'mcd.cfg'), encoding='latin1', newline='').read()
    if t.count('[/mnt/umass*]') != 1: raise Fail('unexpected mcd.cfg')
    open(os.path.join(x, 'mcd.cfg.emu'), 'w', encoding='latin1', newline='').write(t.replace('[/mnt/umass*]', '# the stick is announced once, as /fs/usb0\n[/fs/usbnav*]'))
    run_py(P('tools', 'emu', 'gen_starter_cfg.py'), '--hmi-autostart', '--hmi-preload', '/boot/lib/libemu-opentrace.so', '--msgtrace-procs', '2,4,39', '--preload-procs', '35,67,85,103')
    say(run_py(P('tools', 'emu', 'shaderdb.py')).strip().splitlines()[-1]); say(run_py(P('tools', 'emu', 'shadertable.py'), os.path.join(x, 'emu-shaders.tbl')).strip())
    ssh_key(x)

def ssh_key(x):
    """login key for ssh -F runner\\ssh\\config nbt, made here: every installation has its own"""
    d = P('runner', 'ssh'); os.makedirs(d, exist_ok=True); k = os.path.join(d, 'nbtemu_rsa')
    if not os.path.exists(k):
        exe = shutil.which('ssh-keygen') or os.path.join(os.environ.get('SystemRoot', 'C:\\Windows'), 'System32', 'OpenSSH', 'ssh-keygen.exe')
        if not os.path.exists(exe): say('  no ssh-keygen on this PC: SSH into the head unit is off (Windows feature "OpenSSH Client")'); return
        subprocess.run([exe, '-q', '-t', 'rsa', '-b', '2048', '-m', 'PEM', '-N', '', '-C', 'nbtemu', '-f', k], check=True, creationflags=NOWIN, stdin=subprocess.DEVNULL)
    open(os.path.join(x, 'emu-ssh-keys'), 'w', newline='\n').write('environment="LD_LIBRARY_PATH=/boot/lib:/lib:/usr/lib:/opt/sys/lib",environment="PATH=/boot/bin:/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin" ' + open(k + '.pub').read())

def make_disk(qemu, tar_name, soft=sys.getwindowsversion().build < 20348):
    """a first boot of BMW's QNX formats the head unit's hard disk and unpacks the files onto it
    soft: QEMU emulates the interrupt controller itself, see $Soft in runner/live.ps1"""
    disk, new, log, ifs = P('disk', 'nbt_sda.qcow2'), P('disk', 'new.qcow2'), P('disk', 'install.log'), P('disk', 'install.ifs')
    rel = lambda f: os.path.relpath(f, ROOT)       # QEMU splits some options at spaces and commas: only give it names inside our folder
    os.makedirs(P('disk'), exist_ok=True)
    for f in (new, log):
        if os.path.exists(f): os.remove(f)
    run_py(P('tools', 'build', 'img_shell.py'), ifs, P('tests', 'install.sh'), env={'NBT_CPUS': '1', 'NBT_TIMER': '1000000000' if soft else '100000000', 'NBT_EXTRA': P('tools', 'build', 'no-extra-files')})
    subprocess.run([os.path.join(os.path.dirname(qemu), 'qemu-img.exe'), 'create', '-q', '-f', 'qcow2', new, '3G'], check=True, creationflags=NOWIN)
    with open(tar_name, 'ab') as h: h.write(b'\0' * (-h.tell() % 1048576))
    a = [qemu, '-M', 'pc', '-cpu', 'Penryn', '-m', '512', '-display', 'none', '-no-reboot', '-accel', 'whpx,kernel-irqchip=off' if soft else 'whpx', '-kernel', os.path.join('boot', 'stub.elf'), '-initrd', rel(ifs),
         '-drive', 'file=%s,if=none,id=d0,format=qcow2,cache=unsafe' % rel(new), '-device', 'ahci,id=ahci', '-device', 'ide-hd,drive=d0,bus=ahci.0',
         '-drive', 'file=%s,if=none,id=d1,format=raw,snapshot=on' % rel(tar_name), '-device', 'ide-hd,drive=d1,bus=ahci.1', '-serial', 'file:' + rel(log), '-monitor', 'none', '-net', 'none']
    err = open(P('disk', 'qemu.txt'), 'wb'); p = subprocess.Popen(a, cwd=ROOT, stdout=err, stderr=err, stdin=subprocess.DEVNULL, creationflags=NOWIN)
    try: ctypes.windll.kernel32.SetProcessInformation(ctypes.c_void_p(int(p._handle)), 4, (ctypes.c_int * 3)(1, 5, 0), 12)     # the exact clock, see Set-ExactClock in runner/live.ps1
    except (AttributeError, OSError): pass
    size = os.path.getsize(tar_name); t0 = last = time.time(); old = 0; again = False
    try:
        while True:
            time.sleep(0.5); s = open(log, 'rb').read().decode('latin1') if os.path.exists(log) else ''
            now = os.path.getsize(new) if os.path.exists(new) else 0; pct(min(97, 100 * now / size))
            if 'INSTALL_DONE' in s: break
            if 'INSTALL_FAILED' in s: raise Fail('the head unit disk could not be made:\n' + s[-800:])
            if p.poll() is not None:
                e = open(P('disk', 'qemu.txt'), 'rb').read().decode('latin1')[-600:].strip()
                if not soft and 'nested virtualization' in e: again = True; break       # Windows 11 21H2
                raise Fail('QEMU stopped: ' + e + ('\nIs the Windows feature "Windows Hypervisor Platform" on?' if 'WHP' in e.upper() else ''))
            if now != old: old = now; last = time.time()
            if time.time() - last > 120 or time.time() - t0 > 1800: raise Fail('no progress while making the head unit disk:\n' + s[-800:])
    finally:
        if p.poll() is None: p.kill()
        p.wait(); err.close()
    if again: say('  Windows cannot do nested virtualization: trying without'); return make_disk(qemu, tar_name, True)
    if os.path.exists(P('disk', 'mods.qcow2')): os.replace(P('disk', 'mods.qcow2'), P('disk', 'mods-old.qcow2'))   # belongs to the old disk
    for n in range(20):
        try: os.replace(new, disk); break
        except PermissionError:                    # something still reads it, such as a virus scanner
            if n == 19: raise
            time.sleep(0.5)
    os.remove(ifs)

def cluster(folder):
    d = P('kombi', 'data'); os.makedirs(d, exist_ok=True); maps = []; shutil.copyfile(P('kombi', 'start.sig'), os.path.join(d, 'start.sig'))
    for n, i in enumerate(KOMBI):
        b = open(pkg(folder, 'swfl', i, KOMBI_VER), 'rb').read(); x = open(pkg(folder, 'swfl', i, KOMBI_VER, 'xml'), encoding='utf-8', errors='replace').read(); segs = []; mode = None
        for s in re.findall(r'<FLASH-SEGMENT\b.*?</FLASH-SEGMENT>', x, re.S):
            g = lambda k: int(re.search('<%s>([0-9A-Fa-f]+)' % k, s).group(1), 16)
            a, e, ta, te = g('SOURCE-START-ADDRESS'), g('SOURCE-END-ADDRESS') + 1, g('TARGET-START-ADDRESS'), g('TARGET-END-ADDRESS') + 1; r = b[a:e]
            if 'COMPRESSION-STATUS="COMPRESSED"' in s:
                for m in ([mode] if mode else 'bde'):
                    r = nrv(m, b[a:e], te - ta)
                    if r is not None and len(r) == te - ta: mode = m; break
            if r is None or len(r) != te - ta: raise Fail('cannot unpack the cluster package swfl_%s' % i)
            segs.append((ta, r))
        base = min(s[0] for s in segs); img = bytearray(b'\xff' * (max(a + len(r) for a, r in segs) - base))
        for a, r in segs: img[a - base:a - base + len(r)] = r
        name = 'swfl_%s_%08x.img' % (i, base); open(os.path.join(d, name), 'wb').write(img); maps.append('%08x=%s' % (base, name)); pct(20 * (n + 1))
    ram = os.path.join(d, 'ram.tmp')       # the cluster's own symbol table appears in its memory while it starts
    subprocess.run([P('kombi', 'kombi-emu.exe'), '-n', '60', '-d', '80000000:4000000:ram.tmp'] + sorted(maps), cwd=d, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300, creationflags=NOWIN)
    if not os.path.exists(ram): raise Fail('the cluster software did not start')
    pct(70); run_py(P('tools', 'kombi', 'syms.py'), ram, os.path.join(d, 'syms.tmp')); os.remove(ram)
    l = [s for s in open(os.path.join(d, 'syms.tmp')) if s >= '8']; open(os.path.join(d, 'syms.txt'), 'w').writelines(l); os.remove(os.path.join(d, 'syms.tmp')); say('  %d symbols' % len(l))
    if len(l) < 10000: raise Fail('unexpected cluster software')

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--psdz'); ap.add_argument('--check'); ap.add_argument('--language', choices=list(LANG), default='english')
    ap.add_argument('--qemu', default=next((q for q in (P('qemu', 'qemu-system-x86_64.exe'), r'C:\Program Files\qemu\qemu-system-x86_64.exe') if os.path.exists(q)), P('qemu', 'qemu-system-x86_64.exe'))); ap.add_argument('--keep-tar', action='store_true'); ap.add_argument('--only', help='steps to run, e.g. 3,4'); o = ap.parse_args()
    if o.check:
        f, e = explain(o.check); say(f if f else '@ERROR ' + e); return 0 if f else 1
    if not o.psdz: ap.error('--psdz FOLDER is needed')
    try:
        f, e = explain(o.psdz)
        if e: raise Fail(e)
        if not os.path.exists(o.qemu): raise Fail('QEMU is missing (%s): unpack the whole zip.' % o.qemu)
        free = shutil.disk_usage(ROOT).free
        if free < 5e9: raise Fail('5 GB of free disk space is needed, there are %.1f GB.' % (free / 1e9))
        say('psdzdata: ' + f); tar = P('disk', 'install.tar'); os.makedirs(P('disk'), exist_ok=True)
        ready = P('runner', 'live', 'setup.ok')
        if os.path.exists(ready): os.remove(ready)
        steps = [('Unpacking the head unit software', lambda: extract(f, tar)), ('Preparing the boot files', boot_tools), ('Coding and settings', lambda: configs(o.language)),
                 ('Making the head unit disk', lambda: make_disk(o.qemu, tar)), ('Instrument cluster and head-up display', lambda: cluster(f)),
                 ('Building the boot image', lambda: say(run_py(P('tools', 'emu', 'mklive.py')).strip()))]
        only = {int(x) for x in o.only.split(',')} if o.only else None
        for n, (text, fn) in enumerate(steps, 1):
            if only and n not in only: continue
            say('@STEP %d %d %s' % (n, len(steps), text)); t = time.time(); pct(0); fn(); pct(100); say('  %.0f s' % (time.time() - t))
        if os.path.exists(tar) and not o.keep_tar and not only: os.remove(tar)
        open(ready, 'w').write('%s\n%s\n' % (HU_VER, KOMBI_VER)); say('@DONE'); return 0
    except Fail as e: say('@ERROR ' + str(e).replace('\n', ' | ')); return 1
    except (OSError, subprocess.SubprocessError) as e: say('@ERROR %s: %s' % (type(e).__name__, e)); return 1

if __name__ == '__main__': sys.exit(main())
