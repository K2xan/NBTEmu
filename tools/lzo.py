def lzo1x(src, ip=0, end=None):
    out=bytearray(); n=len(src) if end is None else end
    def lit(k):
        nonlocal ip
        out.extend(src[ip:ip+k]); ip+=k
    def cp(mp,k):
        for _ in range(k): out.append(out[mp]); mp+=1
    def ext(t,base):
        nonlocal ip
        while src[ip]==0: t+=255; ip+=1
        t+=base+src[ip]; ip+=1; return t
    state='loop'; t=0
    if src[ip]>17:
        t=src[ip]-17; ip+=1
        if t<4: state='match_next'
        else: lit(t); state='first'
    while True:
        if ip>=n: return bytes(out)
        if state=="loop":
            t=src[ip]; ip+=1
            if t>=16: state='match'; continue
            if t==0: t=ext(0,15)
            lit(t+3); state='first'; continue
        if state=='first':
            t=src[ip]; ip+=1
            if t>=16: state='match'; continue
            mp=len(out)-(1+0x800)-(t>>2)-(src[ip]<<2); ip+=1
            cp(mp,3); state='done'; continue
        if state=='match':
            if t>=64:
                mp=len(out)-1-((t>>2)&7)-(src[ip]<<3); ip+=1
                cp(mp,(t>>5)+1)
            elif t>=32:
                t&=31
                if t==0: t=ext(0,31)
                v=src[ip]|(src[ip+1]<<8); ip+=2
                cp(len(out)-1-(v>>2),t+2)
            elif t>=16:
                mp=len(out)-((t&8)<<11); t&=7
                if t==0: t=ext(0,7)
                v=src[ip]|(src[ip+1]<<8); ip+=2
                mp-=v>>2
                if mp==len(out): return bytes(out)
                cp(mp-0x4000,t+2)
            else:
                mp=len(out)-1-(t>>2)-(src[ip]<<2); ip+=1
                cp(mp,2)
            state='done'; continue
        if state=='done':
            t=src[ip-2]&3
            if t==0: state='loop'; continue
            state='match_next'; continue
        if state=='match_next':
            lit(t); t=src[ip]; ip+=1; state='match'; continue

import struct
def unpack_blz(b):
    assert b[1:5]==b'\xe9LZO', b[:8]
    total=struct.unpack_from('<I',b,28)[0]
    p=32; out=bytearray()
    while len(out)<total:
        ul,cl=struct.unpack_from('>II',b,p); p+=8
        blk=b[p:p+cl]; p+=cl
        out+= blk if cl==ul else lzo1x(blk)
    return bytes(out), total
