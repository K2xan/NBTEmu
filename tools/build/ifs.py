# Minimal QNX 6.5 IFS (x86, little endian) parser/patcher for uncompressed imagefs.
import struct
S_IFMT=0o170000; S_IFDIR=0o040000; S_IFREG=0o100000; S_IFLNK=0o120000
class IFS:
    def __init__(self, fs):
        self.fs=bytearray(fs)
        h=self.fs
        assert h[:7]==b'imagefs'
        self.flags=h[7]
        self.image_size,self.hdr_dir_size,self.dir_offset=struct.unpack_from('<III',h,8)
        self.boot_ino=struct.unpack_from('<4I',h,20); self.script_ino=struct.unpack_from('<I',h,36)[0]
        self.ents=[]; p=self.dir_offset
        while True:
            size=struct.unpack_from('<H',h,p)[0]
            if size==0: break
            ext,ino,mode,gid,uid,mtime=struct.unpack_from('<HIIIII',h,p+2)
            e=dict(pos=p,size=size,ino=ino,mode=mode)
            t=mode&S_IFMT
            if t==S_IFREG:
                e['off'],e['len']=struct.unpack_from('<II',h,p+24); nm=p+32
            elif t==S_IFLNK:
                so,sl=struct.unpack_from('<HH',h,p+24); nm=p+28
                e['target']=h[nm+so:nm+so+sl].decode()
            else: nm=p+24
            e['path']=h[nm:h.index(b'\0',nm)].decode()
            self.ents.append(e); p+=size
    def find(self,path): return next(e for e in self.ents if e['path']==path)
    def data(self,path):
        e=self.find(path); return bytes(self.fs[e['off']:e['off']+e['len']])
    def replace(self,path,blob,maxlen=None):
        e=self.find(path)
        # capacity = up to next file start
        nxt=min([x['off'] for x in self.ents if 'off' in x and x['off']>e['off']]+[self.trailer_pos()])
        cap=nxt-e['off']
        assert len(blob)<=cap, f'{path}: {len(blob):#x} > capacity {cap:#x}'
        self.fs[e['off']:e['off']+len(blob)]=blob
        self.fs[e['off']+len(blob):nxt]=bytes(nxt-e['off']-len(blob))
        struct.pack_into('<I',self.fs,e['pos']+28,len(blob)); e['len']=len(blob)
    def trailer_pos(self): return self.image_size-4
    def fix_checksum(self):
        t=self.trailer_pos(); struct.pack_into('<I',self.fs,t,0)
        s=sum(struct.unpack_from('<%dI'%(len(self.fs[:t])//4),self.fs,0))&0xffffffff
        struct.pack_into('<I',self.fs,t,(-s)&0xffffffff)

# ---- rebuild support ----
def pad4(b): return b+bytes((-len(b))%4)
def dirent_file(ino,mode,off,ln,path,mtime=0):
    p=pad4(path.encode()+b'\0'); size=32+len(p)
    return struct.pack('<HHIIIIIII',size,0,ino,mode,0,0,mtime,off,ln)+p
def dirent_dir(ino,mode,path):
    p=pad4(path.encode()+b'\0'); return struct.pack('<HHIIIII',24+len(p),0,ino,mode,0,0,0)+p
def dirent_link(ino,mode,path,target):
    a=path.encode()+b'\0'; t=target.encode()+b'\0'; body=pad4(a+t)
    return struct.pack('<HHIIIIIHH',28+len(body),0,ino,mode,0,0,0,len(a),len(t)-1)+body

class Script:
    def __init__(self): self.b=b''
    def _rec(self,typ,body):
        r=pad4(bytes(4)+body); n=len(r)
        self.b+=bytes([n&0xff,(n>>8)&0xff,typ,0])+r[4:]
    def msg(self,s): self._rec(3,s.encode()+b'\0')
    def run(self,argv,env=(),bg=False,prio=0,policy=0,session=False):
        flags=(0x20 if bg else 0)|(0x02 if session else 0)
        if prio: flags|=0x04
        body=bytes([0,flags,0,0,policy,prio,len(argv),len(env)])
        body+=b''.join(a.encode()+b'\0' for a in [argv[0]]+list(argv)+list(env)) if False else (argv[0].encode()+b'\0'+b''.join(a.encode()+b'\0' for a in argv)+b''.join(e.encode()+b'\0' for e in env))
        self._rec(0,body)
    def waitfor(self,path,secs=10):
        n=secs*10; self._rec(1,bytes([n&0xff,n>>8])+path.encode()+b'\0')
    def reopen(self,path,secs=10):
        n=secs*10; self._rec(2,bytes([n&0xff,n>>8])+path.encode()+b'\0')
    def symlink(self,src,dst): self._rec(4,src.encode()+b'\0'+dst.encode()+b'\0')
    def done(self): return self.b+bytes(4)

def rebuild(orig, add_files, script_bytes, drop=()):
    """orig: IFS; add_files: list of (path, data, mode). Keeps original file data in place."""
    fs=bytearray(orig.fs[:orig.trailer_pos()])
    ents=[]; ino_next=0x100
    newdata={}
    for p,data,mode in add_files:
        fs+=bytes((-len(fs))%0x1000); off=len(fs); fs+=data
        newdata[p]=(off,len(data),mode)
    # script as new file
    fs+=bytes((-len(fs))%4); soff=len(fs); fs+=script_bytes
    dirb=b''
    seen=set()
    for e in orig.ents:
        if e['path'] in drop or e['path'] in newdata: continue
        t=e['mode']&S_IFMT
        if e['ino']==orig.script_ino:
            dirb+=dirent_file(e['ino'],e['mode'],soff,len(script_bytes),e['path'])
        elif t==S_IFREG: dirb+=dirent_file(e['ino'],e['mode'],e['off'],e['len'],e['path'])
        elif t==S_IFLNK: dirb+=dirent_link(e['ino'],e['mode'],e['path'],e['target'])
        else: dirb+=dirent_dir(e['ino'],e['mode'],e['path'])
    for p,(off,ln,mode) in newdata.items():
        dirb+=dirent_file(ino_next,mode,off,ln,p); ino_next+=1
    dirb+=bytes(4)
    fs+=bytes((-len(fs))%4); doff=len(fs); fs+=dirb
    hdr_dir_size=len(fs)
    fs+=bytes(4)  # trailer
    struct.pack_into('<III',fs,8,len(fs),hdr_dir_size,doff)
    t=len(fs)-4; s=sum(struct.unpack_from('<%dI'%(t//4),fs,0))&0xffffffff
    struct.pack_into('<I',fs,t,(-s)&0xffffffff)
    return bytes(fs)
