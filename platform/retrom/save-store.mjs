// Retrom additions: Zlib license. Case-preserving host persistence for LÖVE /save files.

export const maxSaveFiles = 4096;
export const maxSaveRawBytes = 44 * 1024 * 1024;

export function isUint8Array(value) {
  return ArrayBuffer.isView(value) && Object.prototype.toString.call(value) === "[object Uint8Array]";
}

export function cloneUint8Array(value) {
  return new Uint8Array(value.buffer, value.byteOffset, value.byteLength).slice();
}

export function normalizeSavePath(path) {
  if (typeof path !== "string") {
    throw new Error("LOVE_SAVE_PATH_INVALID");
  }
  let clean = path;
  while (clean.startsWith("/")) {
    clean = clean.slice(1);
  }
  if (
    !clean ||
    clean.length > 4096 ||
    /[\\:\x00-\x1f\x7f]/.test(clean) ||
    clean.split("/").some((part) => !part || part === "." || part === "..")
  ) {
    throw new Error("LOVE_SAVE_PATH_INVALID");
  }
  return clean;
}

export class SaveStore {
  constructor(identity, restore = null) {
    this.identity = identity;
    this.files = new Map();
    this.revision = 0;
    this.acknowledged = 0;
    this.exportedRevision = -1;

    if (restore == null) return;
    if (!Array.isArray(restore)) {
      throw new Error("LOVE_SAVE_INVALID");
    }
    for (const entry of restore) {
      if (!Array.isArray(entry) || entry.length !== 2) {
        throw new Error("LOVE_SAVE_INVALID");
      }
      const [rawPath, rawBytes] = entry;
      const clean = normalizeSavePath(rawPath);
      if (!isUint8Array(rawBytes)) {
        throw new Error("LOVE_SAVE_INVALID");
      }
      if (this.files.has(clean)) {
        throw new Error("LOVE_SAVE_INVALID");
      }
      this.files.set(clean, cloneUint8Array(rawBytes));
    }
    this.checkLimits();
  }

  entries() {
    return [...this.files.entries()]
      .sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
      .map(([path, bytes]) => ({path, bytes}));
  }

  checkLimits() {
    if (this.files.size > maxSaveFiles) {
      throw new Error("LOVE_SAVE_LIMIT");
    }
    let total = 0;
    for (const bytes of this.files.values()) {
      total += bytes.byteLength;
      if (total > maxSaveRawBytes) {
        throw new Error("LOVE_SAVE_LIMIT");
      }
    }
  }

  write(path, bytes) {
    const clean = normalizeSavePath(path);
    const copy = isUint8Array(bytes) ? cloneUint8Array(bytes) : new Uint8Array(bytes);
    const prev = this.files.get(clean);
    if (
      prev &&
      prev.byteLength === copy.byteLength &&
      prev.every((b, idx) => b === copy[idx])
    ) {
      return;
    }
    this.files.set(clean, copy);
    try {
      this.checkLimits();
    } catch (err) {
      if (prev) this.files.set(clean, prev);
      else this.files.delete(clean);
      throw err;
    }
    this.revision += 1;
  }

  remove(path) {
    const clean = normalizeSavePath(path);
    if (this.files.delete(clean)) {
      this.revision += 1;
    }
  }

  status() {
    let progress = false;
    for (const bytes of this.files.values()) {
      if (bytes.byteLength > 0) {
        progress = true;
        break;
      }
    }
    const dirty = this.revision !== this.acknowledged;
    return {
      progress,
      revision: String(this.revision),
      changed: progress && dirty,
    };
  }

  acknowledge(revision) {
    if (String(this.revision) === revision) {
      this.acknowledged = this.revision;
    }
  }

  export() {
    if (!this.status().progress) {
      throw new Error("LOVE_NO_SAVE");
    }
    this.checkLimits();
    const files = [...this.files.entries()]
      .sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
      .map(([path, bytes]) => /** @type {readonly [string, Uint8Array]} */ ([path, bytes.slice()]));
    const unchanged = this.exportedRevision === this.revision;
    this.exportedRevision = this.revision;
    return {
      files,
      revision: String(this.revision),
      ...(unchanged ? {screenshot: "UNCHANGED"} : {}),
    };
  }
}
