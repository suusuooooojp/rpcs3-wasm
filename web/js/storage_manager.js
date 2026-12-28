// Browser VFS Storage Manager using OPFS (primary) with IndexedDB fallback.
const DB_NAME = 'rpcs3_wasm_vfs';
const DB_VERSION = 1;
const STORE_FILES = 'files';

export class StorageManager {
    constructor() {
        this.db = null;
        this.opfsRoot = null;
        this.backend = 'memory';
        this.memoryFiles = new Map();
    }

    async init(preferred = 'auto') {
        if (preferred === 'auto' && typeof navigator !== 'undefined' && navigator.storage?.getDirectory) {
            try {
                this.opfsRoot = await navigator.storage.getDirectory();
                this.backend = 'OPFS';
            } catch {
                this.opfsRoot = null;
            }
        }

        if (typeof indexedDB !== 'undefined') {
            try {
                this.db = await this._openIdb();
                if (this.backend === 'memory') this.backend = 'IndexedDB';
            } catch {
                this.db = null;
            }
        }
        return this.backend;
    }

    _openIdb() {
        return new Promise((resolve, reject) => {
            const req = indexedDB.open(DB_NAME, DB_VERSION);
            req.onupgradeneeded = () => {
                const db = req.result;
                if (!db.objectStoreNames.contains(STORE_FILES)) {
                    db.createObjectStore(STORE_FILES, { keyPath: 'name' });
                }
            };
            req.onsuccess = () => resolve(req.result);
            req.onerror = () => reject(req.error);
        });
    }

    async saveFile(name, dataBytes, meta = {}) {
        const record = {
            name,
            size: dataBytes.byteLength ?? dataBytes.length,
            type: meta.type || 'Game/ELF',
            category: meta.category || 'Homebrew',
            serial: meta.serial || 'USER00001',
            firmware: meta.firmware || '4.91',
            version: meta.version || '01.00',
            storage: this.backend,
            updatedAt: Date.now()
        };

        if (this.opfsRoot) {
            try {
                const handle = await this.opfsRoot.getFileHandle(name, { create: true });
                const writable = await handle.createWritable();
                await writable.write(dataBytes);
                await writable.close();
                record.storage = 'OPFS';
            } catch {
                // fall through to IndexedDB
            }
        }

        if (this.db) {
            await new Promise((resolve, reject) => {
                const tx = this.db.transaction(STORE_FILES, 'readwrite');
                tx.objectStore(STORE_FILES).put({ ...record, bytes: this.opfsRoot ? null : dataBytes });
                tx.oncomplete = () => resolve();
                tx.onerror = () => reject(tx.error);
            });
            return record;
        }

        this.memoryFiles.set(name, { ...record, bytes: dataBytes });
        return record;
    }

    async listFiles() {
        if (this.db) {
            return new Promise((resolve, reject) => {
                const tx = this.db.transaction(STORE_FILES, 'readonly');
                const req = tx.objectStore(STORE_FILES).getAll();
                req.onsuccess = () => resolve(req.result || []);
                req.onerror = () => reject(req.error);
            });
        }
        return Array.from(this.memoryFiles.values());
    }

    async readFile(name) {
        if (this.opfsRoot) {
            try {
                const handle = await this.opfsRoot.getFileHandle(name);
                const file = await handle.getFile();
                return new Uint8Array(await file.arrayBuffer());
            } catch {
                // fall through to IndexedDB / memory
            }
        }
        if (this.db) {
            const rec = await new Promise((resolve, reject) => {
                const tx = this.db.transaction(STORE_FILES, 'readonly');
                const req = tx.objectStore(STORE_FILES).get(name);
                req.onsuccess = () => resolve(req.result || null);
                req.onerror = () => reject(req.error);
            });
            if (rec?.bytes) {
                return rec.bytes instanceof Uint8Array ? rec.bytes : new Uint8Array(rec.bytes);
            }
        }
        const mem = this.memoryFiles.get(name);
        if (mem?.bytes) {
            return mem.bytes instanceof Uint8Array ? mem.bytes : new Uint8Array(mem.bytes);
        }
        return null;
    }

    async clearAll() {
        this.memoryFiles.clear();
        if (this.db) {
            await new Promise((resolve, reject) => {
                const tx = this.db.transaction(STORE_FILES, 'readwrite');
                tx.objectStore(STORE_FILES).clear();
                tx.oncomplete = () => resolve();
                tx.onerror = () => reject(tx.error);
            });
        }
        if (this.opfsRoot && this.opfsRoot.values) {
            try {
                for await (const entry of this.opfsRoot.values()) {
                    await this.opfsRoot.removeEntry(entry.name, { recursive: true });
                }
            } catch {
                // ignore cleanup errors on restricted browsers
            }
        }
    }
}
