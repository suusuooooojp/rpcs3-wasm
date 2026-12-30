import { AudioManager } from './audio_manager.js';
import { EmulatorHost } from './emulator_host.js';
import { InputManager } from './input_manager.js';
import { Iso9660StreamReader } from './iso9660_stream.js';
import { MemoryMonitor, formatMB } from './memory_monitor.js';
import { StorageManager } from './storage_manager.js';
import { WebGpuRenderer } from './webgpu_renderer.js';

const el = (id) => document.getElementById(id);

const host = new EmulatorHost();
const storage = new StorageManager();
const audio = new AudioManager();
const renderer = new WebGpuRenderer(el('rsx-canvas'));
const memMonitor = new MemoryMonitor(host);
const input = new InputManager((status) => {
    el('status-pad').textContent = status.connected
        ? `Connected (${status.count}${status.rumble ? ', Rumble' : ''})`
        : 'Disconnected';
});

let games = [];
let selectedName = null;
let viewMode = 'list';
let running = false;
let rafId = null;

function log(msg, level = 'info') {
    const pane = el('log-pane');
    const line = document.createElement('div');
    line.className = `log-${level}`;
    const ts = new Date().toTimeString().slice(0, 8);
    line.textContent = `[${ts}] ${msg}`;
    pane.appendChild(line);
    pane.scrollTop = pane.scrollHeight;
}

function renderGames() {
    const filter = (el('game-search').value || '').toLowerCase();
    const list = games.filter((g) => g.name.toLowerCase().includes(filter));
    const empty = el('empty-hint');
    const table = el('game-table');
    const grid = el('game-grid');

    empty.classList.toggle('hidden', list.length > 0);
    table.classList.toggle('hidden', viewMode !== 'list' || list.length === 0);
    grid.classList.toggle('hidden', viewMode !== 'grid' || list.length === 0);

    const tbody = el('game-tbody');
    tbody.innerHTML = '';
    grid.innerHTML = '';

    for (const g of list) {
        const tr = document.createElement('tr');
        if (g.name === selectedName) tr.classList.add('selected');
        tr.innerHTML = `
            <td>${g.name}</td>
            <td>${g.serial}</td>
            <td>${g.firmware}</td>
            <td>${g.type}</td>
            <td>${g.version}</td>
            <td>${g.category}</td>
            <td>${formatMB(g.size)}</td>
            <td>Pending Test</td>
            <td>${g.storage}</td>
        `;
        tr.addEventListener('click', () => {
            selectedName = g.name;
            renderGames();
        });
        tbody.appendChild(tr);

        const card = document.createElement('div');
        card.className = 'qt-grid-card';
        card.innerHTML = `<div class="qt-grid-icon">${g.serial}</div><div>${g.name}</div>`;
        card.addEventListener('click', () => {
            selectedName = g.name;
            renderGames();
        });
        grid.appendChild(card);
    }
}

function updateMemoryUi(snap) {
    el('mem-wasm').textContent = formatMB(snap.wasmBytes);
    el('mem-js').textContent = snap.jsBytes !== null ? formatMB(snap.jsBytes) : 'N/A';
    el('mem-gpu').textContent = formatMB(snap.gpuBudgetBytes);
    el('mem-cache').textContent = formatMB(snap.cacheBytes);
    el('mem-total').innerHTML = `<strong>${formatMB(snap.totalTracked)}</strong>`;
    el('mem-warning').textContent = snap.warning;

    const bar = el('mem-bar');
    bar.style.width = `${snap.percent.toFixed(1)}%`;
    bar.classList.remove('warn', 'danger');
    const badge = el('mem-status-badge');
    badge.className = 'badge-ok';
    if (snap.status === 'WARNING') {
        bar.classList.add('warn');
        badge.className = 'badge-warn';
    } else if (snap.status === 'EVICTING' || snap.status === 'CRITICAL') {
        bar.classList.add('danger');
        badge.className = 'badge-err';
    }
    badge.textContent = snap.status;
}

function setRunningUi(isRunning) {
    running = isRunning;
    el('btn-stop').disabled = !isRunning;
    el('btn-restart').disabled = !isRunning;
    el('play-label').textContent = isRunning ? 'Pause' : 'Play';
    el('play-icon').src = isRunning ? 'assets/icons/pause.png' : 'assets/icons/play.png';
    el('rsx-viewport').classList.toggle('visible', isRunning);
    el('status-text').textContent = isRunning ? 'Running' : 'Stopped';
}

