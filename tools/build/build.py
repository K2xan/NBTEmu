import struct,sys,os
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from ifs import IFS,Script,rebuild
from lzo import lzo1x
H=os.path.dirname(os.path.abspath(__file__))
def load_orig():
    d=open(os.path.join(H,'appimage.ifs'),'rb').read()
    ss=struct.unpack_from('<I',d,0x20)[0]
    raw=open(os.path.join(H,'imagefs.raw'),'rb').read()
    return bytearray(d[:ss]),ss,IFS(raw)
def patch_startup(st,ss,ram_mb,args):
    off=st.index(b'startup-ids02\0')-8
    size=struct.unpack_from('<H',st,off)[0]
    blob=b''.join(a.encode()+b'\0' for a in args); assert len(blob)<=size-8
    st[off+2]=len(args); st[off+8:off+size]=blob.ljust(size-8,b'\0')
    ents=[(0x0,0x9f000),(0x100000,ram_mb*0x100000-0x100000)]
    rec=struct.pack('<HH',0x8004,4+8*len(ents))+b''.join(struct.pack('<II',a,s) for a,s in ents)
    st[0x40:0x40+len(rec)]=rec
    assert struct.unpack_from('<I',st,0x19160)[0] in (0x81008086,0x12378086)
    struct.pack_into('<II',st,0x19160,0x12378086,0)
    # clocks of the processor's timer and of its cycle counter, in Hz (the NBT has 99750000 and 1600000000): Windows' virtual timer runs
    # at 200 MHz; runner/live.ps1 (Set-Clocks) enters the values of the PC at every start.  Half of it = time runs twice as fast while
    # starting; tests/live.sh sets it right afterwards (emu/src/emu-clock.c)
    code=bytes.fromhex('c705709b2100')+struct.pack('<I',int(os.environ.get('NBT_TIMER','100000000')))+bytes.fromhex('c705109c2100')+struct.pack('<I',1600000000)+b'\xc3'
    st[0x19d0:0x19d0+len(code)]=code
def finish(st,ss,fs,out):
    st[6]&=~0x1c   # no compression
    struct.pack_into('<I',st,0x1c,ss+len(fs))   # ram_size
    struct.pack_into('<I',st,0x24,ss+len(fs))   # stored_size
    struct.pack_into('<I',st,0x2c,len(fs))      # imagefs_size
    struct.pack_into('<I',st,ss-4,0)
    s=sum(struct.unpack_from('<%dI'%(ss//4),st,0))&0xffffffff
    struct.pack_into('<I',st,ss-4,(-s)&0xffffffff)
    open(out,'wb').write(bytes(st)+fs); print('wrote',out,hex(ss+len(fs)))
