# Rebuild NBT file tree from SWFL containers. Resumable; time-budgeted.
import sys,os,re,json,time,struct
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from swfl import records
from lzo import unpack_blz
SW, OUT = sys.argv[1], sys.argv[2]; IDS=sys.argv[3].split(','); BUDGET=float(sys.argv[4]) if len(sys.argv)>4 else 150
PFX='/fs/sda0/repository/istep'
g=lambda k,m:(re.search(k+r'=([^;]*)',m) or [None,''])[1]
state_f=os.path.join(OUT,'_extract_state.json')
st=json.load(open(state_f)) if os.path.exists(state_f) else {}
t0=time.time()
def latest(i):
    c,i=(i.split(':') if ':' in i else ('swfl',i))
    vs=[c+'/'+f for f in os.listdir(os.path.join(SW,c)) if f.startswith('%s_%s.bin.'%(c,i))]
    return max(vs, key=lambda f:tuple(map(int,f.split('.bin.')[1].split('_'))))
def target(m):
    tp,nm,tag=g('TargetPath',m),g('Name',m),g('Tag',m)
    if tag=='FIL' and tp.startswith(PFX): return 'istep'+tp[len(PFX):]+nm
    if tag=='FIL': return '_other'+tp+nm
    return '_flash/%s_%s.bin'%(tag,nm or 'noname')
def flush(path,buf):
    full=os.path.join(OUT,path); os.makedirs(os.path.dirname(full),exist_ok=True)
    b=bytes(buf)
    if b[1:5]==b'\xe9LZO':
        try: b,_=unpack_blz(b); b=b[:_]
        except Exception as e: print('LZO FAIL',path,e); full+='.lzo_failed'
    open(full,'wb').write(b)
for i in IDS:
    f=latest(i); key=f
    if st.get(key)=='done': continue
    skip=st.get(key,0)  # record index to resume from
    print('==',f,'from rec',skip,flush=True)
    cur=None; buf=bytearray(); n=0
    with open(os.path.join(SW,f),'rb') as h:
        for m,o,l in records(os.path.join(SW,f)):
            n+=1
            if n<=skip: continue
            app='Append=On' in m and cur is not None and target(m)==target(cur)
            if not app:
                if cur is not None and buf: flush(target(cur),buf)
                if time.time()-t0>BUDGET:
                    st[key]=n-1; json.dump(st,open(state_f,'w')); print('PAUSE',f,n-1); sys.exit(2)
                cur=m; buf=bytearray()
            h.seek(o); buf+=h.read(l)
    if cur is not None: flush(target(cur),buf)
    st[key]='done'; json.dump(st,open(state_f,'w')); print('done',f,n,'records',flush=True)
print('ALL DONE')
