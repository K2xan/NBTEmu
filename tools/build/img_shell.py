import sys,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from build import *
st,ss,orig=load_orig()
patch_startup(st,ss,512,['startup-ids02','-P'+os.environ.get('NBT_CPUS','1'),'-v','-x','-X0','-C416,88'])
F=lambda n:open(os.path.join(H,'files',n),'rb').read()
add=[('boot/lib/libz.so.2',F('libz.so.2'),0o100755),('boot/lib/libbz2.so.1',F('libbz2.so.1'),0o100755),('boot/lib/fs-dos.so',F('fs-dos.so'),0o100755),('boot/bin/ksh',F('ksh'),0o100755),('boot/bin/devb-ahci-hb',F('devb-ahci-qemu'),0o100755)]
for n in ['on','slay','sleep','mount','ls','mkqnx6fs','fdisk','cp','tar','chkqnx6fs','pipe','sloginfo']:
    pass
for n in ['on','slay','sleep','mount','ls','mkqnx6fs','fdisk','cp','tar','chkqnx6fs','pipe','sloginfo','waitfor','df']:
    if os.path.exists(os.path.join(H,'files',n)): add.append(('boot/bin/'+n,F(n),0o100755))
# extra files: every file in $NBT_EXTRA goes to /boot/bin (or /boot/lib if *.so*)
import glob
for x in sorted(glob.glob(os.path.join(os.environ.get('NBT_EXTRA','/nonexistent'),'*'))):
    n=os.path.basename(x); add.append((('boot/lib/' if '.so' in n else 'boot/bin/')+n,open(x,'rb').read(),0o100755))
ENV=['PATH=/proc/boot:/boot/bin','LD_LIBRARY_PATH=/boot/lib:/proc/boot','HOME=/','TERM=vt100']
s=Script()
s.msg('=== NBT firmware on QEMU: custom boot script ===\n')
s.run(['/boot/bin/devc-ser8250','-e','-b115200','3f8,4'],ENV,bg=True)
s.waitfor('/dev/ser1',5)
s.reopen('/dev/ser1',5)
s.run(['/boot/bin/slogger'],ENV,bg=True)
if not os.environ.get('NBT_NOPIPE'): s.run(['/boot/bin/pipe'],ENV,bg=True)
s.msg('starting shell on /dev/ser1\n')
import sys as _s
if len(_s.argv)>2:
    add.append(('boot/etc/run.sh',open(_s.argv[2],'rb').read(),0o100644))
    s.run(['/boot/bin/ksh','/boot/etc/run.sh'],ENV,session=True)
s.run(['/boot/bin/ksh','-l'],ENV,session=True)
fs=rebuild(orig,add,s.done(),drop=('boot/bin/ls',) if any(a[0]=='boot/bin/ls' for a in add) else ())
finish(st,ss,fs,sys.argv[1])
