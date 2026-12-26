#!/usr/bin/env node
// tools/market/build_index.cjs - Static catalog builder for Ember Pocket Cart Market (/api/v1).
// Scans --carts-dir <dir> (subdirectories <slug>/{meta.json,cart.ember[,icon.bmp]}), validates
// hashes/BMPs/signatures, and emits static index.json, carts.json, carts/<slug>.json,
// carts/<slug>/cart.ember, and carts/<slug>/icon.bmp into --out <dir>.
'use strict';

const fs = require('fs');
const path = require('path');
const M = require('./crypto.cjs');

const SHIPPED_CART_META = {
  last_ember: { title: 'Last Ember', tag: 'ACTION', summary: 'Keep the flame alive through the storm in an endless runner.' },
  homefire: { title: 'Homefire', tag: 'RPG', summary: 'Tend a cozy cottage, craft furniture, and care for Wick.' },
  warmlings: { title: 'Warmlings', tag: 'PUZZLE', summary: 'Swap and merge puzzle with fifty cozy houses across five streets.' },
  ridge_run: { title: 'Ridge Run', tag: 'ACTION', summary: 'Dash across mountain ridges and outrun the rising ash.' },
  mosskeep: { title: 'Mosskeep', tag: 'RPG', summary: 'Explore mossy ruins, solve switches, and unlock ancient keeps.' },
  iron_crater: { title: 'Iron Crater', tag: 'ARCADE', summary: 'Defend the crater rim against waves of descending meteors.' },
  ember_pong: { title: 'Ember Pong', tag: 'ARCADE', summary: 'Fast-paced fiery paddle rally with power-ups and dynamic audio.' },
  cinder_run: { title: 'Cinder Run', tag: 'ACTION', summary: 'Sprint through vaulted cavern arches and leap molten gaps.' },
  ember_pinball: { title: 'Ember Pinball', tag: 'ARCADE', summary: 'Forge-themed pinball table with bumpers, multiball, and ramps.' },
  blaze_maze: { title: 'Blaze Maze', tag: 'ARCADE', summary: 'Outmaneuver ember wisps and clear every glowing pellet.' },
  steamworks: { title: 'Steamworks', tag: 'PUZZLE', summary: 'Dig, valve and quench through 19 alchemy chambers of live fluid physics.' },
  tidewatch: { title: 'Tidewatch', tag: 'RPG', summary: 'Tend the coastal lighthouse and guide ships through squalls.' },
  sunward: { title: 'Sunward', tag: 'TACTICS', summary: 'Turn-based citadel tactics across sunlit grids and elevation.' },
  cairnlight: { title: 'Cairnlight', tag: 'RPG', summary: 'Early build: walk, dig and build on a small island and light its first cairn.' },
  updraft: { title: 'Updraft', tag: 'ARCADE', summary: 'Bounce a living cinder up an endless chimney flue.' },
  glasskey_hall: { title: 'Glasskey Hall', tag: 'MUSIC', summary: 'A Romi tale: strike the ink keys and spare the glass to play the great organ awake.' },
  lantern_wall: { title: 'Lantern Wall', tag: 'STRATEGY', summary: 'Build and light the castle by day; hold the Great Lantern against the Gloam by night, with Romi flying among the creatures. A Romi tale.' },
  spire_flight: { title: 'Spire Flight', tag: 'ACTION', summary: 'A Romi tale: fly the fairy through three storm-lit stages and three bosses to light the last spire.' },
  romis_castle: { title: 'Romi\'s Castle', tag: 'ADVENTURE', summary: 'Wake a sleeping castle as Romi, a lantern-keeper fairy: explore its rooms, win back the wing gifts, find the starmotes and a key. The first of four Romi tales.' },
  wyrm_grid: { title: 'Wyrm Grid', tag: 'ARCADE', summary: 'Temple serpent arena in three modes: classic, portals and a rival duel, with boosts and combos.' },
  lantern_cross: { title: 'Lantern Cross', tag: 'ARCADE', summary: 'Hop lantern-lit bridge lanes and drifting logs, and light all five shrines before dusk.' },
  kiln_stack: { title: 'Kiln Stack', tag: 'PUZZLE', summary: 'Falling-block puzzler in a glowing kiln: hold, hard drop and wall kicks, with levels that speed up.' },
  drift_rock: { title: 'Drift Rock', tag: 'ARCADE', summary: 'Vector space shooter: steer with the stick, dash through rock fields and outfly the saucer.' },
  prism_break: { title: 'Prism Break', tag: 'ARCADE', summary: 'Brick breaker with power-ups, six stages and a moving prism boss.' },
  room_404: { title: 'Room 404', tag: 'ADVENTURE', summary: 'Navigate a moody 2.5D apartment floor, read sensory clues, and unlock four endings.' },
  ember_brawl: { title: 'Ember Brawl', tag: 'FIGHTING', summary: 'A fighter with a ladder: four fighters, a king with a door, a guard that pays and signs that show the answer.' },
  wildfire_karts: { title: 'Wildfire Karts', tag: 'RACING', summary: 'Kart racer: four tracks, eight drivers, a drift you have to earn and four things to throw. Win the cup.' },
  hello: { title: 'Hello', tag: 'DEMO', summary: 'Minimal starter cart to remix in the Ember Pocket IDE.' },
};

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

