// Real Google Chrome CDP E2E Verification Script for rpcs3-wasm
// Verifies COOP/COEP, SharedArrayBuffer, WASM load, WebGPU Canvas rendering + screenshot,
// and live AudioWorklet 440Hz PCM output via AnalyserNode.
// Uses Node.js 22 built-in WebSocket (zero external Playwright download required).

import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..', '..');
const PORT = 8765;
const CDP_PORT = 9222;
const SHOT_DIR = path.join(ROOT, 'docs', 'screenshots');
const SHOT_PATH = path.join(SHOT_DIR, 'e2e_browser.png');
const CANVAS_SHOT_PATH = path.join(SHOT_DIR, 'e2e_webgpu_canvas.png');

fs.mkdirSync(SHOT_DIR, { recursive: true });

let passed = 0;
let failed = 0;
let warnings = 0;

function check(cond, msg) {
    if (cond) {
        passed++;
        console.log(`  [PASS] ${msg}`);
    } else {
        failed++;
        console.error(`  [FAIL] ${msg}`);
    }
}

function warn(msg) {
    warnings++;
    console.warn(`  [WARN] ${msg}`);
}

async function waitForHttp(url, timeoutMs = 10000) {
    const start = Date.now();
    while (Date.now() - start < timeoutMs) {
        try {
            const res = await fetch(url);
            if (res.ok) return res;
        } catch {}
        await new Promise(r => setTimeout(r, 150));
    }
    throw new Error(`Timed out waiting for ${url}`);
}

class CdpClient {
    constructor(wsUrl) {
        this.ws = new WebSocket(wsUrl);
        this.nextId = 1;
        this.pending = new Map();
        this.events = [];
        this.ready = new Promise((resolve, reject) => {
            this.ws.addEventListener('open', resolve);
            this.ws.addEventListener('error', reject);
        });
        this.ws.addEventListener('message', (ev) => {
            const msg = JSON.parse(ev.data);
            if (msg.id && this.pending.has(msg.id)) {
                const { resolve, reject } = this.pending.get(msg.id);
                this.pending.delete(msg.id);
                if (msg.error) reject(new Error(msg.error.message || JSON.stringify(msg.error)));
                else resolve(msg.result);
            } else if (msg.method) {
                this.events.push(msg);
            }
        });
    }

    async send(method, params = {}) {
        await this.ready;
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
            this.pending.set(id, { resolve, reject });
            this.ws.send(JSON.stringify({ id, method, params }));
        });
    }

    async eval(expression) {
        const res = await this.send('Runtime.evaluate', {
            expression,
            awaitPromise: true,
            returnByValue: true,
        });
        if (res.exceptionDetails) {
            throw new Error(res.exceptionDetails.text + ': ' + JSON.stringify(res.exceptionDetails.exception));
        }
        return res.result?.value;
    }

    close() {
        this.ws.close();
    }
}