const TRAP_LABELS = {
    0: 'None',
    1: 'Syscall',
    2: 'TrapInstruction',
    3: 'UnimplementedOpcode',
    4: 'MemoryFault',
    5: 'BudgetStop',
    6: 'Halted (Exit)'
};

function startLoop() {
    if (running) return;
    audio.resume().catch(() => {});
    setRunningUi(true);
    log('Emulation loop started (RSX WebGPU + RunBasicBlock PPU/SPU, adaptive 10ms/frame budget).', 'ok');

    let framesThisSec = 0;
    let insnsThisSec = 0;
    let lastStatTs = performance.now();

    const tick = () => {
        if (!running) return;
        const pad = input.pollPad(0);
        const step = host.stepFrame(pad);
        framesThisSec++;
        insnsThisSec += step.ppuExecuted;

        const now = performance.now();
        if (now - lastStatTs >= 500) {
            const dt = (now - lastStatTs) / 1000;
            const fps = (framesThisSec / dt).toFixed(1);
            const mips = ((insnsThisSec / dt) / 1e6).toFixed(2);
            el('status-text').textContent = `Running · ${fps} FPS · ${mips} MIPS`;
            framesThisSec = 0;
            insnsThisSec = 0;
            lastStatTs = now;
        }

        const tty = host.getTty();
        if (tty) el('tty-pane').textContent = tty;
        if (audio.workletNode) {
            const samples = host.pullAudioFrames(512);
            if (samples) audio.pushSamples(samples);
        }
        if (renderer.capabilities.available) {
            const draws = host.consumeRsxDraws();
            const clearColor = host.getRsxClearColor();
            renderer.renderDraws(draws, clearColor);
        }

        if (step.halted) {
            const label = TRAP_LABELS[step.trapReason] || `Code ${step.trapReason}`;
            const lvl = step.trapReason === 6 ? 'ok' : 'warn';
            log(`Guest stopped: ${label} at CIA=0x${step.cia.toString(16).toUpperCase()} (info=0x${step.trapInfo.toString(16).toUpperCase()}, total PPU=${host.getPpuExecuted()})`, lvl);
            stopLoop(true);
            return;
        }

        rafId = requestAnimationFrame(tick);
    };
    rafId = requestAnimationFrame(tick);
}

function stopLoop(silent = false) {
    running = false;
    if (rafId !== null) {
        cancelAnimationFrame(rafId);
        rafId = null;
    }
    setRunningUi(false);
    if (!silent) log('Emulation stopped.', 'warn');
}

function handleAction(action) {
    switch (action) {
        case 'open-file': el('file-picker').click(); break;
        case 'install-fw': el('fw-picker').click(); break;
        case 'refresh':
            storage.listFiles().then((list) => { games = list; renderGames(); log(`Game list refreshed (${list.length} item(s)).`); });
            break;
        case 'play': running ? stopLoop() : startLoop(); break;
        case 'pause':
        case 'stop': stopLoop(); break;
        case 'restart':
            stopLoop(true);
            host.reset();
            if (host.lastLoadedElf) {
                const res = host.loadElf(host.lastLoadedElf);
                if (res.ok) {
                    host.clearTty();
                    el('tty-pane').textContent = '';
                    log('Reloaded executable and restarted emulation.', 'ok');
                } else {
                    log(`Restart reload failed: ${res.error}`, 'err');
                }
            }
            startLoop();
            break;
        case 'view-list':
            viewMode = 'list';
            el('btn-view-list').classList.add('active');
            el('btn-view-grid').classList.remove('active');
            renderGames();
            break;
        case 'view-grid':
            viewMode = 'grid';
            el('btn-view-grid').classList.add('active');
            el('btn-view-list').classList.remove('active');
            renderGames();
            break;
        case 'fullscreen':
            if (!document.fullscreenElement) document.documentElement.requestFullscreen?.().catch(() => {});
            else document.exitFullscreen?.().catch(() => {});
            break;
        case 'open-settings': el('modal-settings').classList.add('open'); break;
        case 'open-pads': el('modal-pads').classList.add('open'); break;
        case 'open-about': el('modal-about').classList.add('open'); break;
        case 'clear-vfs':
            storage.clearAll().then(() => { games = []; renderGames(); log('Cleared OPFS / IndexedDB cache.', 'warn'); });
            break;
        case 'inspect-wgsl': {
            const vs = host.getDefaultVertexWgsl();
            const fs = host.getDefaultFragmentWgsl();
            el('wgsl-pane').textContent = `${vs}\n\n${fs}`;
            document.querySelector('[data-tab="wgsl"]').click();
            log('Displayed translated WGSL shaders in WGSL dock tab.');
            break;
        }
        case 'run-self-test': {
            const res = host.runQuickSelfTest();
            log(`Self-Test: ok=${res.ok} BE=${res.beRoundtrip} limit=${res.limitBytes} SIMD=${res.simd128} Pthreads=${res.pthreads}`, res.ok ? 'ok' : 'err');
            break;
        }
        default: break;
    }
}