function resolveCartShell(rawShell, sourceText) {
  if (rawShell !== undefined && rawShell !== null && rawShell !== '') {
    if (rawShell === 'pocket' || rawShell === 'plus') {
      return { ok: true, shell: rawShell };
    }
    return { ok: false, status: 400, error: 'shell must be "pocket" or "plus"' };
  }
  return { ok: true, shell: parseCartShellHeader(sourceText) || 'pocket' };
}

function sortMarketItems(entries) {
  // Deterministic order: bootloader first, then official (non-preloaded updates before preloaded), then alphabetical by slug.
  entries.sort((a, b) => {
    const ak = a.entry.kind === 'bootloader' ? 0 : 1;
    const bk = b.entry.kind === 'bootloader' ? 0 : 1;
    if (ak !== bk) return ak - bk;
    if (a.entry.official !== b.entry.official) return a.entry.official ? -1 : 1;
    return a.entry.slug < b.entry.slug ? -1 : (a.entry.slug > b.entry.slug ? 1 : 0);
  });
  return entries;
}

function loadShippedCartsFromDir(shippedDir) {
  const entries = [];
  if (!shippedDir || !fs.existsSync(shippedDir)) return entries;
  const rootCanon = fs.realpathSync(shippedDir);
  for (const slug of Object.keys(SHIPPED_CART_META)) {
    const meta = SHIPPED_CART_META[slug];
    const cartPath = path.join(rootCanon, slug + '.ember');
    if (!fs.existsSync(cartPath)) continue;
    const sourceBuf = fs.readFileSync(cartPath);
    const srcCheck = M.validateCartSource(sourceBuf);
    if (!srcCheck.ok) {
      throw new Error('invalid shipped cart "' + slug + '": ' + srcCheck.error);
    }
    const headers = M.parseCartHeaders(sourceBuf.toString('utf8'));
    const shell = parseCartShellHeader(sourceBuf.toString('utf8')) || 'pocket';
    const dirIcon = path.join(rootCanon, slug, 'icon.bmp');
    const flatIcon = path.join(rootCanon, slug + '.bmp');
    const iconPath = fs.existsSync(dirIcon) ? dirIcon : (fs.existsSync(flatIcon) ? flatIcon : null);
    let iconBuf = null;
    let iconSha = 'none';
    if (iconPath) {
      iconBuf = fs.readFileSync(iconPath);
      const bmpCheck = M.validateBmp24x24(iconBuf);
      if (!bmpCheck.ok) {
        throw new Error('invalid shipped cart icon "' + slug + '": ' + bmpCheck.error);
      }
      iconSha = bmpCheck.sha256;
    }
    const version = (headers.version && M.isValidSemver(headers.version)) ? headers.version : '1.0.0';
    const versionCode = (headers.version_code && M.isPositiveInt(headers.version_code)) ? headers.version_code : 100;
    const minRuntime = (headers.min_runtime_version && M.isPositiveInt(headers.min_runtime_version))
      ? headers.min_runtime_version : 10000;
    entries.push({
      entry: {
        kind: 'game',
        slug,
        title: meta.title,
        author: 'Ember Team',
        tag: meta.tag,
        summary: meta.summary,
        changelog: 'Pre-loaded official Ember Pocket cart.',
        version,
        version_code: versionCode,
        min_runtime_version: minRuntime,
        shell,
        size_bytes: srcCheck.buf.length,
        sha256: srcCheck.sha256,
        has_icon: !!iconBuf,
        icon_size_bytes: iconBuf ? iconBuf.length : 0,
        icon_sha256: iconSha,
        official: true,
        preloaded: true,
        pubkey: '',
        signature: '',
        cart_url: 'carts/' + slug + '/cart.ember',
        icon_url: iconBuf ? ('carts/' + slug + '/icon.bmp') : '',
      },
      sourceBuf,
      iconBuf,
    });
  }
  return sortMarketItems(entries);
}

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
    const shellCheck = resolveCartShell(raw.shell, sourceBuf.toString('utf8'));
    if (!shellCheck.ok) {
      throw new Error('invalid market cart "' + slug + '": ' + shellCheck.error);
    }
    check.entry.shell = shellCheck.shell;
    // the second signature (over the words) of an official release is delivered with it when it checks out
    if (check.entry.official && typeof raw.meta_signature === 'string' && M.verifyMetaSignature(Object.assign({}, check.entry, { meta_signature: raw.meta_signature }))) check.entry.meta_signature = raw.meta_signature;
    entries.push({ entry: check.entry, sourceBuf, iconBuf });
  }

  return sortMarketItems(entries);
}

