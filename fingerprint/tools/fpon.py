# Power the GW9558, pulse reset and vote the SE7 SPI clock, then hold the fd open
import fcntl,struct,time,sys
g=open("/dev/goodix_fp","rb")
IO=lambda n:(0x67<<8)|n; IOW=lambda n,s:(1<<30)|(s<<16)|(0x67<<8)|n
fcntl.ioctl(g,IO(7)); fcntl.ioctl(g,IO(2)); fcntl.ioctl(g,IOW(5,4),struct.pack("<I",25000000))
print("sensor on, SPI clock 25 MHz", flush=True)
time.sleep(float(sys.argv[1]) if len(sys.argv)>1 else 60)