async function boot() {
    log('Initializing RPCS3 WebAssembly Port (upstream 127867be7ace3eb40b2bdc0ac0b2e75bfedce18b)...');

    const storageBackend = await storage.init();
    log(`Storage initialized: ${storageBackend}`);

    const gpuCaps = await renderer.init();
    el('status-webgpu').textContent = gpuCaps.available ? 'WebGPU Active' : 'Unavailable (Fallback)';
    for (const w of gpuCaps.warnings) log(`RSX WebGPU: ${w}`, 'warn');

    const audioInfo = await audio.init();
    if (audioInfo.available) {
        const wl = await audio.enableWorklet();
        if (!wl.ok) log(`AudioWorklet fallback: ${wl.reason}`, 'warn');
    }
    el('status-audio').textContent = audio.state;
    log(`Audio: ${audio.state}`, audioInfo.available ? 'ok' : 'warn');

    input.start();

    const wasmInfo = await host.load(gpuCaps.available);
    if (wasmInfo.loaded) {
        if (audioInfo.available) host.setAudioSampleRate(audioInfo.sampleRate);
        if (gpuCaps.available) {
            const pr = renderer.initPipeline(host.getDefaultVertexWgsl(), host.getDefaultFragmentWgsl());
            log(`WebGPU pipeline: ${pr.ok ? 'ready' : pr.error}`, pr.ok ? 'ok' : 'warn');
        }
        el('status-text').textContent = 'Ready';
        el('status-simd').textContent = wasmInfo.runtimeFlags.simd128 ? 'ON' : 'OFF';
        el('status-threads').textContent = wasmInfo.runtimeFlags.pthreads
            ? `Pthreads (${wasmInfo.runtimeFlags.cores})`
            : 'Single (Fallback)';
        log(`WASM core loaded: ${wasmInfo.version} (SIMD128=${wasmInfo.runtimeFlags.simd128}, Pthreads=${wasmInfo.runtimeFlags.pthreads}, COOP/COEP=${wasmInfo.runtimeFlags.crossOriginIsolated})`, 'ok');
    } else {
        el('status-text').textContent = 'WASM Not Built';
        el('status-simd').textContent = '-';
        el('status-threads').textContent = '-';
        log(`WASM core could not be loaded: ${wasmInfo.reason}`, 'err');
    }

    memMonitor.start(updateMemoryUi, 1000);
    games = await storage.listFiles();
    if (wasmInfo.loaded && games.length > 0) {
        let hydrated = 0;
        for (const g of games) {
            const bytes = await storage.readFile(g.name);
            if (bytes && host.mountVfsFile(`/dev_hdd0/${g.name}`, bytes)) {
                hydrated++;
            }
        }
        if (hydrated > 0) {
            log(`Hydrated ${hydrated} persisted file(s) into LV2 /dev_hdd0/.`, 'ok');
        }
    }
    renderGames();
}

// Wire UI events
document.querySelectorAll('[data-action]').forEach((node) => {
    node.addEventListener('click', () => handleAction(node.dataset.action));
});

document.querySelectorAll('[data-close]').forEach((node) => {
    node.addEventListener('click', () => el(node.dataset.close).classList.remove('open'));
});

document.querySelectorAll('.qt-dock-tab').forEach((tab) => {
    tab.addEventListener('click', () => {
        document.querySelectorAll('.qt-dock-tab').forEach((t) => t.classList.remove('active'));
        tab.classList.add('active');
        const target = tab.dataset.tab;
        el('log-pane').classList.toggle('hidden', target !== 'log');
        el('tty-pane').classList.toggle('hidden', target !== 'tty');
        el('wgsl-pane').classList.toggle('hidden', target !== 'wgsl');
    });
});

