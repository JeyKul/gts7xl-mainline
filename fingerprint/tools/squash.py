#!/usr/bin/env python3
# Join a split Qualcomm image (name.mdt + name.bNN) into one ELF, like pil-squasher.
import struct,sys,os
mdt,out=sys.argv[1],sys.argv[2]; base=mdt[:-4]
h=open(mdt,'rb').read()
assert h[:4]==b'\x7fELF' and h[4]==2
phoff,=struct.unpack_from('<Q',h,0x20); phentsize,phnum=struct.unpack_from('<HH',h,0x36)
img=bytearray()
for i in range(phnum):
    _,_,off,_,_,filesz,_,_=struct.unpack_from('<IIQQQQQQ',h,phoff+i*phentsize)
    if not filesz: continue
    seg=base+'.b%02d'%i
    d=open(seg,'rb').read() if os.path.exists(seg) else h[off:off+filesz]
    assert len(d)==filesz,(seg,len(d),filesz)
    if len(img)<off+filesz: img.extend(b'\0'*(off+filesz-len(img)))
    img[off:off+filesz]=d
open(out,'wb').write(img); print(out,len(img))
