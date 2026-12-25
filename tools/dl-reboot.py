#!/usr/bin/env python3
# Reboot a Samsung device out of download mode (Odin protocol, as heimdall does it):
# ODIN/LOKE handshake, begin session, end session, reboot. Needs pyusb.
import struct, sys, usb.core, usb.util

dev = usb.core.find(idVendor=0x04e8, idProduct=0x685d)
if dev is None:
    sys.exit('no device in download mode')
cfg = dev.get_active_configuration()
intf = next(i for i in cfg if i.bInterfaceClass == 0x0a)  # CDC data
for i in cfg:
    if dev.is_kernel_driver_active(i.bInterfaceNumber):
        dev.detach_kernel_driver(i.bInterfaceNumber)
usb.util.claim_interface(dev, intf.bInterfaceNumber)
ep_out = next(e for e in intf if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT)
ep_in = next(e for e in intf if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_IN)

def packet(kind, req):
    return struct.pack('<II', kind, req).ljust(1024, b'\0')

def xfer(data, rsp=8):
    ep_out.write(data, timeout=3000)
    return bytes(ep_in.read(64, timeout=3000))[:rsp]

ep_out.write(b'ODIN', timeout=3000)
hs = bytes(ep_in.read(64, timeout=3000))
print('handshake', hs[:4])
if hs[:4] != b'LOKE':
    sys.exit('no LOKE')
print('begin session', xfer(packet(0x64, 0)).hex())
print('end session', xfer(packet(0x67, 0)).hex())
try:
    print('reboot', xfer(packet(0x67, 1)).hex())
except usb.core.USBError as e:
    print('reboot sent (device left:', e, ')')