el('game-search').addEventListener('input', renderGames);

el('file-picker').addEventListener('change', async (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    const lowerName = file.name.toLowerCase();
    const isElf = lowerName.endsWith('.elf') || lowerName.endsWith('.self');
    const isIso = lowerName.endsWith('.iso') || lowerName.endsWith('.iso.dec');

    if (isIso) {
        try {
            const reader = new Iso9660StreamReader(file);
            await reader.parse();
            const sfo = await reader.readParamSfo();
            const title = (sfo && sfo.TITLE) ? String(sfo.TITLE) : (reader.volumeId || file.name);
            const serial = (sfo && sfo.TITLE_ID) ? String(sfo.TITLE_ID) : 'HOMEBREW';
            const fw = (sfo && sfo.PS3_SYSTEM_VER) ? String(sfo.PS3_SYSTEM_VER) : '-';
            log(`Opened ISO9660 (streamed ${formatMB(reader.totalBytesRead)} of ${formatMB(file.size)}): ${title} [${serial}] (${reader.entries.length} entries)`, 'ok');

            const boot = reader.findBootExecutable();
            if (!boot) {
                log(`No boot executable (PS3_GAME/USRDIR/EBOOT.BIN or *.elf) found in ${file.name}.`, 'err');
                e.target.value = '';
                return;
            }

            const exeBytes = await reader.readFile(boot);
            await storage.saveFile(file.name, exeBytes, {
                type: 'ISO Boot',
                category: 'ISO',
                title,
                serial,
                firmware: fw
            });
            games = await storage.listFiles();
            renderGames();

            if (host.initialized) {
                // Mount small ISO files under /dev_bdvd/ (16 MB per file, 64 MB total cap)
                const MAX_MOUNT_FILE = 16 * 1024 * 1024;
                const MAX_MOUNT_TOTAL = 64 * 1024 * 1024;
                let mountedTotal = 0;
                for (const entry of reader.entries) {
                    if (entry.isDir || entry.size > MAX_MOUNT_FILE) continue;
                    if (mountedTotal + entry.size > MAX_MOUNT_TOTAL) break;
                    const data = entry.path === boot.path
                        ? exeBytes
                        : await reader.readFile(entry, MAX_MOUNT_FILE);
                    host.mountVfsFile(`/dev_bdvd/${entry.path}`, data);
                    mountedTotal += data.byteLength;
                }

                host.clearTty();
                el('tty-pane').textContent = '';
                const res = host.loadElf(exeBytes);
                if (res.ok) {
                    log(`Loaded unencrypted ${boot.path} from ${file.name} (${formatMB(exeBytes.byteLength)}). Press Play to execute.`, 'ok');
                } else {
                    log(`ISO boot failed (${boot.path}): ${res.error}`, res.isEncryptedSelf ? 'warn' : 'err');
                }
            }
        } catch (err) {
            log(`ISO parse error: ${err?.message || err}`, 'err');
        }
        e.target.value = '';
        return;
    }

    const bytes = new Uint8Array(await file.arrayBuffer());
    await storage.saveFile(file.name, bytes, { type: 'User File', category: isElf ? 'ELF' : 'Disc/PKG' });
    games = await storage.listFiles();
    renderGames();
    log(`Mounted user file into ${storage.backend}: ${file.name} (${formatMB(file.size)})`, 'ok');

    if (host.initialized) {
        host.mountVfsFile(`/dev_hdd0/${file.name}`, bytes);
    }

    if (isElf && host.initialized) {
        host.clearTty();
        el('tty-pane').textContent = '';
        const res = host.loadElf(bytes);
        if (res.ok) {
            log(`ELF64 loaded into PPU memory: ${file.name}. Press Play to execute.`, 'ok');
        } else {
            log(`ELF load failed: ${res.error}`, res.isEncryptedSelf ? 'warn' : 'err');
        }
    }
    e.target.value = '';
});

el('fw-picker').addEventListener('change', async (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    const bytes = new Uint8Array(await file.arrayBuffer());
    await storage.saveFile(file.name, bytes, { type: 'Firmware', category: 'PUP' });
    log(`Stored user-supplied firmware PUP in ${storage.backend}: ${file.name} (${formatMB(file.size)})`, 'ok');
    e.target.value = '';
});

boot();
