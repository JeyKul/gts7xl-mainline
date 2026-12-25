#!/usr/bin/env python3
# Tiny client for gts7xl-fpbridge: fpb.py ENROLL|VERIFY|LIST|DELETE <fid>; prints replies until done
import socket, sys
s = socket.socket(socket.AF_UNIX); s.connect('/run/gts7xl-fp/bridge.sock')
s.sendall((' '.join(sys.argv[1:]) + '\n').encode())
f = s.makefile('r')
for line in f:
    print(line.strip(), flush=True)
    if line.split()[0] in ('ENROLLED', 'MATCH', 'NOMATCH', 'LIST', 'DELETED', 'ERROR', 'OK'):
        break
