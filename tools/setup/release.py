#!/usr/bin/env python3
"""release.py OUTDIR : the two things that may be published, made from this working folder:
  OUTDIR/repo    the source repository        OUTDIR/NBTemu   the ready-to-use folder (zip it for a GitHub release)
Only files on the lists below are copied; afterwards every file is checked for BMW content, activation codes and personal data."""
import glob, hashlib, os, re, shutil, subprocess, sys, zipfile
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..')); P = lambda *a: os.path.join(ROOT, *a)
SOURCE = '''.gitignore .gitattributes .github/ISSUE_TEMPLATE/*.yml .github/workflows/*.yml CONTRIBUTING.md docs/images/*.png README.md VERSION LICENSE* NBTemu-Live.bat kombi/*.c kombi/*.h kombi/build.sh kombi/start.ps1 kombi/start.sig
emu/src/*.c emu/src/*.h emu/make_extra.sh emu/cars/f11.txt boot/stub.elf
runner/live.ps1 runner/NbtHost.cs runner/NbtUsb.cs runner/NbtReport.cs runner/NbtLive.cs runner/ui/* runner/ssh/config
tools/swfl.py tools/lzo.py tools/extract.py tools/build/build.py tools/build/ifs.py tools/build/lzo.py tools/build/img_shell.py tools/build/stub.S tools/build/stub.ld
tools/emu/gen_starter_cfg.py tools/emu/mkcoding.py tools/emu/mklive.py tools/emu/nfx.py tools/emu/shaderdb.py tools/emu/shadertable.py tools/emu/fa2profile.py
tools/dsi/mksync.py tools/mods/navsim.py tools/mods/nav_guest.sh tools/kombi/*.py tools/kombi/*.c tools/qsys/qgcc tools/qsys/start.c tools/setup/*.py tools/setup/*.c tools/setup/*.cs tests/live.sh tests/install.sh
graphics/sgl/*.c graphics/sgl/*.h graphics/sgl/*.py graphics/sgl/*.sh graphics/sgl/include/** graphics/src/*.c graphics/src/*.h'''.split()
NOT = {'graphics/sgl/sgl_shaders.c', 'runner/ui/hudtest.html'}
# text files of the boot image that are ours (in the repo) and our compiled programs (only in the ready-to-use folder)
TEXT = 'emu-mmlauncher.sh emu-net.sh emu-ram3.sh emu-nme-wrap emu-serpl011 emu-umass-delay emu-sshd_config emu-most-props.txt emu-most-sources.txt'.split()
BINS = 'emu-b64 emu-clock emu-count emu-dsi emu-ioamp emu-ioapic emu-jacinto emu-live emu-pack emu-stubdev emu-usbnet emu-libscreen.so.1 libemu-opentrace.so libemu-msgtrace.so libnvblt.so libnvgpu.so libnvrmsys.so libnvsys.so'.split()
GFX = 'libEGL.so libGLESv2_CM.so libKD.so libwal_nvidia.so'.split()

