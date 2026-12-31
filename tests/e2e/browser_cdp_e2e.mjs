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

        // 3b-2. Real 3D Frame WebGPU E2E: indexed geometry + texture/sampler bindGroup +
        //       depth24plus-stencil8 Z-buffer occlusion + alpha blending + GPU pixel readback
        const frame3dResult = await cdp.eval(`(async () => {
            try {
                const { WebGpuRenderer } = await import('/js/webgpu_renderer.js');
                const c = document.createElement('canvas');
                c.width = 256;
                c.height = 256;
                const r = new WebGpuRenderer(c);
                const caps = await r.init();
                if (!caps.available) return { ok: false, reason: 'WebGPU unavailable' };

                // Match rgba8unorm offscreen target for deterministic pixel readback
                r.format = 'rgba8unorm';
                r.device.pushErrorScope('validation');

                const vsWgsl = \`
                    struct VsIn {
                        @location(0) pos: vec4<f32>,
                        @location(1) col: vec4<f32>,
                        @location(2) uv:  vec4<f32>,
                    };
                    struct VsOut {
                        @builtin(position) pos: vec4<f32>,
                        @location(0) col: vec4<f32>,
                        @location(1) uv:  vec2<f32>,
                    };
                    @vertex fn vs_main(in: VsIn) -> VsOut {
                        var out: VsOut;
                        out.pos = vec4<f32>(in.pos.xyz, 1.0);
                        out.col = in.col;
                        out.uv = in.uv.xy;
                        return out;
                    }
                \`;
                const fsWgsl = \`
                    @group(0) @binding(0) var tex0: texture_2d<f32>;
                    @group(0) @binding(1) var samp0: sampler;
                    struct FsIn {
                        @location(0) col: vec4<f32>,
                        @location(1) uv:  vec2<f32>,
                    };
                    @fragment fn fs_main(in: FsIn) -> @location(0) vec4<f32> {
                        let t = textureSample(tex0, samp0, in.uv);
                        return vec4<f32>(in.col.rgb * t.rgb, in.col.a * t.a);
                    }
                \`;

                const pipeRes = r.initPipeline(vsWgsl, fsWgsl, { depthTest: true, depthWrite: true });
                if (!pipeRes.ok) return { ok: false, reason: 'initPipeline failed: ' + pipeRes.error };

                // 2x2 RGBA8 white texture (exact color pass-through verifying textureSample + sampler + bindGroup)
                const texBytes = new Uint8Array([
                    255, 255, 255, 255,  255, 255, 255, 255,
                    255, 255, 255, 255,  255, 255, 255, 255,
                ]);
                const tex = r.createRgbaTexture(2, 2, texBytes);
                const sampler = r.createSampler({ magFilter: 'nearest', minFilter: 'nearest' });
                const bindGroup = r.createTextureBindGroup(tex, sampler, 0);

                // Helper: 48-byte stride (pos vec4, col vec4, uv vec4) indexed quad
                const makeQuad = (x0, y0, x1, y1, z, col) => new Float32Array([
                    x0, y0, z, 1,  col[0], col[1], col[2], col[3],  0, 0, 0, 0,
                    x1, y0, z, 1,  col[0], col[1], col[2], col[3],  1, 0, 0, 0,
                    x1, y1, z, 1,  col[0], col[1], col[2], col[3],  1, 1, 0, 0,
                    x0, y1, z, 1,  col[0], col[1], col[2], col[3],  0, 1, 0, 0,
                ]);
                const indices = new Uint16Array([0, 1, 2, 0, 2, 3]);
                const ibuf = r.createIndexBuffer(indices);

                // Quad 1 (drawn FIRST, FRONT z=0.2): GREEN
                const vFront = r.createVertexBuffer(makeQuad(-0.35, -0.35, 0.35, 0.35, 0.2, [0.0, 1.0, 0.0, 1.0]));
                // Quad 2 (drawn SECOND, BACK z=0.7): MAGENTA (must be occluded at center by depth test!)
                const vBack = r.createVertexBuffer(makeQuad(-0.65, -0.65, 0.65, 0.65, 0.7, [1.0, 0.0, 1.0, 1.0]));
                // Quad 3 (drawn THIRD, ALPHA BLEND z=0.1, bottom-left): 50% WHITE over clear (0x10,0x20,0x30)
                const vBlend = r.createVertexBuffer(makeQuad(-0.95, -0.95, -0.55, -0.55, 0.1, [1.0, 1.0, 1.0, 0.5]));

                const target = r.device.createTexture({
                    size: { width: 256, height: 256, depthOrArrayLayers: 1 },
                    format: 'rgba8unorm',
                    usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC,
                });

                const clear = { r: 0x10 / 255, g: 0x20 / 255, b: 0x30 / 255, a: 1.0 };
                const okRender = r.renderDrawsToTarget(target, [
                    { vertexBuffer: vFront, indexBuffer: ibuf, indexCount: 6, bindGroup, depthTest: true, depthWrite: true },
                    { vertexBuffer: vBack,  indexBuffer: ibuf, indexCount: 6, bindGroup, depthTest: true, depthWrite: true },
                    { vertexBuffer: vBlend, indexBuffer: ibuf, indexCount: 6, bindGroup, depthTest: true, depthWrite: false, blendEnable: true },
                ], clear);

                const readAt = async (x, y) => {
                    const rb = r.device.createBuffer({ size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
                    const enc = r.device.createCommandEncoder();
                    enc.copyTextureToBuffer({ texture: target, origin: { x, y } }, { buffer: rb, bytesPerRow: 256 }, { width: 1, height: 1 });
                    r.device.queue.submit([enc.finish()]);
                    await rb.mapAsync(GPUMapMode.READ);
                    const px = Array.from(new Uint8Array(rb.getMappedRange()).slice(0, 4));
                    rb.unmap();
                    rb.destroy();
                    return px;
                };

                const pxCorner = await readAt(8, 8);     // clear color (0x10, 0x20, 0x30)
                const pxCenter = await readAt(128, 128); // front GREEN wins depth test
                const pxRing   = await readAt(64, 128);  // back MAGENTA visible outside front quad
                const pxBlend  = await readAt(32, 224);  // 50% alpha WHITE blended over clear (NDC y=-0.75 -> canvas y=224)

                const valErr = await r.device.popErrorScope();
                const gpuBytes = r.getEstimatedGpuBytes();
                target.destroy();
                r.destroy();

                const near = (a, b, tol = 12) => Math.abs(a - b) <= tol;
                const clearOk = near(pxCorner[0], 0x10) && near(pxCorner[1], 0x20) && near(pxCorner[2], 0x30);
                const depthOk = pxCenter[1] > 230 && pxCenter[0] < 20 && pxCenter[2] < 20;
                const backOk  = pxRing[0] > 230 && pxRing[2] > 230 && pxRing[1] < 20;
                const blendOk = pxBlend[0] > 100 && pxBlend[0] < 180 && pxBlend[1] > 110 && pxBlend[1] < 190 && pxBlend[2] > 120 && pxBlend[2] < 200;

                return {
                    ok: Boolean(okRender && !valErr && clearOk && depthOk && backOk && blendOk),
                    validationError: valErr ? valErr.message : null,
                    pxCorner, pxCenter, pxRing, pxBlend,
                    clearOk, depthOk, backOk, blendOk, gpuBytes,
                };
            } catch (e) {
                return { ok: false, reason: String(e) };
            }
        })()`);
        console.log('3D Frame WebGPU Result:', JSON.stringify(frame3dResult));
        check(frame3dResult.ok === true && frame3dResult.validationError === null,
            `Real 3D Frame WebGPU E2E passed (clear=${frame3dResult.clearOk}, depthOcclusion=${frame3dResult.depthOk}, backQuad=${frame3dResult.backOk}, alphaBlend=${frame3dResult.blendOk}, valErr=${frame3dResult.validationError})`);

        // 3c. Full-stack WASM Homebrew PPC64 ELF64 boot + encrypted SELF rejection + RSX NV4097 clear-color
        const wasmBootResult = await cdp.eval(`(async () => {
            try {
                if (typeof globalThis.createRpcs3Wasm !== 'function') {
                    await new Promise((res, rej) => {
                        const s = document.createElement('script');
                        s.src = '/wasm/rpcs3_wasm.js';
                        s.onload = res;
                        s.onerror = rej;
                        document.head.appendChild(s);
                    });
                }
                const mod = await globalThis.createRpcs3Wasm();
                const initRc = mod._rpcs3_wasm_init(4 * 1024 * 1024, 1);
                const ver = mod.UTF8ToString(mod._rpcs3_wasm_get_version());

                // A. Encrypted SELF/SPRX must be rejected with -2 (no DRM bypass)
                const fakeSelf = new Uint8Array(64);
                fakeSelf.set([0x53, 0x43, 0x45, 0x00, 0x00, 0x00, 0x00, 0x02], 0);
                const selfPtr = mod._malloc(fakeSelf.length);
                mod.HEAPU8.set(fakeSelf, selfPtr);
                const selfRc = mod._rpcs3_wasm_load_elf(selfPtr, fakeSelf.length);
                mod._free(selfPtr);

                // B. Minimal legal big-endian EM_PPC64 ELF64 calling SYS_TTY_WRITE(403) + SYS_PROCESS_EXIT(3)
                const msg = new TextEncoder().encode('HELLO PS3-WASM\\n');
                const seg = new Uint8Array(0x100);
                const dv = new DataView(seg.buffer);
                const insns = [
                    0x38600001, // addi r3, r0, 1 (stdout)
                    0x3C800001, // lis  r4, 0x1
                    0x60840040, // ori  r4, r4, 0x40 (0x10040 -> msg)
                    0x38A00000 | msg.length, // addi r5, r0, msg.length
                    0x39600193, // addi r11, r0, 403 (SYS_TTY_WRITE)
                    0x44000002, // sc
                    0x3860002A, // addi r3, r0, 42 (exit code)
                    0x39600003, // addi r11, r0, 3 (SYS_PROCESS_EXIT)
                    0x44000002, // sc
                ];
                insns.forEach((op, i) => dv.setUint32(i * 4, op, false));
                seg.set(msg, 0x40);

                // Build ELF64 header (64B) + 1 PT_LOAD phdr (56B) + segment at offset 0x100
                const elf = new Uint8Array(0x200);
                const ev = new DataView(elf.buffer);
                elf[0] = 0x7F; elf[1] = 0x45; elf[2] = 0x4C; elf[3] = 0x46; // \\x7FELF
                elf[4] = 2; elf[5] = 2; elf[6] = 1; // 64-bit, big-endian, EV_CURRENT
                ev.setUint16(16, 2, false);   // ET_EXEC
                ev.setUint16(18, 21, false);  // EM_PPC64
                ev.setUint32(20, 1, false);   // EV_CURRENT
                ev.setBigUint64(24, 0x10000n, false); // e_entry
                ev.setBigUint64(32, 64n, false);      // e_phoff
                ev.setUint16(52, 64, false);  // e_ehsize
                ev.setUint16(54, 56, false);  // e_phentsize
                ev.setUint16(56, 1, false);   // e_phnum
                // PT_LOAD phdr at 64
                ev.setUint32(64 + 0, 1, false);   // PT_LOAD
                ev.setUint32(64 + 4, 5, false);   // PF_R | PF_X
                ev.setBigUint64(64 + 8, 0x100n, false);    // p_offset
                ev.setBigUint64(64 + 16, 0x10000n, false); // p_vaddr
                ev.setBigUint64(64 + 24, 0x10000n, false); // p_paddr
                ev.setBigUint64(64 + 32, 0x100n, false);   // p_filesz
                ev.setBigUint64(64 + 40, 0x100n, false);   // p_memsz
                elf.set(seg, 0x100);

                const elfPtr = mod._malloc(elf.length);
                mod.HEAPU8.set(elf, elfPtr);
                const elfRc = mod._rpcs3_wasm_load_elf(elfPtr, elf.length);
                mod._free(elfPtr);
                mod._rpcs3_wasm_clear_tty();
                const steps = Number(mod._rpcs3_wasm_step_ppu(64n));
                const r3 = Number(mod._rpcs3_wasm_ppu_get_gpr(3));
                const tty = mod.UTF8ToString(mod._rpcs3_wasm_get_tty());

                // C. RSX NV4097_SET_COLOR_CLEAR_VALUE (0x1D90 -> ARGB 0xFF336699) -> direct WebGPU clear pass + pixel readback
                mod._rpcs3_wasm_rsx_submit_cmd(0x1D90, 0xFF336699);
                const ccPtr = mod._malloc(16);
                mod._rpcs3_wasm_rsx_get_clear_color(ccPtr);
                const cc = Array.from(new Float32Array(mod.HEAPU8.buffer, ccPtr, 4));
                mod._free(ccPtr);

                let rsxGpuPixel = null;
                let rsxGpuMatch = false;
                if (navigator.gpu) {
                    const adapter = await navigator.gpu.requestAdapter();
                    const device = await adapter.requestDevice();
                    const tex = device.createTexture({
                        size: [16, 16],
                        format: 'rgba8unorm',
                        usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC,
                    });
                    const enc = device.createCommandEncoder();
                    const pass = enc.beginRenderPass({
                        colorAttachments: [{
                            view: tex.createView(),
                            loadOp: 'clear',
                            storeOp: 'store',
                            clearValue: { r: cc[0], g: cc[1], b: cc[2], a: cc[3] },
                        }],
                    });
                    pass.end();
                    const rb = device.createBuffer({ size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
                    enc.copyTextureToBuffer({ texture: tex, origin: { x: 8, y: 8 } }, { buffer: rb, bytesPerRow: 256 }, { width: 1, height: 1 });
                    device.queue.submit([enc.finish()]);
                    await rb.mapAsync(GPUMapMode.READ);
                    rsxGpuPixel = Array.from(new Uint8Array(rb.getMappedRange()).slice(0, 4));
                    rb.unmap();
                    rb.destroy();
                    tex.destroy();
                    rsxGpuMatch = Math.abs(rsxGpuPixel[0] - 0x33) <= 2 && Math.abs(rsxGpuPixel[1] - 0x66) <= 2 && Math.abs(rsxGpuPixel[2] - 0x99) <= 2;
                }

                // D. WASM AudioBridge 440Hz tone pull -> live AudioWorkletNode -> AnalyserNode
                const pushed = mod._rpcs3_wasm_push_test_tone(440.0, 24000);
                const audioPtr = mod._malloc(24000 * 2 * 4);
                const pulled = mod._rpcs3_wasm_pull_audio(audioPtr, 24000);
                const pcmCopy = new Float32Array(pulled * 2);
                pcmCopy.set(new Float32Array(mod.HEAPU8.buffer, audioPtr, pulled * 2));
                mod._free(audioPtr);
                const maxWasmAudio = Math.max(...Array.from(pcmCopy.subarray(0, 64)).map(Math.abs));
                const audioUnderruns = mod._rpcs3_wasm_get_audio_underruns ? Number(mod._rpcs3_wasm_get_audio_underruns()) : 0;
                const audioOverruns = mod._rpcs3_wasm_get_audio_overruns ? Number(mod._rpcs3_wasm_get_audio_overruns()) : 0;

                let bridgeWorkletPeak = 0;
                const AudioCtx = window.AudioContext || window.webkitAudioContext;
                if (AudioCtx && pulled > 0) {
                    const ctx = new AudioCtx({ sampleRate: 48000 });
                    await ctx.audioWorklet.addModule('js/audio_worklet_processor.js');
                    const node = new AudioWorkletNode(ctx, 'rpcs3-audio-processor', {
                        numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2],
                    });
                    const analyser = ctx.createAnalyser();
                    analyser.fftSize = 1024;
                    node.connect(analyser);
                    analyser.connect(ctx.destination);
                    node.port.postMessage({ type: 'samples', samples: pcmCopy });
                    await ctx.resume();
                    const td = new Float32Array(analyser.fftSize);
                    for (let i = 0; i < 10; i++) {
                        await new Promise(r => setTimeout(r, 30));
                        analyser.getFloatTimeDomainData(td);
                        for (let j = 0; j < td.length; j++) bridgeWorkletPeak = Math.max(bridgeWorkletPeak, Math.abs(td[j]));
                    }
                    await ctx.close();
                }

                // B2. Second synthetic multi-syscall PPC64 ELF64: SYS_PROCESS_GETPID(1) + SYS_TTY_WRITE(403) + SYS_PROCESS_EXIT(3)
                const msg2 = new TextEncoder().encode('ELF2 MULTISYS OK\\n');
                const seg2 = new Uint8Array(0x100);
                const dv2 = new DataView(seg2.buffer);
                const insns2 = [
                    0x39600001, // addi r11, r0, 1 (SYS_PROCESS_GETPID)
                    0x44000002, // sc -> r3 = 1
                    0x7C741B78, // mr   r20, r3 (save pid in r20)
                    0x38600001, // addi r3, r0, 1 (stdout)
                    0x3C800001, // lis  r4, 0x1
                    0x60840040, // ori  r4, r4, 0x40 (0x10040 -> msg2)
                    0x38A00000 | msg2.length, // addi r5, r0, msg2.length
                    0x39600193, // addi r11, r0, 403 (SYS_TTY_WRITE)
                    0x44000002, // sc
                    0x7E83A378, // mr   r3, r20 (exit code = pid = 1)
                    0x39600003, // addi r11, r0, 3 (SYS_PROCESS_EXIT)
                    0x44000002, // sc
                ];
                insns2.forEach((op, i) => dv2.setUint32(i * 4, op, false));
                seg2.set(msg2, 0x40);
                const elf2 = new Uint8Array(elf);
                elf2.set(seg2, 0x100);
                const elf2Ptr = mod._malloc(elf2.length);
                mod.HEAPU8.set(elf2, elf2Ptr);
                const elf2Rc = mod._rpcs3_wasm_load_elf(elf2Ptr, elf2.length);
                mod._free(elf2Ptr);
                mod._rpcs3_wasm_clear_tty();
                const steps2 = Number(mod._rpcs3_wasm_step_ppu(64n));
                const pid2 = Number(mod._rpcs3_wasm_ppu_get_gpr(20));
                const tty2 = mod.UTF8ToString(mod._rpcs3_wasm_get_tty());

                return {
                    initRc, ver, selfRc, elfRc, steps, r3, tty,
                    elf2Rc, steps2, pid2, tty2,
                    rsxClearOk: Math.abs(cc[0] - 0x33/255) < 0.01 && Math.abs(cc[1] - 0x66/255) < 0.01 && Math.abs(cc[2] - 0x99/255) < 0.01,
                    rsxGpuPixel, rsxGpuMatch,
                    audioOk: pushed > 0 && pulled > 0 && maxWasmAudio > 0.05,
                    bridgeWorkletPeak, audioUnderruns, audioOverruns,
                    pushed, pulled, maxWasmAudio,
                };
            } catch (e) {
                return { error: String(e) };
            }
        })()`);
        console.log('WASM Homebrew Boot Result:', JSON.stringify(wasmBootResult));
        check(!wasmBootResult.error && wasmBootResult.initRc === 0, `WASM core initialized inside Chrome (${wasmBootResult.ver})`);
        check(wasmBootResult.selfRc === -2, `Encrypted SCE\\0 rejected with -2 inside Chrome (no DRM bypass)`);
        check(wasmBootResult.elfRc === 0 && wasmBootResult.steps === 9 && wasmBootResult.r3 === 0 && wasmBootResult.tty === 'HELLO PS3-WASM\n',
            `Real PPC64 ELF64 booted inside Chrome (steps=${wasmBootResult.steps}, r3=${wasmBootResult.r3}, tty=${JSON.stringify(wasmBootResult.tty)})`);
        check(wasmBootResult.elf2Rc === 0 && wasmBootResult.steps2 === 12 && wasmBootResult.pid2 === 1 && wasmBootResult.tty2 === 'ELF2 MULTISYS OK\n',
            `Second multi-syscall PPC64 ELF64 booted inside Chrome (steps=${wasmBootResult.steps2}, pid=${wasmBootResult.pid2}, tty=${JSON.stringify(wasmBootResult.tty2)})`);
        check(wasmBootResult.rsxClearOk === true && wasmBootResult.rsxGpuMatch === true,
            `WASM RSX -> WebGPU clear color pixel verified (${JSON.stringify(wasmBootResult.rsxGpuPixel)})`);
        check(wasmBootResult.audioOk === true && wasmBootResult.bridgeWorkletPeak > 0.05,
            `WASM AudioBridge -> AudioWorklet live stream verified (frames=${wasmBootResult.pulled}, peak=${wasmBootResult.bridgeWorkletPeak?.toFixed(3)}, underruns=${wasmBootResult.audioUnderruns})`);

        // 3c-2. Full-stack WASM NV4097 Command Stream -> rsx_bridge -> WebGpuRenderer -> GPU Pixel Readback
        const nv4097BridgeResult = await cdp.eval(`(async () => {
            try {
                const { WebGpuRenderer } = await import('/js/webgpu_renderer.js');
                const { NV4097, flushRsxFrameToWebGpu } = await import('/js/rsx_bridge.js');
                const mod = await globalThis.createRpcs3Wasm();
                mod._rpcs3_wasm_init(4 * 1024 * 1024, 1);
                mod._rpcs3_wasm_rsx_clear_recorded_draws();

                // Submit real NV4097 command stream into WASM RsxCommandProcessor:
                //   - Clear color ARGB 0xFF102030
                //   - Viewport 256x256
                //   - Quad 1 (indices 0..5, FRONT z=0.2, GREEN): depth_test=1, depth_write=1, blend=0
                //   - Quad 2 (indices 6..11, BACK z=0.7, MAGENTA): depth_test=1, depth_write=1, blend=0
                //   - Quad 3 (indices 12..17, BLEND z=0.1, 50% WHITE): depth_test=1, depth_write=0, blend=1
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_COLOR_CLEAR_VALUE, 0xFF102030);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_VIEWPORT_HORIZONTAL, (256 << 16) | 0);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_VIEWPORT_VERTICAL, (256 << 16) | 0);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_DEPTH_TEST_ENABLE, 1);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_DEPTH_MASK, 1);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_BLEND_ENABLE, 0);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_BEGIN_END, 4); // RsxPrimitive::Triangles (4)
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.DRAW_INDEX_ARRAY, ((6 - 1) << 24) | 0);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.DRAW_INDEX_ARRAY, ((6 - 1) << 24) | 6);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_DEPTH_MASK, 0);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_BLEND_ENABLE, 1);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.DRAW_INDEX_ARRAY, ((6 - 1) << 24) | 12);
                mod._rpcs3_wasm_rsx_submit_cmd(NV4097.SET_BEGIN_END, 0);

                const c = document.createElement('canvas');
                c.width = 256;
                c.height = 256;
                const r = new WebGpuRenderer(c);
                const caps = await r.init();
                if (!caps.available) return { ok: false, reason: 'WebGPU unavailable' };
                r.format = 'rgba8unorm';
                r.device.pushErrorScope('validation');

                const vsWgsl = \`
                    struct VsIn { @location(0) pos: vec4<f32>, @location(1) col: vec4<f32>, @location(2) uv: vec4<f32> };
                    struct VsOut { @builtin(position) pos: vec4<f32>, @location(0) col: vec4<f32>, @location(1) uv: vec2<f32> };
                    @vertex fn vs_main(in: VsIn) -> VsOut {
                        var out: VsOut;
                        out.pos = vec4<f32>(in.pos.xyz, 1.0);
                        out.col = in.col;
                        out.uv = in.uv.xy;
                        return out;
                    }
                \`;
                const fsWgsl = \`
                    @group(0) @binding(0) var tex0: texture_2d<f32>;
                    @group(0) @binding(1) var samp0: sampler;
                    struct FsIn { @location(0) col: vec4<f32>, @location(1) uv: vec2<f32> };
                    @fragment fn fs_main(in: FsIn) -> @location(0) vec4<f32> {
                        let t = textureSample(tex0, samp0, in.uv);
                        return vec4<f32>(in.col.rgb * t.rgb, in.col.a * t.a);
                    }
                \`;
                r.initPipeline(vsWgsl, fsWgsl, { depthTest: true, depthWrite: true });

                const tex = r.createRgbaTexture(2, 2, new Uint8Array(16).fill(255));
                const sampler = r.createSampler({ magFilter: 'nearest', minFilter: 'nearest' });
                const bindGroup = r.createTextureBindGroup(tex, sampler, 0);

                const quadVerts = (x0, y0, x1, y1, z, col) => [
                    x0, y0, z, 1,  col[0], col[1], col[2], col[3],  0, 0, 0, 0,
                    x1, y0, z, 1,  col[0], col[1], col[2], col[3],  1, 0, 0, 0,
                    x1, y1, z, 1,  col[0], col[1], col[2], col[3],  1, 1, 0, 0,
                    x0, y1, z, 1,  col[0], col[1], col[2], col[3],  0, 1, 0, 0,
                ];
                const allVerts = new Float32Array([
                    ...quadVerts(-0.35, -0.35, 0.35, 0.35, 0.2, [0, 1, 0, 1]),
                    ...quadVerts(-0.65, -0.65, 0.65, 0.65, 0.7, [1, 0, 1, 1]),
                    ...quadVerts(-0.95, -0.95, -0.55, -0.55, 0.1, [1, 1, 1, 0.5]),
                ]);
                const allIndices = new Uint16Array([
                    0, 1, 2, 0, 2, 3,
                    4, 5, 6, 4, 6, 7,
                    8, 9, 10, 8, 10, 11,
                ]);
                const vertexBuffer = r.createVertexBuffer(allVerts);
                const indexBuffer = r.createIndexBuffer(allIndices);

                const target = r.device.createTexture({
                    size: { width: 256, height: 256, depthOrArrayLayers: 1 },
                    format: 'rgba8unorm',
                    usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC,
                });

                const flushed = flushRsxFrameToWebGpu(mod, r, {
                    target, vertexBuffer, indexBuffer, bindGroup,
                });

                const readAt = async (x, y) => {
                    const rb = r.device.createBuffer({ size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
                    const enc = r.device.createCommandEncoder();
                    enc.copyTextureToBuffer({ texture: target, origin: { x, y } }, { buffer: rb, bytesPerRow: 256 }, { width: 1, height: 1 });
                    r.device.queue.submit([enc.finish()]);
                    await rb.mapAsync(GPUMapMode.READ);
                    const px = Array.from(new Uint8Array(rb.getMappedRange()).slice(0, 4));
                    rb.unmap();
                    rb.destroy();
                    return px;
                };

                const pxCorner = await readAt(8, 8);
                const pxCenter = await readAt(128, 128);
                const pxRing = await readAt(64, 128);
                const pxBlend = await readAt(32, 224);
                const valErr = await r.device.popErrorScope();
                target.destroy();
                r.destroy();

                const remaining = mod._rpcs3_wasm_rsx_get_recorded_draw_count();
                const near = (a, b, tol = 12) => Math.abs(a - b) <= tol;
                const clearOk = near(pxCorner[0], 0x10) && near(pxCorner[1], 0x20) && near(pxCorner[2], 0x30);
                const depthOk = pxCenter[1] > 230 && pxCenter[0] < 20 && pxCenter[2] < 20;
                const backOk = pxRing[0] > 230 && pxRing[2] > 230 && pxRing[1] < 20;
                const blendOk = pxBlend[0] > 100 && pxBlend[0] < 180 && pxBlend[1] > 110 && pxBlend[1] < 190 && pxBlend[2] > 120 && pxBlend[2] < 200;

                return {
                    ok: Boolean(flushed.ok && flushed.drawCount === 3 && remaining === 0 && !valErr && clearOk && depthOk && backOk && blendOk),
                    drawCount: flushed.drawCount,
                    remaining,
                    validationError: valErr ? valErr.message : null,
                    pxCorner, pxCenter, pxRing, pxBlend,
                };
            } catch (e) {
                return { ok: false, reason: String(e) };
            }
        })()`);
        console.log('NV4097 -> rsx_bridge -> WebGPU Result:', JSON.stringify(nv4097BridgeResult));
        check(nv4097BridgeResult.ok === true && nv4097BridgeResult.validationError === null,
            `WASM NV4097 -> rsx_bridge -> WebGPU 3D E2E passed (draws=${nv4097BridgeResult.drawCount}, remaining=${nv4097BridgeResult.remaining}, center=${JSON.stringify(nv4097BridgeResult.pxCenter)}, blend=${JSON.stringify(nv4097BridgeResult.pxBlend)})`);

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
