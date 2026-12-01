import struct,fcntl,ctypes,os,sys
IMG='/home/jey/fp/root/vendor/firmware_mnt/image'
f=open('/dev/gts7xl-qsee','rb')
def IOWR(n,sz): return (3<<30)|(sz<<16)|(ord('Q')<<8)|n
LOOKUP=IOWR(1,68); SEND=IOWR(2,32); LOAD=IOWR(3,24)
def image(name):
    mdt=open(f'{IMG}/{name}.mdt','rb').read(); data=mdt; i=0
    while os.path.exists(f'{IMG}/{name}.b{i:02d}'):
        data+=open(f'{IMG}/{name}.b{i:02d}','rb').read(); i+=1
    return mdt,data
def load(name,lib=0):
    mdt,data=image(name); buf=ctypes.create_string_buffer(data,len(data))
    a=bytearray(struct.pack('<Q4I',ctypes.addressof(buf),len(mdt),len(data),lib,0))
    try: fcntl.ioctl(f,LOAD,a); print('load',name,'ok id',struct.unpack_from('<I',a,20)[0]); return struct.unpack_from('<I',a,20)[0]
    except OSError as e: print('load',name,'failed',e); return None
def lookup(n):
    b=bytearray(struct.pack('<64sI',n.encode(),0))
    try: fcntl.ioctl(f,LOOKUP,b); return struct.unpack_from('<I',b,64)[0]
    except OSError: return None
for lib in sys.argv[1:]: load(lib,1)
aid=lookup('securefp') or load('securefp')
print('securefp id',aid)
if aid:
    for size in (64,2097472):
        req=ctypes.create_string_buffer(size); rsp=ctypes.create_string_buffer(max(size,64))
        struct.pack_into('<III',req,0,0x0c,0,0x58)
        a=struct.pack('<4I2Q',aid,size,len(rsp),0,ctypes.addressof(req),ctypes.addressof(rsp))
        try: fcntl.ioctl(f,SEND,a); print('send',size,'ok rsp',rsp.raw[:16].hex())
        except OSError as e: print('send',size,'failed',e)
