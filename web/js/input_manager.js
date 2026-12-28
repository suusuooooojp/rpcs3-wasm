// Gamepad API + Keyboard fallback mapped to DualShock 3 buttons & analog axes.
export const DS3_BUTTONS = {
    SELECT:   1 << 0,
    L3:       1 << 1,
    R3:       1 << 2,
    START:    1 << 3,
    UP:       1 << 4,
    RIGHT:    1 << 5,
    DOWN:     1 << 6,
    LEFT:     1 << 7,
    L2:       1 << 8,
    R2:       1 << 9,
    L1:       1 << 10,
    R1:       1 << 11,
    TRIANGLE: 1 << 12,
    CIRCLE:   1 << 13,
    CROSS:    1 << 14,
    SQUARE:   1 << 15
};

const KEY_MAP = {
    ArrowUp: DS3_BUTTONS.UP,
    ArrowDown: DS3_BUTTONS.DOWN,
    ArrowLeft: DS3_BUTTONS.LEFT,
    ArrowRight: DS3_BUTTONS.RIGHT,
    KeyZ: DS3_BUTTONS.CROSS,
    KeyX: DS3_BUTTONS.CIRCLE,
    KeyA: DS3_BUTTONS.SQUARE,
    KeyS: DS3_BUTTONS.TRIANGLE,
    Enter: DS3_BUTTONS.START,
    ShiftLeft: DS3_BUTTONS.SELECT,
    KeyQ: DS3_BUTTONS.L1,
    KeyE: DS3_BUTTONS.R1
};

export class InputManager {
    constructor(onStatusChange = null) {
        this.keysDown = new Set();
        this.connectedPads = new Map();
        this.onStatusChange = onStatusChange;
        this._boundKeyDown = (e) => { this.keysDown.add(e.code); };
        this._boundKeyUp = (e) => { this.keysDown.delete(e.code); };
        this._boundConnect = (e) => this._handleConnect(e);
        this._boundDisconnect = (e) => this._handleDisconnect(e);
    }

    start() {
        if (typeof window === 'undefined') return;
        window.addEventListener('keydown', this._boundKeyDown);
        window.addEventListener('keyup', this._boundKeyUp);
        window.addEventListener('gamepadconnected', this._boundConnect);
        window.addEventListener('gamepaddisconnected', this._boundDisconnect);
    }

    stop() {
        if (typeof window === 'undefined') return;
        window.removeEventListener('keydown', this._boundKeyDown);
        window.removeEventListener('keyup', this._boundKeyUp);
        window.removeEventListener('gamepadconnected', this._boundConnect);
        window.removeEventListener('gamepaddisconnected', this._boundDisconnect);
    }

    _handleConnect(e) {
        const gp = e.gamepad;
        const rumble = Boolean(gp.vibrationActuator);
        this.connectedPads.set(gp.index, { id: gp.id, rumble });
        if (this.onStatusChange) {
            this.onStatusChange({ connected: true, count: this.connectedPads.size, id: gp.id, rumble });
        }
    }

    _handleDisconnect(e) {
        this.connectedPads.delete(e.gamepad.index);
        if (this.onStatusChange) {
            this.onStatusChange({ connected: this.connectedPads.size > 0, count: this.connectedPads.size });
        }
    }

    pollPad(index = 0) {
        let buttons = 0;
        let lx = 128, ly = 128, rx = 128, ry = 128, l2 = 0, r2 = 0;
        let connected = false;
        let rumbleSupported = false;

        for (const code of this.keysDown) {
            if (KEY_MAP[code]) buttons |= KEY_MAP[code];
        }
        if (this.keysDown.size > 0) connected = true;

        const pads = (typeof navigator !== 'undefined' && navigator.getGamepads) ? navigator.getGamepads() : [];
        const gp = pads?.[index];
        if (gp && gp.connected) {
            connected = true;
            rumbleSupported = Boolean(gp.vibrationActuator);
            const map = [
                [0, DS3_BUTTONS.CROSS], [1, DS3_BUTTONS.CIRCLE],
                [2, DS3_BUTTONS.SQUARE], [3, DS3_BUTTONS.TRIANGLE],
                [4, DS3_BUTTONS.L1], [5, DS3_BUTTONS.R1],
                [6, DS3_BUTTONS.L2], [7, DS3_BUTTONS.R2],
                [8, DS3_BUTTONS.SELECT], [9, DS3_BUTTONS.START],
                [10, DS3_BUTTONS.L3], [11, DS3_BUTTONS.R3],
                [12, DS3_BUTTONS.UP], [13, DS3_BUTTONS.DOWN],
                [14, DS3_BUTTONS.LEFT], [15, DS3_BUTTONS.RIGHT]
            ];
            for (const [gi, mask] of map) {
                if (gp.buttons[gi]?.pressed) buttons |= mask;
            }
            const axisByte = (v) => Math.max(0, Math.min(255, Math.round(((v ?? 0) + 1) * 127.5)));
            lx = axisByte(gp.axes[0]);
            ly = axisByte(gp.axes[1]);
            rx = axisByte(gp.axes[2]);
            ry = axisByte(gp.axes[3]);
            l2 = Math.round((gp.buttons[6]?.value ?? 0) * 255);
            r2 = Math.round((gp.buttons[7]?.value ?? 0) * 255);
        }

        return { connected, buttons, lx, ly, rx, ry, l2, r2, rumbleSupported };
    }
}
