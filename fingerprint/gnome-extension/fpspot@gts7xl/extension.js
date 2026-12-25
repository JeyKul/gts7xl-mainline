// SPDX-License-Identifier: MIT
// The optical sensor under the panel needs light. While gts7xl-fpbridge runs an
// enroll or verify, a touch gets a bright white spot right under the finger (the
// bridge raises the backlight and then tells the HAL to capture). Where to press
// is shown by a dim ring at the last place a scan happened, kept per screen
// orientation, because the sensor (above the charging port) stays put while
// GNOME rotates the screen. Touch coordinates come from the stage, so they are
// already in screen space for the current rotation.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const EVENTS = '/run/gts7xl-fp/events.sock';
const STATE = GLib.get_user_state_dir() + '/gts7xl-fpspot.json';
const SENSOR_MM = 9.1, PX_PER_MM = 2800 / 267;   // physical panel pixels

export default class FpSpot extends Extension {
    enable() {
        this._spot = new St.Widget({reactive: false, visible: false});
        Main.uiGroup.add_child(this._spot);
        this._active = false;
        this._lit = false;
        this._last = this._load();
        this._cancel = new Gio.Cancellable();
        this._touchId = global.stage.connect('captured-event', (a, ev) => this._touch(ev));
        this._connect();
    }

    disable() {
        global.stage.disconnect(this._touchId);
        this._cancel.cancel();
        if (this._retry)
            GLib.source_remove(this._retry);
        this._retry = 0;
        this._conn?.close(null);
        this._conn = null;
        this._spot.destroy();
        this._spot = null;
    }

    _orientation() {
        const m = Main.layoutManager.primaryMonitor;
        return `${m.width}x${m.height}`;
    }

    _load() {
        try {
            const [, b] = GLib.file_get_contents(STATE);
            return JSON.parse(new TextDecoder().decode(b));
        } catch {
            return {};
        }
    }

    _save() {
        try {
            GLib.mkdir_with_parents(GLib.path_get_dirname(STATE), 0o700);
            GLib.file_set_contents(STATE, JSON.stringify(this._last));
        } catch {}
    }

    _diameter(lit) {
        const m = Main.layoutManager.primaryMonitor;
        const longest = Math.max(m.width, m.height);   // stands for the panel's 2800
        return Math.round(SENSOR_MM * PX_PER_MM * longest / 2800 * (lit ? 1.8 : 1.2));
    }

    _show(x, y, lit) {
        const d = this._diameter(lit);
        this._spot.set_size(d, d);
        this._spot.set_position(Math.round(x - d / 2), Math.round(y - d / 2));
        this._spot.style = lit
            ? `background-color: white; border-radius: ${d / 2}px;`
            : `background-color: rgba(255,255,255,0.15); border: 3px solid rgba(255,255,255,0.7); border-radius: ${d / 2}px;`;
        this._spot.get_parent()?.set_child_above_sibling(this._spot, null);
        this._spot.show();
    }

    _guide() {
        const p = this._last[this._orientation()];
        if (p)
            this._show(p[0], p[1], false);
        else
            this._spot.hide();
    }

    _touch(ev) {
        if (!this._active)
            return Clutter.EVENT_PROPAGATE;
        const t = ev.type();
        if (t === Clutter.EventType.TOUCH_BEGIN || t === Clutter.EventType.BUTTON_PRESS) {
            const [x, y] = ev.get_coords();
            this._lit = true;
            this._show(x, y, true);
            this._last[this._orientation()] = [x, y];
            this._save();
        } else if (t === Clutter.EventType.TOUCH_UPDATE && this._lit) {
            const [x, y] = ev.get_coords();
            this._show(x, y, true);
            this._last[this._orientation()] = [x, y];
        } else if (t === Clutter.EventType.TOUCH_END || t === Clutter.EventType.BUTTON_RELEASE) {
            this._lit = false;
            this._guide();
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _event(line) {
        if (line === 'ACTIVE 1') {
            this._active = true;
            this._guide();
        } else if (line === 'ACTIVE 0') {
            this._active = false;
            this._lit = false;
            this._spot.hide();
            this._save();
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
                this._active = false;
                this._spot?.hide();
                if (!this._cancel.is_cancelled())
                    this._connect();
                return;
            }
            this._event(line.trim());
            this._read(s);
        });
    }
}
