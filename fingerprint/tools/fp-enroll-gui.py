#!/usr/bin/env python3
# Enroll a finger with Samsung's stack: a white spot over the under-display sensor
# at full brightness, touch down/up forwarded to the HAL as request(22, 2/1)
# ("sensor area lit at HBM" / "finger lifted"), as stock SystemUI does.
# Run in the GNOME session as the desktop user; the HAL runs as root in the chroot.
import os, subprocess, sys, threading, time
import gi
gi.require_version('Gtk', '4.0')
from gi.repository import Gtk, GLib, Gdk

PIN = os.environ.get('FP_PIN', '1234')
MODE = os.environ.get('FP_MODE', 'enroll')   # enroll | auth
HAL = ['sudo', '-n', 'env', 'LD_PRELOAD=libgts7xlprop.so',
       'LD_LIBRARY_PATH=/vendor/lib64:/vndk:/system/lib64',
       'chroot', '/var/lib/gts7xl-fp/root', '/fp-hal']
BL = '/sys/class/backlight/ae94000.dsi.0/brightness'
MM = 2800 / 267.0          # panel pixels per mm (12.4" diagonal, 2800x1752)
SPOT_Y_MM, SPOT_D_MM = 13.3, 9.1   # sensor centre above the bottom edge, diameter
SPOT_FILE = os.path.expanduser('~/.config/gts7xl-fp-spot')   # placed by touch, as x y fractions


def sudo_write(path, value):
    subprocess.run(['sudo', '-n', 'sh', '-c', f'echo {value} > {path}'], check=False)


class Enroll(Gtk.ApplicationWindow):
    def __init__(self, app):
        super().__init__(application=app, title='Fingerprint')
        self.fullscreen()
        self.remaining = None
        self.status = 'Starting...'
        self.down = False
        self.area = Gtk.DrawingArea()
        self.area.set_draw_func(self.draw)
        self.set_child(self.area)
        g = Gtk.GestureClick(button=0)
        g.connect('pressed', self.pressed)
        g.connect('released', self.released)
        self.area.add_controller(g)
        self.old_bl = open(BL).read().strip()
        self.hal = subprocess.Popen(HAL, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, bufsize=1)
        threading.Thread(target=self.reader, daemon=True).start()
        # The gatekeeper handle does not survive a reboot here: enroll the PIN, then verify it
        cmds = ('group 0 /data/vendor/biometrics', 'preenroll', f'gkenroll {PIN}', f'gkverify {PIN}',
                'enroll 0 300') if MODE == 'enroll' else ('group 0 /data/vendor/biometrics', 'auth 0 0')
        for c in cmds:
            self.send(c)
            time.sleep(0.3)
        self.connect('close-request', self.quit)

    def send(self, line):
        try:
            self.hal.stdin.write(line + '\n')
            self.hal.stdin.flush()
        except BrokenPipeError:
            pass

    def spot(self, w, h):
        # Panel pixels to widget pixels: the window covers the panel
        s = w / 2800.0
        r = SPOT_D_MM * MM * s / 2
        try:
            fx, fy = map(float, open(SPOT_FILE).read().split())
            return fx * w, fy * h, r
        except (OSError, ValueError):
            return w / 2, h - SPOT_Y_MM * MM * s, r

    def draw(self, area, cr, w, h, *_):
        cr.set_source_rgb(0, 0, 0)
        cr.paint()
        x, y, r = self.spot(w, h)
        cr.set_source_rgb(1, 1, 1) if self.down else cr.set_source_rgb(0.35, 0.35, 0.35)
        cr.arc(x, y, r * (1.6 if self.down else 1.0), 0, 6.2832)
        cr.fill()
        cr.set_source_rgb(0.9, 0.9, 0.9)
        cr.select_font_face('Sans')
        cr.set_font_size(36)
        txt = self.status if self.remaining is None else f'{self.status}   {100 - self.remaining}%'
        ext = cr.text_extents(txt)
        cr.move_to((w - ext.width) / 2, h * 0.35)
        cr.show_text(txt)

    def pressed(self, g, n, px, py):
        w, h = self.area.get_width(), self.area.get_height()
        x, y, r = self.spot(w, h)
        if (px - x) ** 2 + (py - y) ** 2 > (r * 4) ** 2:
            # A touch away from the spot moves it there: place it over the sensor
            os.makedirs(os.path.dirname(SPOT_FILE), exist_ok=True)
            open(SPOT_FILE, 'w').write(f'{px / w} {py / h}\n')
            self.status = 'Spot moved: touch it to scan'
            self.area.queue_draw()
            return
        self.down = True
        sudo_write(BL, 2047)
        self.area.queue_draw()
        # Like SystemUI: tell the HAL once the spot is on screen
        GLib.timeout_add(90, lambda: (self.send('req 22 2'), False)[1])

    def released(self, g, n, px, py):
        if not self.down:
            return
        self.down = False
        self.area.queue_draw()
        self.send('req 22 1')

    def reader(self):
        for line in self.hal.stdout:
            line = line.strip()
            print(line, flush=True)
            p = line.split()
            if len(p) >= 5 and p[0] == 'msg' and p[1] == '3':
                self.remaining = int(p[4], 16)
                self.status = 'Lift and place your finger again' if self.remaining else 'Enrolled!'
                if not self.remaining:
                    self.send('postenroll')
            elif len(p) >= 3 and p[0] == 'msg' and p[1] == '1':
                code = int(p[2], 16)
                if code == 0x2716 or code == 5:
                    self.status = 'Press a bit longer / cover the spot'
            elif len(p) >= 4 and p[0] == 'msg' and p[1] == '5':
                # FINGERPRINT_AUTHENTICATED: finger id 0 = no match
                fid = int(p[3], 16)
                self.status = f'Recognized: finger {fid}' if fid else 'Not recognized, try again'
                if MODE == 'auth':
                    self.send('auth 0 0')
            elif len(p) >= 3 and p[0] == 'msg' and p[1] == '-1':
                self.status = f'Error {int(p[2], 16)}'
            elif line.startswith('ready'):
                self.status = 'Touch the spot (touch elsewhere to move it over the sensor)'
            GLib.idle_add(self.area.queue_draw)

    def quit(self, *_):
        self.send('cancel')
        self.send('quit')
        sudo_write(BL, self.old_bl)
        return False


app = Gtk.Application(application_id='org.gts7xl.FpEnroll')
app.connect('activate', lambda a: Enroll(a).present())
app.run(sys.argv[:1])
