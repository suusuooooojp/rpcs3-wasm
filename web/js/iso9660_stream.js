/**
 * Streaming ISO9660 + PS3 PARAM.SFO reader using File.slice().
 *
 * Reads only the Primary Volume Descriptor, directory extents, and requested
 * files on demand so multi-GB unencrypted .iso / .iso.dec images can be
 * inspected and booted (if their executable is an unencrypted PPC64 ELF64)
 * without loading the entire disc image into browser or WASM memory.
 *
 * Note: Encrypted SELF/SPRX executables (magic "SCE\0") are NEVER decrypted
 * and are rejected downstream by the WASM ELF loader (-2).
 */

export const ISO_SECTOR_SIZE = 2048;
const PVD_START_SECTOR = 16;
const MAX_PVD_SCAN_SECTORS = 16;
const MAX_ENTRIES = 4096;
const MAX_DIR_DEPTH = 16;
export const DEFAULT_MAX_FILE_BYTES = 64 * 1024 * 1024; // 64 MiB

const textDecoder = new TextDecoder('utf-8');

function readLe32(bytes, offset) {
    return (
        (bytes[offset]) |
        (bytes[offset + 1] << 8) |
        (bytes[offset + 2] << 16) |
        (bytes[offset + 3] << 24)
    ) >>> 0;
}

function readLe16(bytes, offset) {
    return (bytes[offset] | (bytes[offset + 1] << 8)) >>> 0;
}

function normalizeIsoName(bytes, offset, length) {
    let raw = '';
    for (let i = 0; i < length; i++) {
        raw += String.fromCharCode(bytes[offset + i]);
    }
    const semi = raw.indexOf(';');
    if (semi >= 0) raw = raw.slice(0, semi);
    while (raw.endsWith('.')) raw = raw.slice(0, -1);
    return raw;
}

function normalizeQueryPath(p) {
    let out = String(p || '').replace(/^\/+/, '');
    const semi = out.indexOf(';');
    if (semi >= 0) out = out.slice(0, semi);
    return out.toLowerCase();
}

function trimSpaces(bytes, offset, length) {
    let end = offset + length;
    while (end > offset && (bytes[end - 1] === 0x20 || bytes[end - 1] === 0x00)) {
        end--;
    }
    return textDecoder.decode(bytes.subarray(offset, end));
}

/**
 * Parse a PS3 PARAM.SFO binary into a plain key/value object.
 * @param {Uint8Array} bytes
 * @returns {Record<string, string|number>|null}
 */
export function parseParamSfo(bytes) {
    if (!bytes || bytes.byteLength < 20) return null;
    if (bytes[0] !== 0x00 || bytes[1] !== 0x50 || bytes[2] !== 0x53 || bytes[3] !== 0x46) {
        return null; // "\0PSF"
    }
    const keyTableStart = readLe32(bytes, 8);
    const dataTableStart = readLe32(bytes, 12);
    const tablesEntries = readLe32(bytes, 16);
    if (tablesEntries > 1024 || 20 + tablesEntries * 16 > bytes.byteLength) {
        return null;
    }
    const out = {};
    for (let i = 0; i < tablesEntries; i++) {
        const off = 20 + i * 16;
        const keyOffset = readLe16(bytes, off);
        const dataFmt = readLe16(bytes, off + 2);
        const dataLen = readLe32(bytes, off + 4);
        const dataOffset = readLe32(bytes, off + 12);

        const absKey = keyTableStart + keyOffset;
        if (absKey >= bytes.byteLength) continue;
        let keyEnd = absKey;
        while (keyEnd < bytes.byteLength && bytes[keyEnd] !== 0x00) keyEnd++;
        const key = textDecoder.decode(bytes.subarray(absKey, keyEnd));

        const absData = dataTableStart + dataOffset;
        if (absData > bytes.byteLength || dataLen > bytes.byteLength - absData) continue;

        if (dataFmt === 0x0404 && dataLen >= 4) {
            out[key] = readLe32(bytes, absData);
        } else {
            let strEnd = absData + dataLen;
            while (strEnd > absData && bytes[strEnd - 1] === 0x00) strEnd--;
            out[key] = textDecoder.decode(bytes.subarray(absData, strEnd));
        }
    }
    return out;
}

export class Iso9660StreamReader {
    /**
     * @param {{ size: number, slice: (start: number, end: number) => { arrayBuffer: () => Promise<ArrayBuffer> } }} file
     */
    constructor(file) {
        this.file = file;
        this.volumeId = '';
        this.entries = [];
        this.totalBytesRead = 0;
    }

    async _readRange(offset, length) {
        if (offset < 0 || length < 0 || offset + length > this.file.size) {
            throw new Error(`ISO read out of bounds (offset=${offset}, length=${length}, size=${this.file.size})`);
        }
        if (length === 0) return new Uint8Array(0);
        const buf = await this.file.slice(offset, offset + length).arrayBuffer();
        this.totalBytesRead += buf.byteLength;
        return new Uint8Array(buf);
    }

