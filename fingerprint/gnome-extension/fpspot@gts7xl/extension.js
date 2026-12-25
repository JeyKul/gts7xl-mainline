// SPDX-License-Identifier: MIT
// Samsung's SystemUI part for the Galaxy Tab S7+'s optical under-display sensor,
// while gts7xl-fpbridge runs an enroll or verify (also on the lock screen):
//  - a ring shows the sensor (above the charging port; placed from its panel
//    position and the current screen rotation),
//  - touches on it are kept from the apps underneath and reported to the bridge,
//  - while the finger is down, everything else is masked dark and the sensor
//    area is pure white; the bridge raises the panel to full brightness and then
//    has the HAL capture.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const EVENTS = '/run/gts7xl-fp/events.sock';
// Panel in its native orientation (transform 0): 2800x1752, sensor centre at
// 13.3 mm from the charging-port edge, vertically centred (stock DT position).
const PANEL_W = 2800, PANEL_H = 1752, PX_PER_MM = 2800 / 267;
const SENSOR_X = PANEL_W - 13.3 * PX_PER_MM, SENSOR_Y = PANEL_H / 2, SENSOR_D = 9.1 * PX_PER_MM;
const ZONE = 1.6;               // touch zone radius, in sensor diameters

export default class FpSpot extends Extension {
    enable() {
        this._mask = new St.Widget({reactive: false, visible: false, style: 'background-color: rgba(0,0,0,0.85);'});
        this._spot = new St.Widget({reactive: false, visible: false});
        Main.uiGroup.add_child(this._mask);
        Main.uiGroup.add_child(this._spot);
        this._active = false;
        this._seq = null;
        this._transform = 0;
        this._scale = 2;
        this._cancel = new Gio.Cancellable();
        this._touchId = global.stage.connect('captured-event', (a, ev) => this._touch(ev));
        this._monId = Main.layoutManager.connect('monitors-changed', () => this._readTransform());
        // On the lock screen a grab keeps touches from the stage: the bridge then
        // watches the touchscreen itself and reports FINGER DOWN/UP
        this._modeId = Main.sessionMode.connect('updated', () => this._sendPassive());
        this._readTransform();
        this._connect();
    }

    disable() {
        global.stage.disconnect(this._touchId);
        Main.layoutManager.disconnect(this._monId);
        Main.sessionMode.disconnect(this._modeId);
        this._cancel.cancel();
        if (this._retry)
            GLib.source_remove(this._retry);
        this._retry = 0;
        this._conn?.close(null);
        this._conn = null;
        this._mask.destroy();
        this._spot.destroy();
        this._mask = this._spot = null;
    }

    // The builtin panel's transform and scale, from Mutter's display configuration
    _readTransform() {
        Gio.DBus.session.call('org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig',
            'org.gnome.Mutter.DisplayConfig', 'GetCurrentState', null, null,
            Gio.DBusCallFlags.NONE, -1, this._cancel, (c, res) => {
                try {
                    const [, , logical] = c.call_finish(res).recursiveUnpack();
                    for (const [, , scale, transform, primary, mons] of logical) {
                        if (mons.some(m => m[0].startsWith('DSI')) || primary) {
                            this._transform = transform;
                            this._scale = scale;
                        }
                    }
                } catch (e) {
                    console.warn(`fpspot: display state: ${e}`);
                }
            });
    }

    // Sensor centre and diameter in stage (logical) coordinates
    _sensor() {
        const m = Main.layoutManager.primaryMonitor;
        let x, y;
        switch (this._transform & 3) {
        // Mutter's 90 turns the content counterclockwise: the port ends up at the bottom
        case 1: x = PANEL_H - SENSOR_Y; y = SENSOR_X; break;            // 90
        case 2: x = PANEL_W - SENSOR_X; y = PANEL_H - SENSOR_Y; break;  // 180
        case 3: x = SENSOR_Y; y = PANEL_W - SENSOR_X; break;            // 270
        default: x = SENSOR_X; y = SENSOR_Y;
        }
        return [m.x + x / this._scale, m.y + y / this._scale, SENSOR_D / this._scale];
    }

