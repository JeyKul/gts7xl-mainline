exec(open("/home/jey/fp/legacy-load.py").read().split("for lib in")[0])
LST=(1<<30)|(4<<16)|(ord("Q")<<8)|5
for lid,kb in [(0xa,1024),(0xb,64),(0x1100,64),(0x2000,1024),(0x3000,64),(0x4000,64),(0x7000,1024),(0x9000,64),(0xb000,64),(0xc000,64)]:
    fcntl.ioctl(f,LST,struct.pack("<I",(kb<<16)|lid))
g=open("/dev/goodix_fp","rb")
IO=lambda n:(0x67<<8)|n; IOW=lambda n,s:(1<<30)|(s<<16)|(0x67<<8)|n
fcntl.ioctl(g,IO(7)); fcntl.ioctl(g,IO(2)); fcntl.ioctl(g,IOW(5,4),struct.pack("<I",25000000))
print("listeners + sensor on")
import sys
for n in sys.argv[1:]:
    if n in ("cmnlib","cmnlib64"): load(n,1)
    else: load(n)
