#!/usr/bin/env node
// tools/market/build_index.cjs - Static catalog builder for Ember Pocket Cart Market (/api/v1).
// Scans --carts-dir <dir> (subdirectories <slug>/{meta.json,cart.ember[,icon.bmp]}), validates
// hashes/BMPs/signatures, and emits static index.json, carts.json, carts/<slug>.json,
// carts/<slug>/cart.ember, and carts/<slug>/icon.bmp into --out <dir>.
'use strict';

const fs = require('fs');
const path = require('path');
const M = require('./crypto.cjs');

function loadCatalogFromDir(cartsDir, officialPubKeys) {
  const entries = [];
  if (!fs.existsSync(cartsDir)) return entries;
  const rootCanon = fs.realpathSync(cartsDir);
  const dirents = fs.readdirSync(rootCanon, { withFileTypes: true });
  for (const de of dirents) {
    if (!de.isDirectory()) continue;
    const slug = de.name;
    if (slug.startsWith('.')) continue;
    if (!M.isValidSlug(slug)) {
      throw new Error('invalid cart directory slug: ' + slug);
    }
    const dirPath = fs.realpathSync(path.join(rootCanon, slug));
    if (!dirPath.startsWith(rootCanon + path.sep)) {
      throw new Error('symlink escape rejected: ' + slug);
    }
    const metaPath = path.join(dirPath, 'meta.json');
    const cartPath = path.join(dirPath, 'cart.ember');
    const iconPath = path.join(dirPath, 'icon.bmp');
    if (!fs.existsSync(metaPath) || !fs.existsSync(cartPath)) continue;

    const raw = JSON.parse(fs.readFileSync(metaPath, 'utf8'));
    if (raw.slug !== slug) {
      throw new Error('meta.json slug "' + raw.slug + '" does not match directory "' + slug + '"');
    }
    const sourceBuf = fs.readFileSync(cartPath);
    const iconBuf = fs.existsSync(iconPath) ? fs.readFileSync(iconPath) : null;

    const check = M.validateAndNormalizeEntry(raw, sourceBuf, iconBuf, officialPubKeys);
    if (!check.ok) {
      throw new Error('invalid market cart "' + slug + '": ' + check.error);
    }
    entries.push({ entry: check.entry, sourceBuf, iconBuf });
  }

  // Deterministic order: bootloader first, then official, then alphabetical by slug.
  entries.sort((a, b) => {
    const ak = a.entry.kind === 'bootloader' ? 0 : 1;
    const bk = b.entry.kind === 'bootloader' ? 0 : 1;
    if (ak !== bk) return ak - bk;
    if (a.entry.official !== b.entry.official) return a.entry.official ? -1 : 1;
    return a.entry.slug < b.entry.slug ? -1 : (a.entry.slug > b.entry.slug ? 1 : 0);
  });
  return entries;
}

function buildEnvelope(carts, officialPubKeys, latestRuntime, generatedAt) {
  const pubkeys = Array.isArray(officialPubKeys) ? officialPubKeys.slice() : M.OFFICIAL_PUBKEYS.slice();
  const rt = latestRuntime || {
    version: M.RUNTIME_VERSION_STR,
    version_code: M.RUNTIME_VERSION_CODE,
    url: M.RUNTIME_URL,
  };
  return {
    format: 'ember-pocket-market',
    api_version: 1,
    generated_at: generatedAt || new Date().toISOString(),
    latest_runtime: {
      version: rt.version,
      version_code: rt.version_code,
      url: rt.url || M.RUNTIME_URL,
    },
    official_pubkeys: pubkeys,
    carts,
  };
}

function buildIndex(opts) {
  const cartsDir = path.resolve(opts.cartsDir);
  const outDir = path.resolve(opts.outDir);
  const officialPubKeys = opts.officialPubKeys || M.OFFICIAL_PUBKEYS;
  const loaded = loadCatalogFromDir(cartsDir, officialPubKeys);
  const carts = loaded.map((x) => x.entry);
  const env = buildEnvelope(carts, officialPubKeys, opts.latestRuntime, opts.generatedAt);

  fs.mkdirSync(path.join(outDir, 'carts'), { recursive: true });
  const envJson = JSON.stringify(env, null, 2) + '\n';
  fs.writeFileSync(path.join(outDir, 'index.json'), envJson, 'utf8');
  fs.writeFileSync(path.join(outDir, 'carts.json'), envJson, 'utf8');

  for (const item of loaded) {
    const slug = item.entry.slug;
    const slugDir = path.join(outDir, 'carts', slug);
    fs.mkdirSync(slugDir, { recursive: true });
    fs.writeFileSync(
      path.join(outDir, 'carts', slug + '.json'),
      JSON.stringify({ ok: true, cart: item.entry }, null, 2) + '\n',
      'utf8'
    );
    fs.writeFileSync(path.join(slugDir, 'cart.ember'), item.sourceBuf);
    if (item.iconBuf) {
      fs.writeFileSync(path.join(slugDir, 'icon.bmp'), item.iconBuf);
    }
  }
  return env;
}

function parseArgs(argv) {
  const out = { cartsDir: 'market/carts', outDir: '_site/api/v1', officialPubKeys: null };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--carts-dir') out.cartsDir = argv[++i];
    else if (a === '--out') out.outDir = argv[++i];
    else if (a === '--pubkey') {
      if (!out.officialPubKeys) out.officialPubKeys = M.OFFICIAL_PUBKEYS.slice();
      out.officialPubKeys.push(argv[++i]);
    } else if (a === '--help' || a === '-h') out.help = true;
    else throw new Error('unknown argument: ' + a);
  }
  return out;
}

if (require.main === module) {
  try {
    const args = parseArgs(process.argv.slice(2));
    if (args.help) {
      console.log('usage: node tools/market/build_index.cjs --carts-dir market/carts --out <dir>/api/v1 [--pubkey <hex>]');
      process.exit(0);
    }
    const env = buildIndex(args);
    console.log('built market index: ' + env.carts.length + ' cart(s) -> ' + path.resolve(args.outDir));
  } catch (e) {
    console.error('error: ' + (e && e.message ? e.message : String(e)));
    process.exit(1);
  }
}

module.exports = { loadCatalogFromDir, buildEnvelope, buildIndex };
