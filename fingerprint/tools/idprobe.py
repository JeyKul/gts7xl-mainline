import socket,struct,fcntl,ctypes,time
s=socket.socket(socket.AF_UNIX); s.connect('/run/gts7xl-fp/qseecom.sock')
n=b'securefp'; s.sendall(struct.pack('<4I',1,0,4194624,len(n))+n)
print('qtee start',struct.unpack('<iII',s.recv(12)))
f=open('/dev/gts7xl-qsee','rb'); SEND=(3<<30)|(32<<16)|(ord('Q')<<8)|2
for aid in range(10,25):
    req=ctypes.create_string_buffer(64); rsp=ctypes.create_string_buffer(64)
    struct.pack_into('<II',req,0,0x10,0x11)
    a=struct.pack('<4I2Q',aid,64,64,0,ctypes.addressof(req),ctypes.addressof(rsp))
    try: fcntl.ioctl(f,SEND,a); print(aid,'ANSWER rsp',rsp.raw[:16].hex())
    except OSError as e: print(aid,e.strerror)
