// Web Audio API manager bridging PS3 48kHz audio to browser output.
export class AudioManager {
    constructor() {
        this.ctx = null;
        this.gain = null;
        this.workletNode = null;
        this.state = 'Standby';
        this.sampleRate = 48000;
    }

    async init() {
        const AudioCtx = (typeof window !== 'undefined')
            ? (window.AudioContext || window.webkitAudioContext)
            : null;
        if (!AudioCtx) {
            this.state = 'Unavailable';
            return { available: false, sampleRate: 0 };
        }
        try {
            this.ctx = new AudioCtx({ sampleRate: 48000, latencyHint: 'interactive' });
            this.gain = this.ctx.createGain();
            this.gain.gain.value = 0.8;
            this.gain.connect(this.ctx.destination);
            this.sampleRate = this.ctx.sampleRate;
            this.state = `Ready (${this.sampleRate} Hz)`;
            return { available: true, sampleRate: this.sampleRate };
        } catch (err) {
            this.state = 'Error';
            return { available: false, error: String(err) };
        }
    }

    async enableWorklet(moduleUrl = 'js/audio_worklet_processor.js') {
        if (!this.ctx || !this.ctx.audioWorklet) {
            return { ok: false, reason: 'AudioWorklet unavailable in this browser/context' };
        }
        try {
            await this.ctx.audioWorklet.addModule(moduleUrl);
            this.workletNode = new AudioWorkletNode(this.ctx, 'rpcs3-audio-processor', {
                numberOfInputs: 0,
                numberOfOutputs: 1,
                outputChannelCount: [2]
            });
            this.workletNode.connect(this.gain);
            this.state = `Worklet Active (${this.sampleRate} Hz)`;
            return { ok: true };
        } catch (err) {
            return { ok: false, reason: String(err) };
        }
    }

    pushSamples(interleavedFloat32) {
        if (!this.workletNode || !interleavedFloat32 || interleavedFloat32.length === 0) return false;
        this.workletNode.port.postMessage({ type: 'samples', samples: interleavedFloat32 });
        return true;
    }

    async resume() {
        if (this.ctx && this.ctx.state === 'suspended') {
            await this.ctx.resume();
            this.state = this.workletNode
                ? `Worklet Active (${this.sampleRate} Hz)`
                : `Active (${this.sampleRate} Hz)`;
        }
    }

    setVolume(value) {
        if (this.gain) {
            this.gain.gain.value = Math.max(0, Math.min(1, value));
        }
    }

    close() {
        if (this.workletNode) {
            this.workletNode.disconnect();
            this.workletNode = null;
        }
        if (this.ctx) {
            this.ctx.close().catch(() => {});
            this.ctx = null;
            this.gain = null;
            this.state = 'Closed';
        }
    }
}