    _ring() {
        const [x, y, d0] = this._sensor();
        // A small fixed square over the sensor itself: where to put the finger
        const d = Math.round(d0);
        this._spot.set_size(d, d);
        this._spot.set_position(Math.round(x - d / 2), Math.round(y - d / 2));
        this._spot.style = 'background-color: rgba(255,255,255,0.10); border: 2px solid rgba(255,255,255,0.85); border-radius: 4px;';
        this._mask.hide();
        this._raise();
        this._spot.show();
    }

    _lit() {
        // Lit area fixed on the sensor, not on the finger
        const m = Main.layoutManager.primaryMonitor;
        const [x, y, d0] = this._sensor();
        const d = Math.round(d0 * 2.2);
        this._mask.set_position(m.x, m.y);
        this._mask.set_size(m.width, m.height);
        this._spot.set_size(d, d);
        this._spot.set_position(Math.round(x - d / 2), Math.round(y - d / 2));
        this._spot.style = `background-color: white; border-radius: ${d / 2}px;`;
        this._mask.show();
        this._spot.show();
        this._raise();
    }

    _raise() {
        const p = this._spot.get_parent();
        p?.set_child_above_sibling(this._mask, null);
        p?.set_child_above_sibling(this._spot, null);
    }

    _send(line) {
        try {
            this._conn?.get_output_stream().write_all(`${line}\n`, null);
        } catch {}
    }

    _sendPassive() {
        this._send(Main.sessionMode.isLocked ? 'PASSIVE 1' : 'PASSIVE 0');
    }

    _touch(ev) {
        if (!this._active)
            return Clutter.EVENT_PROPAGATE;
        const t = ev.type();
        if (t === Clutter.EventType.TOUCH_BEGIN || t === Clutter.EventType.BUTTON_PRESS) {
            const [x, y] = ev.get_coords();
            const [sx, sy, d] = this._sensor();
            if (Math.hypot(x - sx, y - sy) > d * ZONE)
                return Clutter.EVENT_PROPAGATE;
            // Sequences come back as new wrappers per event: track the touch by
            // being in progress, the bridge ends it when the screen is released
            this._seq = true;
            this._lit();
            this._send('TOUCH DOWN');
            return Clutter.EVENT_STOP;
        }
        if (!this._seq)
            return Clutter.EVENT_PROPAGATE;
        if (t === Clutter.EventType.TOUCH_UPDATE || t === Clutter.EventType.MOTION) {
            return Clutter.EVENT_STOP;
        }
        if (t === Clutter.EventType.TOUCH_END || t === Clutter.EventType.TOUCH_CANCEL ||
            t === Clutter.EventType.BUTTON_RELEASE) {
            this._seq = null;
            this._send('TOUCH UP');
            this._ring();
            return Clutter.EVENT_STOP;
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _event(line) {
        if (line === 'ACTIVE 1') {
            this._active = true;
            this._ring();
        } else if (line === 'FINGER DOWN' && this._active && !this._seq) {
            // A touch the bridge saw and the stage did not (lock screen)
            this._lit();
        } else if (line === 'FINGER UP' && this._active && !this._seq) {
            this._ring();
        } else if (line === 'ACTIVE 0') {
            this._active = false;
            this._seq = null;
            this._mask.hide();
            this._spot.hide();
        }
    }

    _connect() {
        const client = new Gio.SocketClient();
        client.connect_async(new Gio.UnixSocketAddress({path: EVENTS}), this._cancel, (c, res) => {
            try {
                this._conn = c.connect_finish(res);
            } catch {
                if (!this._cancel.is_cancelled())
                    this._retry = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 3, () => {
                        this._retry = 0;
                        this._connect();
                        return GLib.SOURCE_REMOVE;
                    });
                return;
            }
            this._send('HELLO');
            this._sendPassive();
            this._read(new Gio.DataInputStream({base_stream: this._conn.get_input_stream()}));
        });
    }

    _read(stream) {
        stream.read_line_async(GLib.PRIORITY_DEFAULT, this._cancel, (s, res) => {
            let line = null;
            try {
                [line] = s.read_line_finish_utf8(res);
            } catch {}
            if (line === null) {
                this._event('ACTIVE 0');
                this._conn = null;
                if (!this._cancel.is_cancelled())
                    this._connect();
                return;
            }
            this._event(line.trim());
            this._read(s);
        });
    }
}
