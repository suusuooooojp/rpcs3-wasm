// Real-time Web Audio API AudioWorklet processor for rpcs3-wasm.
// Receives interleaved stereo f32 frames via MessagePort and outputs without blocking the UI thread.
class Rpcs3AudioWorkletProcessor extends AudioWorkletProcessor {
    constructor() {
        super();
        this.capacity = 16384;
        this.bufferL = new Float32Array(this.capacity);
        this.bufferR = new Float32Array(this.capacity);
        this.readPos = 0;
        this.writePos = 0;
        this.count = 0;
        this.underruns = 0;
        this.overruns = 0;
        this.blocksProcessed = 0;

        this.port.onmessage = (event) => {
            const data = event.data;
            if (!data || data.type !== 'samples') return;
            const interleaved = data.samples;
            const frames = interleaved.length >> 1;
            for (let i = 0; i < frames; i++) {
                if (this.count >= this.capacity) {
                    this.overruns++;
                    break;
                }
                this.bufferL[this.writePos] = interleaved[i * 2];
                this.bufferR[this.writePos] = interleaved[i * 2 + 1];
                this.writePos = (this.writePos + 1) % this.capacity;
                this.count++;
            }
        };
    }

    process(_inputs, outputs) {
        const output = outputs[0];
        if (!output || output.length === 0) return true;
        const outL = output[0];
        const outR = output.length > 1 ? output[1] : null;
        const frames = outL.length;

        for (let i = 0; i < frames; i++) {
            if (this.count > 0) {
                outL[i] = this.bufferL[this.readPos];
                if (outR) outR[i] = this.bufferR[this.readPos];
                this.readPos = (this.readPos + 1) % this.capacity;
                this.count--;
            } else {
                outL[i] = 0;
                if (outR) outR[i] = 0;
                this.underruns++;
            }
        }
        this.blocksProcessed++;
        if ((this.blocksProcessed & 63) === 0) {
            this.port.postMessage({
                type: 'stats',
                underruns: this.underruns,
                overruns: this.overruns,
                buffered: this.count,
                blocks: this.blocksProcessed
            });
        }
        return true;
    }
}

registerProcessor('rpcs3-audio-processor', Rpcs3AudioWorkletProcessor);