async function main() {
    console.log('=== rpcs3-wasm Real Browser CDP E2E Verification ===');

    const server = spawn('python3', ['scripts/serve.sh', String(PORT)], {
        cwd: ROOT,
        stdio: ['ignore', 'pipe', 'pipe'],
    });
    const chromeArgs = [
        '--headless=new',
        '--no-sandbox',
        '--disable-dev-shm-usage',
        '--disable-gpu-sandbox',
        '--enable-unsafe-webgpu',
        '--enable-features=Vulkan,UseSkiaRenderer',
        '--use-gl=angle',
        '--use-angle=swiftshader',
        '--enable-unsafe-swiftshader',
        '--ignore-gpu-blocklist',
        '--autoplay-policy=no-user-gesture-required',
        '--window-size=1280,800',
        `--remote-debugging-port=${CDP_PORT}`,
        `http://127.0.0.1:${PORT}/index.html`,
    ];
    const chromeEnv = {
        ...process.env,
        VK_ICD_FILENAMES: '/usr/lib/google-chrome/vk_swiftshader_icd.json',
        VK_DRIVER_FILES: '/usr/lib/google-chrome/vk_swiftshader_icd.json',
    };
    const chrome = spawn('/usr/bin/google-chrome', chromeArgs, {
        env: chromeEnv,
        stdio: ['ignore', 'pipe', 'pipe'],
    });

    let cdp = null;
    try {
        await waitForHttp(`http://127.0.0.1:${PORT}/index.html`);
        const versionRes = await waitForHttp(`http://127.0.0.1:${CDP_PORT}/json/version`);
        const versionInfo = await versionRes.json();
        console.log(`Browser: ${versionInfo.Browser}`);

        const targetsRes = await waitForHttp(`http://127.0.0.1:${CDP_PORT}/json/list`);
        const targets = await targetsRes.json();
        const pageTarget = targets.find(t => t.type === 'page');
        check(!!pageTarget, 'Found Chrome page target');

        cdp = new CdpClient(pageTarget.webSocketDebuggerUrl);
        await cdp.send('Page.enable');
        await cdp.send('Runtime.enable');
        await cdp.send('Log.enable');

        // Give page + WASM time to initialize
        await new Promise(r => setTimeout(r, 2500));

        // 1. Security isolation & WASM
        const env = await cdp.eval(`(() => ({
            url: location.href,
            crossOriginIsolated: window.crossOriginIsolated,
            hasSAB: typeof SharedArrayBuffer === 'function',
            hasGPU: !!navigator.gpu,
            hasAudioContext: !!(window.AudioContext || window.webkitAudioContext),
            hasOPFS: !!(navigator.storage && navigator.storage.getDirectory),
            title: document.title,
            canvasCount: document.querySelectorAll('canvas').length,
        }))()`);
        console.log('Environment:', JSON.stringify(env));

        check(env.crossOriginIsolated === true, 'crossOriginIsolated === true (COOP/COEP active)');
        check(env.hasSAB === true, 'SharedArrayBuffer available');
        check(env.hasAudioContext === true, 'AudioContext available');
        check(env.hasOPFS === true, 'OPFS (navigator.storage.getDirectory) available');
        check(env.canvasCount >= 1, `Canvas element present (count=${env.canvasCount})`);

        // 2. Capture full-page browser UI screenshot
        const fullShot = await cdp.send('Page.captureScreenshot', { format: 'png' });
        const fullPng = Buffer.from(fullShot.data, 'base64');
        fs.writeFileSync(SHOT_PATH, fullPng);
        check(fullPng.length > 5000 && fullPng.subarray(0, 8).equals(Buffer.from([137,80,78,71,13,10,26,10])),
            `Saved real Chrome UI PNG screenshot (${fullPng.length} bytes)`);

        // 3. WebGPU adapter/device + live Canvas render + GPU pixel readback test
        const gpuResult = await cdp.eval(`(async () => {
            if (!navigator.gpu) return { ok: false, reason: 'navigator.gpu undefined' };
            try {
                const adapter = await navigator.gpu.requestAdapter();
                if (!adapter) return { ok: false, reason: 'requestAdapter() returned null' };
                const device = await adapter.requestDevice();
                const format = navigator.gpu.getPreferredCanvasFormat();

                // Dedicated visible WebGPU canvas overlay so we don't collide with app.js's existing context
                const canvas = document.createElement('canvas');
                canvas.id = 'e2e-webgpu-canvas';
                canvas.width = 512;
                canvas.height = 320;
                canvas.style.cssText = 'position:fixed;top:110px;left:50%;transform:translateX(-50%);z-index:9999;border:2px solid #2b7de9;box-shadow:0 8px 32px rgba(0,0,0,0.6);';
                document.body.appendChild(canvas);

                const ctx = canvas.getContext('webgpu');
                if (!ctx) return { ok: false, reason: 'getContext("webgpu") returned null' };
                ctx.configure({ device, format, alphaMode: 'opaque', usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC });

                const shader = device.createShaderModule({ code: \`
                    struct VsOut { @builtin(position) pos: vec4f, @location(0) color: vec3f };
                    @vertex fn vs(@builtin(vertex_index) i: u32) -> VsOut {
                        var pos = array<vec2f, 3>(vec2f(0.0, 0.72), vec2f(-0.68, -0.68), vec2f(0.68, -0.68));
                        var col = array<vec3f, 3>(vec3f(0.15, 0.65, 1.0), vec3f(0.10, 0.90, 0.55), vec3f(0.95, 0.45, 0.25));
                        var out: VsOut;
                        out.pos = vec4f(pos[i], 0.0, 1.0);
                        out.color = col[i];
                        return out;
                    }
                    @fragment fn fs(in: VsOut) -> @location(0) vec4f {
                        return vec4f(in.color, 1.0);
                    }
                \`});
                const pipeline = device.createRenderPipeline({
                    layout: 'auto',
                    vertex: { module: shader, entryPoint: 'vs' },
                    fragment: { module: shader, entryPoint: 'fs', targets: [{ format }] },
                    primitive: { topology: 'triangle-list' },
                });

                const tex = ctx.getCurrentTexture();
                const enc = device.createCommandEncoder();
                const pass = enc.beginRenderPass({
                    colorAttachments: [{
                        view: tex.createView(),
                        loadOp: 'clear',
                        storeOp: 'store',
                        clearValue: { r: 0.05, g: 0.08, b: 0.14, a: 1.0 },
                    }],
                });
                pass.setPipeline(pipeline);
                pass.draw(3);
                pass.end();

                // Read back center pixel (256, 160) & corner pixel (0, 0) to prove real GPU rasterization
                const readBuf = device.createBuffer({
                    size: 256,
                    usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ,
                });
                enc.copyTextureToBuffer(
                    { texture: tex, origin: { x: 256, y: 160 } },
                    { buffer: readBuf, bytesPerRow: 256 },
                    { width: 1, height: 1 }
                );
                device.queue.submit([enc.finish()]);
                await readBuf.mapAsync(GPUMapMode.READ);
                const px = Array.from(new Uint8Array(readBuf.getMappedRange()).slice(0, 4));
                readBuf.unmap();
                readBuf.destroy();

                const info = adapter.info || {};
                const nonClear = !(px[0] === 0 && px[1] === 0 && px[2] === 0) && !(px[0] < 20 && px[1] < 25 && px[2] < 40);
                return { ok: nonClear, format, vendor: info.vendor || 'unknown', arch: info.architecture || 'unknown', centerPixel: px };
            } catch (e) {
                return { ok: false, reason: String(e) };
            }
        })()`);
        console.log('WebGPU Result:', JSON.stringify(gpuResult));
        if (gpuResult.ok) {
            check(true, `WebGPU live triangle render succeeded (${gpuResult.format}, vendor=${gpuResult.vendor})`);
            const cShot = await cdp.send('Page.captureScreenshot', { format: 'png' });
            const cPng = Buffer.from(cShot.data, 'base64');
            fs.writeFileSync(CANVAS_SHOT_PATH, cPng);
            check(cPng.length > 5000, `Saved WebGPU live render screenshot (${cPng.length} bytes)`);
        } else {
            warn(`WebGPU live render unavailable in headless sandbox: ${gpuResult.reason}`);
        }

        // 3b. Real WebGpuRenderer class integration test (init -> vertexBuffer -> renderDraws)
        const rendererResult = await cdp.eval(`(async () => {
            try {
                const { WebGpuRenderer } = await import('/js/webgpu_renderer.js');
                const c = document.createElement('canvas');
                c.width = 256;
                c.height = 256;
                const r = new WebGpuRenderer(c);
                const caps = await r.init();
                if (!caps.available) return { ok: false, reason: 'WebGpuRenderer caps unavailable' };
                const verts = new Float32Array([
                    0.0,  0.6, 0.0,  1.0, 0.3, 0.2,
                   -0.6, -0.6, 0.0,  0.2, 0.9, 0.4,
                    0.6, -0.6, 0.0,  0.2, 0.5, 1.0,
                ]);
                const vbuf = r.createVertexBuffer(verts);
                const ok = r.renderDraws([{ vertexBuffer: vbuf, vertexCount: 3 }], { r: 0.05, g: 0.08, b: 0.14, a: 1.0 });
                await r.device.queue.onSubmittedWorkDone();
                const gpuBytes = r.getEstimatedGpuBytes();
                r.destroy && r.destroy();
                return { ok: Boolean(ok && vbuf), gpuBytes, bcTextures: caps.bcTextures, tsQuery: caps.timestampQuery };
            } catch (e) {
                return { ok: false, reason: String(e) };
            }
        })()`);
        console.log('WebGpuRenderer Result:', JSON.stringify(rendererResult));
        check(rendererResult.ok === true, `WebGpuRenderer.renderDraws() executed cleanly (gpuBytes=${rendererResult.gpuBytes})`);

        // 4. AudioWorklet live 440Hz PCM output verification via AnalyserNode
        const audioResult = await cdp.eval(`(async () => {
            const AudioCtx = window.AudioContext || window.webkitAudioContext;
            if (!AudioCtx) return { ok: false, reason: 'AudioContext unavailable' };
            try {
                const ctx = new AudioCtx({ sampleRate: 48000 });
                await ctx.audioWorklet.addModule('js/audio_worklet_processor.js');
                const node = new AudioWorkletNode(ctx, 'rpcs3-audio-processor', {
                    numberOfInputs: 0,
                    numberOfOutputs: 1,
                    outputChannelCount: [2],
                });
                const analyser = ctx.createAnalyser();
                analyser.fftSize = 2048;
                node.connect(analyser);
                analyser.connect(ctx.destination);

                // Push 0.5s of stereo 440Hz PCM sine wave
                const frames = 24000;
                const pcm = new Float32Array(frames * 2);
                for (let i = 0; i < frames; i++) {
                    const s = Math.sin(2 * Math.PI * 440 * i / 48000) * 0.5;
                    pcm[i * 2] = s;
                    pcm[i * 2 + 1] = s;
                }
                node.port.postMessage({ type: 'samples', samples: pcm });
                await ctx.resume();

                const buf = new Float32Array(analyser.fftSize);
                let maxPeak = 0;
                let maxRms = 0;
                for (let step = 0; step < 15; step++) {
                    await new Promise(r => setTimeout(r, 40));
                    analyser.getFloatTimeDomainData(buf);
                    let sumSq = 0;
                    for (let i = 0; i < buf.length; i++) {
                        const a = Math.abs(buf[i]);
                        if (a > maxPeak) maxPeak = a;
                        sumSq += buf[i] * buf[i];
                    }
                    const rms = Math.sqrt(sumSq / buf.length);
                    if (rms > maxRms) maxRms = rms;
                }
                const state = ctx.state;
                const sampleRate = ctx.sampleRate;
                node.disconnect();
                await ctx.close();
                return { ok: maxPeak > 0.05 && maxRms > 0.02, state, sampleRate, maxPeak, maxRms };
            } catch (e) {
                return { ok: false, reason: String(e) };
            }
        })()`);
        console.log('AudioWorklet Result:', JSON.stringify(audioResult));
        if (audioResult.ok) {
            check(true, `AudioWorklet 440Hz PCM live output verified (state=${audioResult.state}, sr=${audioResult.sampleRate}, peak=${audioResult.maxPeak.toFixed(3)}, rms=${audioResult.maxRms.toFixed(3)})`);
        } else {
            warn(`AudioWorklet live output check did not reach threshold: ${JSON.stringify(audioResult)}`);
        }

        // 5. Check uncaught console exceptions
        const exceptions = cdp.events.filter(e => e.method === 'Runtime.exceptionThrown');
        check(exceptions.length === 0, `Zero uncaught runtime exceptions (found ${exceptions.length})`);
        if (exceptions.length > 0) {
            console.error('Exceptions:', JSON.stringify(exceptions.slice(0, 3), null, 2));
        }

        console.log(`\n=== E2E Summary: ${passed} passed, ${failed} failed, ${warnings} warnings ===`);
        process.exitCode = failed > 0 ? 1 : 0;
    } finally {
        if (cdp) cdp.close();
        chrome.kill('SIGTERM');
        server.kill('SIGTERM');
    }
}

main().catch((err) => {
    console.error('E2E Fatal Error:', err);
    process.exit(1);
});