def put(src, dst): os.makedirs(os.path.dirname(dst), exist_ok=True); shutil.copyfile(src, dst)
def python(dst):
    """a small Python from the one that runs this script"""
    b = sys.base_prefix; v = 'python%d%d' % sys.version_info[:2]; os.makedirs(dst)
    for f in ('python.exe', 'python3.dll', v + '.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'LICENSE.txt'): shutil.copyfile(os.path.join(b, f), os.path.join(dst, f))
    for f in ('_ctypes.pyd', 'libffi-8.dll', 'pyexpat.pyd', '_socket.pyd', 'select.pyd', '_bz2.pyd', '_lzma.pyd', '_hashlib.pyd', 'libcrypto-3.dll', '_elementtree.pyd', 'zlib1.dll', '_zstd.pyd'):
        if os.path.exists(os.path.join(b, 'DLLs', f)): shutil.copyfile(os.path.join(b, 'DLLs', f), os.path.join(dst, f))
    skip = {'site-packages', 'test', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip', '__pycache__', 'lib2to3', 'pydoc_data', 'venv'}
    with zipfile.ZipFile(os.path.join(dst, v + '.zip'), 'w', zipfile.ZIP_DEFLATED) as z:
        for d, ds, fs in os.walk(os.path.join(b, 'Lib')):
            ds[:] = [x for x in ds if x not in skip]
            for f in fs:
                if f.endswith(('.py', '.txt')): z.write(os.path.join(d, f), os.path.relpath(os.path.join(d, f), os.path.join(b, 'Lib')))
    open(os.path.join(dst, v + '._pth'), 'w').write(v + '.zip\n.\n')

def qemu(dst, src=r'C:\Program Files\qemu'):
    """the parts of the installed QEMU that NBTemu uses: two programs, the DLLs they load, the PC firmware, the licences"""
    def imports(f):
        b = open(f, 'rb').read(); u = lambda o, n=4: int.from_bytes(b[o:o + n], 'little'); pe = u(60); opt = pe + 24; dirs = opt + (112 if u(opt, 2) == 0x20b else 96)
        sec = [(u(s + 12), max(u(s + 8), u(s + 16)), u(s + 20)) for s in (opt + u(pe + 20, 2) + 40 * i for i in range(u(pe + 6, 2)))]
        at = lambda rva: next(rva - v + r for v, n, r in sec if v <= rva < v + n)
        out = []
        for d, step, name in ((1, 20, 12), (13, 32, 4)):           # normal and delay-loaded imports
            if not u(dirs + 8 * d): continue
            p = at(u(dirs + 8 * d))
            while u(p + name): q = at(u(p + name)); out.append(b[q:b.index(0, q)].decode().lower()); p += step
        return out
    have = {f.lower(): f for f in os.listdir(src)}; todo = ['qemu-system-x86_64.exe', 'qemu-img.exe']; seen = set()
    while todo:
        f = todo.pop()
        if f not in seen: seen.add(f); todo += [d for d in imports(os.path.join(src, have[f])) if d in have]
    for f in sorted(seen) + ['copying', 'copying.lib', 'readme.rst', 'version']: put(os.path.join(src, have[f]), os.path.join(dst, have[f]))
    for f in ('bios-256k.bin', 'kvmvapic.bin', 'linuxboot_dma.bin', 'multiboot_dma.bin', 'vgabios-stdvga.bin'): put(os.path.join(src, 'share', f), os.path.join(dst, 'share', f))
    ver = open(os.path.join(src, 'VERSION')).read().strip()
    open(os.path.join(dst, 'README-NBTemu.txt'), 'w', newline='\r\n').write("""QEMU %s for Windows, reduced to the files NBTemu uses.  The files themselves are unchanged.
Taken from the Windows installer that qemu.org links to (https://qemu.weilnetz.de/w64/).

QEMU is free software under the GNU General Public License, version 2 (COPYING); some parts are under the LGPL (COPYING.LIB)
or other free licences.  Source code: these files were built from commit e470268ff446ec56728215a987ed166d5ed8fb64 of
https://github.com/stweil/qemu (QEMU %s with changes for Windows).  That source, and the official QEMU source with the
firmware sources, are next to NBTemu.zip on the GitHub release page of NBTemu.
The DLLs are libraries QEMU was built with (GLib, GTK, SDL, GnuTLS and others, from MSYS2), each under its own free licence:
https://packages.msys2.org has the licence and source of every package.

DLLs in this folder:
%s
""" % (ver, ver, '\n'.join('  ' + have[f] for f in sorted(seen) if f.endswith('.dll'))))

def code(f):
    """byte sequences of 10 bytes and more in the code of an object file, without the places the linker fills in"""
    b = open(f, 'rb').read(); u = lambda o, n=4: int.from_bytes(b[o:o + n], 'little'); sh = [[u(u(32) + 40 * i + 4 * k) for k in range(10)] for i in range(u(48, 2))]; out = []
    for i, s in enumerate(sh):
        if s[1] != 1 or not s[2] & 4: continue
        fix = {u(r[4] + 8 * k) + j for r in sh if r[1] == 9 and r[7] == i for k in range(r[5] // 8) for j in range(4)}; run = b''
        for k in range(s[5] + 1):
            if k < s[5] and k not in fix: run += b[s[4] + k:s[4] + k + 1]
            else: out += [run] if len(run) >= 10 else []; run = b''
    return out

def check(out):
    """nothing of BMW, no activation codes, no personal data"""
    bad = []; fw = {}
    for r in ('rootfs_hu', 'rootfs_cmcn', 'rootfs_speech'):
        for d, _, fs in os.walk(P('firmware', r)):
            for f in fs:
                p = os.path.join(d, f)
                try: fw.setdefault(os.path.getsize(p), []).append(p)
                except OSError: pass
    own = open(P('emu', 'cars', 'vin.txt')).read().strip() if os.path.exists(P('emu', 'cars', 'vin.txt')) else None
    words = [w for w in (own, own and own[-7:], os.environ.get('USERNAME')) if w]
    if os.path.exists(P('emu', 'cars', 'private.txt')): words += open(P('emu', 'cars', 'private.txt')).read().split()
    shaders = [open(f, encoding='latin1').read() for f in glob.glob(P('graphics', 'shaders', '*.*')) if not f.endswith('.tsv')]
    lines = {l.strip() for s in shaders for l in s.splitlines() if len(l.strip()) > 60}
    sdk = [m for f in ('crt1.o', 'crti.o', 'crtn.o') if os.path.exists(P('tools', 'qsys', 'lib', f)) for m in code(P('tools', 'qsys', 'lib', f))]      # start-up code of the QNX SDK: may not be passed on
    sha = lambda p: hashlib.sha1(open(p, 'rb').read()).digest()
    for d, _, fs in os.walk(out):
        for f in fs:
            p = os.path.join(d, f); r = os.path.relpath(p, out).replace('\\', '/'); b = open(p, 'rb').read()
            if r.startswith(('NBTemu/python/', 'NBTemu/qemu/')): continue
            if len(b) > 40 and any(sha(q) == sha(p) for q in fw.get(len(b), [])): bad.append((r, 'is a firmware file'))
            if b[:4] == b'\x7fELF' and any(m in b for m in sdk): bad.append((r, 'start-up code of the QNX SDK'))
            b = b.replace(b'[K2xan](https://github.com/K2xan)', b'')     # the author's public name, only in this form
            for w in words:
                if w.lower().encode() in b.lower() or w.encode('utf-16le') in b: bad.append((r, 'personal data'))
            for vin in set(re.findall(rb'\bWBA[A-HJ-NPR-Z0-9]{14}\b', b)) - {b'WBA00000000000000'}: bad.append((r, 'a VIN'))
            if re.search(rb'-----BEGIN [A-Z ]*PRIVATE KEY', b): bad.append((r, 'a private key'))
            if not f.endswith(('.py',)) and any(l.encode('latin1') in b for l in lines): bad.append((r, 'BMW shader text'))
            if f.lower().endswith(('.fsc', '.nfx', '.ifs', '.qcow2', '.img')) or f == 'sgl_shaders.c': bad.append((r, 'file type'))
    return bad

def main(out):
    for d in ('repo', 'NBTemu'):
        if os.path.exists(os.path.join(out, d)): sys.exit('%s exists already: choose a new folder' % os.path.join(out, d))
    files = set()
    for g in SOURCE: files |= {os.path.relpath(f, ROOT).replace('\\', '/') for f in glob.glob(P(*g.split('/')), recursive=True, include_hidden=True) if os.path.isfile(f)}
    files = sorted(f for f in files if f not in NOT and '__pycache__' not in f and not f.endswith(('.bak', '.new', '.log')))
    for top in ('repo', 'NBTemu'):
        for f in files: put(P(*f.split('/')), os.path.join(out, top, f))
        for f in TEXT: put(P('emu', 'ifs_extra', f), os.path.join(out, top, 'emu', 'prebuilt', f))
    n = os.path.join(out, 'NBTemu')
    for f in BINS: put(P('emu', 'ifs_extra', f), os.path.join(n, 'emu', 'prebuilt', f))
    for f in GFX: put(P('graphics', 'lib-public', f), os.path.join(n, 'emu', 'prebuilt', f))
    put(P('kombi', 'kombi-emu.exe'), os.path.join(n, 'kombi', 'kombi-emu.exe')); put(P('tools', 'setup', 'nbtnative.dll'), os.path.join(n, 'tools', 'setup', 'nbtnative.dll'))
    for f in glob.glob(P('runner', 'webview2', '*')): put(f, os.path.join(n, 'runner', 'webview2', os.path.basename(f)))
    python(os.path.join(n, 'python')); qemu(os.path.join(n, 'qemu'))
    subprocess.run([os.path.join(os.environ['SystemRoot'], r'Microsoft.NET\Framework64\v4.0.30319\csc.exe'), '/nologo', '/target:winexe', '/platform:x64', '/optimize', '/out:' + os.path.join(n, 'NBTemu.exe'),
                    '/r:System.Windows.Forms.dll,System.Drawing.dll', P('tools', 'setup', 'NBTemu.cs')], check=True)
    bad = check(out)
    for r, why in bad: print('NOT ALLOWED  %s: %s' % (r, why))
    print('%d source files, %s' % (len(files) + len(TEXT), 'CHECK FAILED' if bad else 'check passed')); return 1 if bad else 0

if __name__ == '__main__': sys.exit(main(os.path.abspath(sys.argv[1])))