    async parse() {
        this.volumeId = '';
        this.entries = [];
        if (!this.file || this.file.size < (PVD_START_SECTOR + 1) * ISO_SECTOR_SIZE) {
            throw new Error('ISO image is empty or smaller than 17 sectors (34 KiB).');
        }

        let pvd = null;
        for (let i = 0; i < MAX_PVD_SCAN_SECTORS; i++) {
            const sectorOff = (PVD_START_SECTOR + i) * ISO_SECTOR_SIZE;
            if (sectorOff + ISO_SECTOR_SIZE > this.file.size) break;
            const vd = await this._readRange(sectorOff, ISO_SECTOR_SIZE);
            const sigOk =
                vd[1] === 0x43 && vd[2] === 0x44 && vd[3] === 0x30 &&
                vd[4] === 0x30 && vd[5] === 0x31 && vd[6] === 0x01;
            if (!sigOk) break;
            if (vd[0] === 0x01) {
                pvd = vd;
                break;
            }
            if (vd[0] === 0xFF) break;
        }
        if (!pvd) {
            throw new Error('Invalid ISO9660 image: Primary Volume Descriptor (CD001) not found.');
        }

        this.volumeId = trimSpaces(pvd, 40, 32);
        const rootLen = pvd[156];
        if (rootLen < 34) {
            throw new Error('Invalid ISO9660 root directory record.');
        }
        const rootLba = readLe32(pvd, 158);
        const rootSize = readLe32(pvd, 166);
        const visited = new Set();
        await this._parseDirectory(rootLba, rootSize, '', 0, visited);
        return true;
    }

    async _parseDirectory(lba, dirSize, prefix, depth, visited) {
        if (depth > MAX_DIR_DEPTH || this.entries.length >= MAX_ENTRIES) return;
        if (visited.has(lba)) return;
        if (dirSize > 16 * 1024 * 1024) {
            throw new Error(`Directory extent exceeds safety limit (${dirSize} bytes).`);
        }
        const startOff = lba * ISO_SECTOR_SIZE;
        if (startOff + dirSize > this.file.size) {
            throw new Error(`Directory extent out of bounds (lba=${lba}, size=${dirSize}).`);
        }
        visited.add(lba);
        const data = await this._readRange(startOff, dirSize);

        let pos = 0;
        while (pos < dirSize && this.entries.length < MAX_ENTRIES) {
            const recLen = data[pos];
            if (recLen === 0) {
                const nextSector = (Math.floor(pos / ISO_SECTOR_SIZE) + 1) * ISO_SECTOR_SIZE;
                if (nextSector <= pos) break;
                pos = nextSector;
                continue;
            }
            if (recLen < 34 || pos + recLen > dirSize) {
                throw new Error('Corrupt ISO9660 directory record length.');
            }
            const entryLba = readLe32(data, pos + 2);
            const entrySize = readLe32(data, pos + 10);
            const flags = data[pos + 25];
            const idLen = data[pos + 32];
            if (33 + idLen > recLen) {
                throw new Error('Corrupt ISO9660 directory identifier length.');
            }
            const isDir = (flags & 0x02) !== 0;
            const isDot = idLen === 1 && (data[pos + 33] === 0x00 || data[pos + 33] === 0x01);
            if (!isDot && idLen > 0) {
                const name = normalizeIsoName(data, pos + 33, idLen);
                if (name) {
                    const path = prefix ? `${prefix}/${name}` : name;
                    this.entries.push({ path, lba: entryLba, size: entrySize, isDir });
                    if (isDir) {
                        await this._parseDirectory(entryLba, entrySize, path, depth + 1, visited);
                    }
                }
            }
            pos += recLen;
        }
    }

    findFile(path) {
        const target = normalizeQueryPath(path);
        return this.entries.find((e) => !e.isDir && normalizeQueryPath(e.path) === target) || null;
    }

    findBootExecutable() {
        return (
            this.findFile('PS3_GAME/USRDIR/EBOOT.BIN') ||
            this.findFile('PS3_GAME/USRDIR/BOOT.BIN') ||
            this.entries.find((e) => !e.isDir && e.path.toLowerCase().endsWith('.elf')) ||
            null
        );
    }

    async readFile(entry, maxBytes = DEFAULT_MAX_FILE_BYTES) {
        if (!entry || entry.isDir) {
            throw new Error('Cannot read directory entry as file.');
        }
        if (entry.size > maxBytes) {
            throw new Error(`File "${entry.path}" (${entry.size} bytes) exceeds safety cap (${maxBytes} bytes).`);
        }
        const offset = entry.lba * ISO_SECTOR_SIZE;
        return this._readRange(offset, entry.size);
    }

    async readParamSfo() {
        const entry = this.findFile('PS3_GAME/PARAM.SFO');
        if (!entry) return null;
        const bytes = await this.readFile(entry, 1024 * 1024);
        return parseParamSfo(bytes);
    }
}
