// tools/market/crypto.cjs - Zero-dependency crypto, canonical payload, header parser,
// and strict 24x24 BMP validator for the Ember Pocket Cart Market API (v1).
// Pure 7-bit ASCII. CommonJS module.
'use strict';

const crypto = require('crypto');

const OFFICIAL_PUBKEY_HEX = '2ed6aa1a25f9c56eac83ff62da85bc542d291921929f669b0768525bedd31a56';
const OFFICIAL_PUBKEYS = [OFFICIAL_PUBKEY_HEX];

const MAX_SOURCE_BYTES = 1048576; // 1 MiB (matches ember::console::kMaxSourceBytes)
const MAX_ICON_BYTES = 262144;    // 256 KiB (matches ember::console::kMaxBmpBytes)
const RUNTIME_VERSION_STR = '1.3.0';
const RUNTIME_VERSION_CODE = 10300;
const RUNTIME_URL = 'https://ember.segfault.site/';

// PKCS#8 DER prefix for a 32-byte raw Ed25519 private seed (RFC 8410)
const ED25519_PKCS8_PREFIX = Buffer.from('302e020100300506032b657004220420', 'hex');
// SPKI DER prefix for a 32-byte raw Ed25519 public key (RFC 8410)
const ED25519_SPKI_PREFIX = Buffer.from('302a300506032b6570032100', 'hex');

function sha256Hex(data) {
  const buf = Buffer.isBuffer(data) ? data : Buffer.from(String(data), 'utf8');
  return crypto.createHash('sha256').update(buf).digest('hex');
}

function isValidHex(str, byteLen) {
  if (typeof str !== 'string') return false;
  if (str.length !== byteLen * 2) return false;
  return /^[0-9a-f]+$/.test(str);
}

// A slug is a key of plain objects (counters, overrides, tombstones): a name that is already on every object ("constructor") must not be one.
function isValidSlug(slug) {
  return typeof slug === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(slug) && !(slug in Object.prototype) && slug !== 'prototype';
}

function isValidSemver(ver) {
  if (typeof ver !== 'string') return false;
  const m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(ver);
  if (!m) return false;
  return Number(m[1]) <= 99 && Number(m[2]) <= 99 && Number(m[3]) <= 99;
}

function parseVersionCode(ver) {
  if (!isValidSemver(ver)) return 0;
  const parts = ver.split('.').map(Number);
  return parts[0] * 10000 + parts[1] * 100 + parts[2];
}

function isPositiveInt(v) {
  return typeof v === 'number' && Number.isInteger(v) && v > 0 && v <= 2147483647;
}

