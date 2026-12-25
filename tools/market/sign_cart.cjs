#!/usr/bin/env node
// tools/market/sign_cart.cjs - CLI Ed25519 keygen, signer, and verifier for Ember Pocket Cart Market releases.
// Usage:
//   node tools/market/sign_cart.cjs --keygen
//   node tools/market/sign_cart.cjs --sign --meta meta.json --cart cart.ember [--icon icon.bmp] --seed <hex|@file> [--words] [--out meta.json]
//   node tools/market/sign_cart.cjs --verify --meta meta.json --cart cart.ember [--icon icon.bmp] [--pubkey <hex>]
'use strict';

const fs = require('fs');
const M = require('./crypto.cjs');

function parseCartShellHeader(sourceText) {
  if (typeof sourceText !== 'string') return '';
  const lines = sourceText.split(/\r?\n/, 32);
  for (let i = 0; i < lines.length; i++) {
    const m = /^\s*\/\/\s*@cart\.shell\s*:\s*(.+?)\s*$/.exec(lines[i]);
    if (!m) continue;
    const val = m[1].trim().toLowerCase();
    if (val === 'pocket' || val === 'plus') return val;
  }
  return '';
}

function readSeed(arg) {
  if (!arg) throw new Error('--seed is required');
  if (arg.startsWith('@')) {
    return fs.readFileSync(arg.slice(1), 'utf8').trim();
  }
  return arg.trim();
}

function parseArgs(argv) {
  const out = { mode: '' };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--keygen') out.mode = 'keygen';
    else if (a === '--sign') out.mode = 'sign';
    else if (a === '--verify') out.mode = 'verify';
    else if (a === '--meta') out.meta = argv[++i];
    else if (a === '--cart') out.cart = argv[++i];
    else if (a === '--icon') out.icon = argv[++i];
    else if (a === '--seed') out.seed = argv[++i];
    else if (a === '--pubkey') out.pubkey = argv[++i];
    else if (a === '--words') out.words = true;
    else if (a === '--out') out.out = argv[++i];
    else if (a === '--help' || a === '-h') out.mode = 'help';
    else throw new Error('unknown argument: ' + a);
  }
  return out;
}

function main() {
  const args = parseArgs(process.argv.slice(2));
  if (!args.mode || args.mode === 'help') {
    console.log(
      'Ember Pocket Cart Market Signer\n' +
      '  --keygen\n' +
      '  --sign   --meta <json> --cart <.ember> [--icon <.bmp>] --seed <hex|@file> [--words] [--out <json>]\n' +
      '           --words also signs the title, author, tag, summary, changelog and shell (meta_signature)\n' +
      '  --verify --meta <json> --cart <.ember> [--icon <.bmp>] [--pubkey <hex>]'
    );
    return 0;
  }

  if (args.mode === 'keygen') {
    const kp = M.generateKeypair();
    console.log(JSON.stringify({ seed: kp.seedHex, pubkey: kp.pubkeyHex }, null, 2));
    return 0;
  }

  if (!args.meta || !args.cart) {
    throw new Error('--meta and --cart are required');
  }
  const meta = JSON.parse(fs.readFileSync(args.meta, 'utf8'));
  const cartBuf = fs.readFileSync(args.cart);
  const srcCheck = M.validateCartSource(cartBuf);
  if (!srcCheck.ok) throw new Error(srcCheck.error);

  let iconBuf = null;
  let iconSha = 'none';
  if (args.icon) {
    iconBuf = fs.readFileSync(args.icon);
    const bmpCheck = M.validateBmp24x24(iconBuf);
    if (!bmpCheck.ok) throw new Error(bmpCheck.error);
    iconSha = bmpCheck.sha256;
  }

  if (args.mode === 'sign') {
    const seed = readSeed(args.seed);
    meta.size_bytes = cartBuf.length;
    meta.sha256 = srcCheck.sha256;
    meta.has_icon = !!iconBuf;
    meta.icon_size_bytes = iconBuf ? iconBuf.length : 0;
    meta.icon_sha256 = iconSha;
    if (meta.min_runtime_version === undefined) meta.min_runtime_version = 10000;
    if (meta.kind === undefined) meta.kind = 'game';
    if (meta.shell !== undefined && meta.shell !== null && meta.shell !== '') {
      if (meta.shell !== 'pocket' && meta.shell !== 'plus') {
        throw new Error('shell must be "pocket" or "plus"');
      }
    } else {
      const hdrShell = parseCartShellHeader(cartBuf.toString('utf8'));
      if (hdrShell) meta.shell = hdrShell;
    }
    const signed = M.signCartMeta(meta, seed);
    meta.pubkey = signed.pubkey;
    meta.signature = signed.signature;
    if (args.words) {
      // the words as the Market will read them: the shell resolved, the text fields present
      for (const f of ['title', 'author', 'summary', 'changelog']) if (typeof meta[f] !== 'string') meta[f] = '';
      meta.shell = meta.shell === 'plus' ? 'plus' : 'pocket';
      meta.meta_signature = M.signCartMetaFull(meta, seed).meta_signature;
    }
    const outPath = args.out || args.meta;
    fs.writeFileSync(outPath, JSON.stringify(meta, null, 2) + '\n', 'utf8');
    console.log('SIGNED ' + meta.slug + ' v' + meta.version + ' pubkey=' + meta.pubkey);
    return 0;
  }

  if (args.mode === 'verify') {
    if (meta.sha256 !== srcCheck.sha256) {
      console.error('FAIL sha256 mismatch');
      return 1;
    }
    const expectedIconSha = iconBuf ? iconSha : 'none';
    const metaIconSha = (meta.icon_sha256 && meta.icon_sha256 !== 'none') ? meta.icon_sha256 : 'none';
    if (metaIconSha !== expectedIconSha) {
      console.error('FAIL icon_sha256 mismatch');
      return 1;
    }
    if (args.pubkey && meta.pubkey !== args.pubkey) {
      console.error('FAIL pubkey mismatch');
      return 1;
    }
    if (!M.verifyCartMeta(meta)) {
      console.error('FAIL invalid Ed25519 signature');
      return 1;
    }
    if (meta.meta_signature !== undefined && !M.verifyMetaSignature(meta)) {
      console.error('FAIL invalid meta_signature');
      return 1;
    }
    console.log('VERIFIED ' + meta.slug + ' v' + meta.version + ' pubkey=' + meta.pubkey);
    return 0;
  }

  throw new Error('unsupported mode');
}

if (require.main === module) {
  try {
    process.exit(main());
  } catch (e) {
    console.error('error: ' + (e && e.message ? e.message : String(e)));
    process.exit(1);
  }
}