function mergeCatalogEntries(marketItems, shippedItems) {
  const bySlug = new Map();
  for (const item of shippedItems) {
    bySlug.set(item.entry.slug, item);
  }
  for (const item of marketItems) {
    const existing = bySlug.get(item.entry.slug);
    if (existing && existing.entry.preloaded) {
      if (!item.entry.official) {
        throw new Error('unsigned market cart "' + item.entry.slug + '" cannot override pre-loaded official cart');
      }
      if (item.entry.version_code < existing.entry.version_code) {
        throw new Error('market cart "' + item.entry.slug + '" version_code cannot be lower than pre-loaded baseline');
      }
    }
    bySlug.set(item.entry.slug, item);
  }
  return sortMarketItems(Array.from(bySlug.values()));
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
  const marketLoaded = loadCatalogFromDir(cartsDir, officialPubKeys);
  let shippedLoaded = [];
  if (opts.includeShipped !== false) {
    const defaultShipped = path.resolve(cartsDir, '..', '..', 'console', 'carts');
    const shippedDir = opts.shippedDir ? path.resolve(opts.shippedDir) : defaultShipped;
    if (fs.existsSync(path.join(shippedDir, 'last_ember.ember'))) {
      shippedLoaded = loadShippedCartsFromDir(shippedDir);
    }
  }
  const loaded = mergeCatalogEntries(marketLoaded, shippedLoaded);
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
  const out = {
    cartsDir: 'market/carts',
    outDir: '_site/api/v1',
    shippedDir: null,
    includeShipped: true,
    officialPubKeys: null,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--carts-dir') out.cartsDir = argv[++i];
    else if (a === '--out') out.outDir = argv[++i];
    else if (a === '--shipped-dir') out.shippedDir = argv[++i];
    else if (a === '--no-shipped') out.includeShipped = false;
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
      console.log(
        'usage: node tools/market/build_index.cjs --carts-dir market/carts --out <dir>/api/v1 ' +
        '[--shipped-dir console/carts | --no-shipped] [--pubkey <hex>]'
      );
      process.exit(0);
    }
    const env = buildIndex(args);
    console.log('built market index: ' + env.carts.length + ' cart(s) -> ' + path.resolve(args.outDir));
  } catch (e) {
    console.error('error: ' + (e && e.message ? e.message : String(e)));
    process.exit(1);
  }
}

module.exports = {
  SHIPPED_CART_META,
  parseCartShellHeader,
  resolveCartShell,
  loadShippedCartsFromDir,
  loadCatalogFromDir,
  mergeCatalogEntries,
  buildEnvelope,
  buildIndex,
};