function isPrintableAscii(str, minLen, maxLen) {
  if (typeof str !== 'string') return false;
  if (str.length < minLen || str.length > maxLen) return false;
  for (let i = 0; i < str.length; i++) {
    const c = str.charCodeAt(i);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

function isValidTag(tag) {
  return typeof tag === 'string' && /^[A-Z0-9_-]{1,10}$/.test(tag);
}

function normalizeSeed(seedHexOrBuf) {
  if (Buffer.isBuffer(seedHexOrBuf)) {
    if (seedHexOrBuf.length !== 32) throw new Error('Ed25519 seed must be 32 bytes');
    return seedHexOrBuf;
  }
  if (!isValidHex(seedHexOrBuf, 32)) throw new Error('Ed25519 seed must be 64 lowercase hex chars');
  return Buffer.from(seedHexOrBuf, 'hex');
}

function ed25519KeypairFromSeed(seedHexOrBuf) {
  const seed = normalizeSeed(seedHexOrBuf);
  const pkcs8 = Buffer.concat([ED25519_PKCS8_PREFIX, seed]);
  const privateKey = crypto.createPrivateKey({ key: pkcs8, format: 'der', type: 'pkcs8' });
  const publicKey = crypto.createPublicKey(privateKey);
  const spki = publicKey.export({ format: 'der', type: 'spki' });
  if (spki.length !== ED25519_SPKI_PREFIX.length + 32 ||
      !spki.subarray(0, ED25519_SPKI_PREFIX.length).equals(ED25519_SPKI_PREFIX)) {
    throw new Error('unexpected Ed25519 SPKI layout');
  }
  const pubRaw = spki.subarray(ED25519_SPKI_PREFIX.length);
  return {
    seedHex: seed.toString('hex'),
    pubkeyHex: pubRaw.toString('hex'),
    privateKey,
    publicKey,
  };
}

function generateKeypair() {
  return ed25519KeypairFromSeed(crypto.randomBytes(32));
}

function canonicalPayload(meta) {
  if (!meta || typeof meta !== 'object') throw new Error('meta must be an object');
  const kind = meta.kind === 'bootloader' ? 'bootloader' : 'game';
  if (!isValidSlug(meta.slug)) throw new Error('invalid slug');
  if (!isValidSemver(meta.version)) throw new Error('invalid version');
  if (!isPositiveInt(meta.version_code)) throw new Error('invalid version_code');
  const minRt = meta.min_runtime_version === undefined ? 10000 : meta.min_runtime_version;
  if (!isPositiveInt(minRt)) throw new Error('invalid min_runtime_version');
  if (!isValidHex(meta.sha256, 32)) throw new Error('invalid sha256');
  const iconHash = (meta.icon_sha256 && meta.icon_sha256 !== 'none') ? meta.icon_sha256 : 'none';
  if (iconHash !== 'none' && !isValidHex(iconHash, 32)) throw new Error('invalid icon_sha256');

  return (
    'ember-market-sig-v1\n' +
    'kind:' + kind + '\n' +
    'slug:' + meta.slug + '\n' +
    'version:' + meta.version + '\n' +
    'version_code:' + String(meta.version_code) + '\n' +
    'min_runtime_version:' + String(minRt) + '\n' +
    'sha256:' + meta.sha256 + '\n' +
    'icon_sha256:' + iconHash + '\n'
  );
}

function signPayload(payloadBufOrStr, seedHexOrBuf) {
  const kp = ed25519KeypairFromSeed(seedHexOrBuf);
  const buf = Buffer.isBuffer(payloadBufOrStr) ? payloadBufOrStr : Buffer.from(String(payloadBufOrStr), 'utf8');
  const sig = crypto.sign(null, buf, kp.privateKey);
  return { pubkey: kp.pubkeyHex, signature: sig.toString('hex') };
}

function verifyPayload(payloadBufOrStr, sigHex, pubkeyHex) {
  try {
    if (!isValidHex(sigHex, 64) || !isValidHex(pubkeyHex, 32)) return false;
    const pubDer = Buffer.concat([ED25519_SPKI_PREFIX, Buffer.from(pubkeyHex, 'hex')]);
    const publicKey = crypto.createPublicKey({ key: pubDer, format: 'der', type: 'spki' });
    const buf = Buffer.isBuffer(payloadBufOrStr) ? payloadBufOrStr : Buffer.from(String(payloadBufOrStr), 'utf8');
    const sigBuf = Buffer.from(sigHex, 'hex');
    return crypto.verify(null, buf, publicKey, sigBuf);
  } catch (e) {
    return false;
  }
}

function signCartMeta(meta, seedHexOrBuf) {
  const payload = canonicalPayload(meta);
  const res = signPayload(payload, seedHexOrBuf);
  return { pubkey: res.pubkey, signature: res.signature, payload };
}

// A second signature, over the words a release shows (title, author, tag, summary, changelog) and its shell, besides the
// fields the first one covers. A release signed with an official key and published without an administrator's session carries it.
function metaPayload(meta) {
  const q = (v) => JSON.stringify(typeof v === 'string' ? v : '');
  return (
    'ember-market-meta-v1\n' + canonicalPayload(meta) +
    'title:' + q(meta.title) + '\n' +
    'author:' + q(meta.author) + '\n' +
    'tag:' + q(typeof meta.tag === 'string' ? meta.tag : (meta.kind === 'bootloader' ? 'SYSTEM' : 'GAME')) + '\n' +   // the default a release gets when it names none
    'summary:' + q(meta.summary) + '\n' +
    'changelog:' + q(meta.changelog) + '\n' +
    'shell:' + (meta.shell === 'plus' ? 'plus' : 'pocket') + '\n'
  );
}

function signCartMetaFull(meta, seedHexOrBuf) {
  const first = signCartMeta(meta, seedHexOrBuf);
  const second = signPayload(metaPayload(meta), seedHexOrBuf);
  return { pubkey: first.pubkey, signature: first.signature, meta_signature: second.signature, payload: first.payload };
}

function verifyMetaSignature(meta) {
  try {
    return verifyPayload(metaPayload(meta), meta.meta_signature, meta.pubkey);
  } catch (e) {
    return false;
  }
}

function verifyCartMeta(meta) {
  try {
    if (!meta || !meta.pubkey || !meta.signature) return false;
    const payload = canonicalPayload(meta);
    return verifyPayload(payload, meta.signature, meta.pubkey);
  } catch (e) {
    return false;
  }
}

function parseCartHeaders(sourceText) {
  const out = {};
  if (typeof sourceText !== 'string') return out;
  const lines = sourceText.split(/\r?\n/, 32);
  for (let i = 0; i < lines.length; i++) {
    const m = /^\s*\/\/\s*@cart\.([a-z_]+)\s*:\s*(.+?)\s*$/.exec(lines[i]);
    if (!m) continue;
    const key = m[1];
    const val = m[2].trim();
    if (key === 'version_code' || key === 'min_runtime_version') {
      if (/^\d+$/.test(val)) out[key] = parseInt(val, 10);
    } else if (['title', 'author', 'tag', 'summary', 'changelog', 'version', 'kind', 'slug'].includes(key)) {
      out[key] = val;
    }
  }
  return out;
}

function validateCartSource(textOrBuf) {
  const buf = Buffer.isBuffer(textOrBuf) ? textOrBuf : Buffer.from(String(textOrBuf || ''), 'utf8');
  if (buf.length === 0) return { ok: false, status: 400, error: 'cart source is empty' };
  if (buf.length > MAX_SOURCE_BYTES) {
    return { ok: false, status: 413, error: 'cart source exceeds max size (' + MAX_SOURCE_BYTES + ' bytes)' };
  }
  for (let i = 0; i < buf.length; i++) {
    if (buf[i] === 0) return { ok: false, status: 400, error: 'cart source contains NUL byte' };
  }
  return { ok: true, buf, sha256: sha256Hex(buf) };
}

function validateBmp24x24(buf) {
  if (!Buffer.isBuffer(buf)) return { ok: false, error: 'icon is not a Buffer' };
  if (buf.length < 54) return { ok: false, error: 'BMP too small' };
  if (buf.length > MAX_ICON_BYTES) return { ok: false, error: 'BMP exceeds max size' };
  if (buf[0] !== 0x42 || buf[1] !== 0x4d) return { ok: false, error: 'invalid BMP magic' };

  const bfOff = buf.readUInt32LE(10);
  const biSize = buf.readUInt32LE(14);
  if (biSize < 40) return { ok: false, error: 'unsupported BMP DIB header size' };
  if (14 + biSize > buf.length) return { ok: false, error: 'truncated BMP DIB header' };
  if (bfOff < 14 + biSize || bfOff >= buf.length) return { ok: false, error: 'invalid BMP pixel offset' };

  const w = buf.readInt32LE(18);
  const hRaw = buf.readInt32LE(22);
  if (hRaw === -2147483648) return { ok: false, error: 'invalid BMP height' };
  const h = Math.abs(hRaw);
  if (w !== 24 || h !== 24) return { ok: false, error: 'BMP icon must be exactly 24x24 (got ' + w + 'x' + h + ')' };

  const planes = buf.readUInt16LE(26);
  const bpp = buf.readUInt16LE(28);
  const compression = buf.readUInt32LE(30);
  if (planes !== 1) return { ok: false, error: 'BMP planes must be 1' };
  if (bpp !== 8 && bpp !== 24 && bpp !== 32) return { ok: false, error: 'BMP bpp must be 8, 24, or 32' };
  if (compression !== 0) return { ok: false, error: 'BMP must be uncompressed BI_RGB' };

  const rowBytes = Math.floor((w * bpp + 31) / 32) * 4;
  const pixelBytes = rowBytes * h;
  if (bfOff + pixelBytes > buf.length) return { ok: false, error: 'truncated BMP pixel data' };

  if (bpp === 8) {
    const clrUsed = buf.readUInt32LE(46);
    const numColors = clrUsed === 0 ? 256 : clrUsed;
    if (numColors === 0 || numColors > 256) return { ok: false, error: 'invalid 8-bit BMP palette count' };
    if (14 + biSize + numColors * 4 > bfOff) return { ok: false, error: 'truncated 8-bit BMP palette' };
    for (let y = 0; y < h; y++) {
      const rowOff = bfOff + y * rowBytes;
      for (let x = 0; x < w; x++) {
        if (buf[rowOff + x] >= numColors) return { ok: false, error: '8-bit BMP palette index out of bounds' };
      }
    }
  }

  return { ok: true, width: w, height: h, bpp, sha256: sha256Hex(buf) };
}

function validateAndNormalizeEntry(raw, sourceBuf, iconBuf, officialPubKeys) {
  if (!raw || typeof raw !== 'object') return { ok: false, status: 400, error: 'invalid metadata object' };
  const kind = raw.kind === undefined ? 'game' : raw.kind;
  if (kind !== 'game' && kind !== 'bootloader') {
    return { ok: false, status: 400, error: 'kind must be "game" or "bootloader"' };
  }
  const slug = raw.slug;
  if (!isValidSlug(slug)) {
    return { ok: false, status: 400, error: 'invalid slug (must match ^[a-z][a-z0-9_-]{0,31}$)' };
  }

  const isBootSlug = slug === 'launcher' || slug === 'bootloader';
  if (kind === 'bootloader' && slug !== 'launcher') {
    return { ok: false, status: 403, error: 'bootloader releases must use slug "launcher"' };
  }
  if (isBootSlug && kind !== 'bootloader') {
    return { ok: false, status: 403, error: 'slug "' + slug + '" is reserved for signed bootloader releases' };
  }

  const title = raw.title;
  const author = raw.author;
  const tag = raw.tag === undefined ? (kind === 'bootloader' ? 'SYSTEM' : 'GAME') : raw.tag;
  const summary = raw.summary === undefined ? '' : raw.summary;
  const changelog = raw.changelog === undefined ? '' : raw.changelog;
  const version = raw.version;
  const versionCode = raw.version_code;
  const minRuntime = raw.min_runtime_version === undefined ? 10000 : raw.min_runtime_version;

  if (!isPrintableAscii(title, 1, 32)) return { ok: false, status: 400, error: 'title must be 1..32 printable ASCII chars' };
  if (!isPrintableAscii(author, 1, 20)) return { ok: false, status: 400, error: 'author must be 1..20 printable ASCII chars' };
  if (!isValidTag(tag)) return { ok: false, status: 400, error: 'tag must match ^[A-Z0-9_-]{1,10}$' };
  if (!isPrintableAscii(summary, 0, 140)) return { ok: false, status: 400, error: 'summary must be 0..140 printable ASCII chars' };
  if (!isPrintableAscii(changelog, 0, 140)) return { ok: false, status: 400, error: 'changelog must be 0..140 printable ASCII chars' };
  if (!isValidSemver(version)) return { ok: false, status: 400, error: 'version must be MAJOR.MINOR.PATCH' };
  if (!isPositiveInt(versionCode)) return { ok: false, status: 400, error: 'version_code must be a positive integer' };
  if (!isPositiveInt(minRuntime)) return { ok: false, status: 400, error: 'min_runtime_version must be a positive integer' };

  const srcCheck = validateCartSource(sourceBuf);
  if (!srcCheck.ok) return srcCheck;
  if (raw.sha256 !== undefined && raw.sha256 !== srcCheck.sha256) {
    return { ok: false, status: 400, error: 'sha256 mismatch with cart source' };
  }

  let hasIcon = false;
  let iconSizeBytes = 0;
  let iconSha256 = 'none';
  if (iconBuf && iconBuf.length > 0) {
    const bmpCheck = validateBmp24x24(iconBuf);
    if (!bmpCheck.ok) return { ok: false, status: 400, error: bmpCheck.error };
    if (raw.icon_sha256 !== undefined && raw.icon_sha256 !== 'none' && raw.icon_sha256 !== bmpCheck.sha256) {
      return { ok: false, status: 400, error: 'icon_sha256 mismatch with icon BMP' };
    }
    hasIcon = true;
    iconSizeBytes = iconBuf.length;
    iconSha256 = bmpCheck.sha256;
  } else if (raw.icon_sha256 !== undefined && raw.icon_sha256 !== '' && raw.icon_sha256 !== 'none') {
    return { ok: false, status: 400, error: 'icon_sha256 provided without icon BMP' };
  }

  const pubkey = typeof raw.pubkey === 'string' ? raw.pubkey : '';
  const signature = typeof raw.signature === 'string' ? raw.signature : '';
  const officialList = Array.isArray(officialPubKeys) ? officialPubKeys : OFFICIAL_PUBKEYS;

  const entry = {
    kind,
    slug,
    title,
    author,
    tag,
    summary,
    changelog,
    version,
    version_code: versionCode,
    min_runtime_version: minRuntime,
    size_bytes: srcCheck.buf.length,
    sha256: srcCheck.sha256,
    has_icon: hasIcon,
    icon_size_bytes: iconSizeBytes,
    icon_sha256: iconSha256,
    official: false,
    pubkey,
    signature,
    cart_url: 'carts/' + slug + '/cart.ember',
    icon_url: hasIcon ? ('carts/' + slug + '/icon.bmp') : '',
  };

  let sigVerified = false;
  if (pubkey || signature) {
    if (!pubkey || !signature) {
      return { ok: false, status: 400, error: 'both pubkey and signature are required when signing' };
    }
    if (!verifyCartMeta(entry)) {
      return { ok: false, status: 400, error: 'invalid Ed25519 signature' };
    }
    sigVerified = true;
    entry.official = officialList.includes(pubkey);
  }

  if (kind === 'bootloader' && (!sigVerified || !entry.official)) {
    return { ok: false, status: 403, error: 'bootloader releases require a valid official Ed25519 signature' };
  }

  return { ok: true, entry, sigVerified };
}

// Limits that keep the public list inside what the store and the clients accept (the Pages Function has the same numbers).
const MAX_COMMUNITY_CARTS_DEFAULT = 300;
const MAX_CARTS_PER_AUTHOR = 20;
const AI_DAILY_PER_SENDER = 20;
const AI_DAILY_ALL_DEFAULT = 300;
const AI_STRING_MAX_CHARS = 4000;   // what the AI reviewer is shown of strings (the Pages Function has the same numbers)
const AI_STRINGS_MAX = 1024;
const AI_STRINGS_TOTAL_MAX = 60000;

// Author names that read as the Market itself: for official carts and admins only.
const RESERVED_AUTHOR_NAMES = new Set(['emberteam', 'ember', 'emberpocket', 'emberlang', 'emberofficial', 'official', 'embermarket']);
function isReservedAuthorName(name) {
  return RESERVED_AUTHOR_NAMES.has(String(name || '').toLowerCase().replace(/[^a-z0-9]/g, ''));
}

// Fields only the owner and the moderators may see: the account behind a cart, the reviewer's report and the moderator's note.
const PRIVATE_CART_FIELDS = ['owner_id', 'owner_handle', 'ai_review', 'review_note', 'decided_by'];
function publicCart(cart) {
  const out = Object.assign({}, cart);
  for (const k of PRIVATE_CART_FIELDS) delete out[k];
  return out;
}

module.exports = {
  MAX_COMMUNITY_CARTS_DEFAULT,
  MAX_CARTS_PER_AUTHOR,
  AI_DAILY_PER_SENDER,
  AI_DAILY_ALL_DEFAULT,
  AI_STRING_MAX_CHARS,
  AI_STRINGS_MAX,
  AI_STRINGS_TOTAL_MAX,
  RESERVED_AUTHOR_NAMES,
  isReservedAuthorName,
  PRIVATE_CART_FIELDS,
  publicCart,
  OFFICIAL_PUBKEY_HEX,
  OFFICIAL_PUBKEYS,
  MAX_SOURCE_BYTES,
  MAX_ICON_BYTES,
  RUNTIME_VERSION_STR,
  RUNTIME_VERSION_CODE,
  RUNTIME_URL,
  sha256Hex,
  isValidHex,
  isValidSlug,
  isValidSemver,
  parseVersionCode,
  isPositiveInt,
  isPrintableAscii,
  isValidTag,
  ed25519KeypairFromSeed,
  generateKeypair,
  canonicalPayload,
  signPayload,
  verifyPayload,
  signCartMeta,
  signCartMetaFull,
  metaPayload,
  verifyMetaSignature,
  verifyCartMeta,
  parseCartHeaders,
  validateCartSource,
  validateBmp24x24,
  validateAndNormalizeEntry,
};
