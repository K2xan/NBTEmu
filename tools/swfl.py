import struct
def records(path, raw=False):
    with open(path,'rb') as h:
        h.seek(0,2); size=h.tell(); p=10; meta=''
        while p+9<=size:
            h.seek(p); x=h.read(9)
            typ=x[0]; ln=struct.unpack_from('<I',x,3)[0]
            if typ==4:
                yield meta,p+9,ln
            else:
                body=h.read(min(ln,4096))
                if typ==2: meta=body.decode('latin1')
                if raw: yield ('#type%d '%typ)+body[:200].decode('latin1'),p+9,ln
            p+=9+ln
