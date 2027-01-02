# Cart Market & Signing Guide

The Ember Pocket **Cart Market** lets players get games and newer versions of them from the start menu, without leaving the handheld. Every downloaded cart is verified in C++/WASM before it touches storage: SHA-256 content hashes, 24x24 BMP icon checks, anti-rollback version checks, dry-run compilation, and Ed25519 signatures for official carts and updates of the menu.

## 1. The start menu and the Market

The start menu lists the games that are here. Its mark begins on the game that was started from the menu last, also after the console was switched off, and on the first game when there was none: the first press of `A` always starts a game. (A game opened by a link or from the web page's own list does not move the mark.)

When the console runs on a host with a Market endpoint (default `/api/v1`, or `?market=https://...` / `http://localhost:...`), a tile **THE MARKET** stands before the first game; without one it is not there.

| Input | Action |
|---|---|
| `A` on the tile, or `SELECT` | Open the Market |
| `B` (or `SELECT`) in the Market | Back to the games that are here |
| `LEFT` / `RIGHT` in the Market | Another list: `ALL GAMES`, `OFFICIAL`, `UPDATES`, `I HAVE` |
| `UP` / `DOWN` in the Market | Choose a game |
| `A` in the Market | Get or update the game, play it when it is here, or try again when there was no connection |
| `START` in the Market | Get or update it and play at once |

### What stands on a card

- **Top right, what one can do with the game:**
  - `GET`: it is not here yet.
  - `PLAY`: it is here and is the newest version.
  - `UPDATE`: there is a newer `version_code`; the third line shows `v1.0.0 -> v1.1.0`. Also for an update of the menu itself (`OK` when it is the newest).
  - `COMING`: it is being fetched, checked and compiled.
  - `TOO NEW`: it needs a newer Ember Pocket (`min_runtime_version > runtime_version()`).
- **Second line, who stands behind it:**
  - a star and `OFFICIAL`: the Ed25519 signature was checked against a trusted official key, or the text is the one the console came with.
  - `PLAYER-MADE`: a game of the community (its hash was checked and it compiled; nobody signed it).
  - `THIS MENU`: a signed release of the start menu (`kind: "bootloader"`).
  - neither word: the entry says it is by the Ember Team, but this console cannot prove it, because the entry is not signed and its text is another one than the console has (an older handheld beside a newer site).
- **Third line:** the author. A name that is too long for the card ends in two dots.

Installed market carts are saved under their slug, appear at once among the games, and keep their 64 save slots across updates.

### Linked Pre-Loaded Official Carts

All 25 pre-loaded Ember Pocket carts (`last_ember`, `homefire`, `warmlings`, `ridge_run`, `mosskeep`, `iron_crater`, `ember_pong`, `cinder_run`, `ember_pinball`, `blaze_maze`, `steamworks`, `tidewatch`, `sunward`, `updraft`, `cairnlight`, `glasskey_hall`, `lantern_wall`, `spire_flight`, `romis_castle`, `wyrm_grid`, `lantern_cross`, `kiln_stack`, `drift_rock`, `prism_break`, `hello`) remain bundled offline at baseline `version_code: 100` (`v1.0.0`) and are automatically linked to official entries in `/api/v1/index.json` by `tools/market/build_index.cjs`. At baseline they appear as `OFFICIAL` / `PLAY`; if the Market ships a signed official release with `version_code > 100`, the menu shows `UPDATE` and installs the signed update over the pre-loaded cart while preserving saves. Unsigned entries cannot override a pre-loaded official cart.

## 2. Cart Headers, Versioning & `runtime_version()`

Put `@cart.*` comment headers at the top of `cart.ember` (read by the catalog and the Web IDE exporter):

```ember
// @cart.title: Ember Spark
// @cart.author: Community
// @cart.tag: ARCADE
// @cart.version: 1.1.0
// @cart.version_code: 110
// @cart.min_runtime_version: 10000
// @cart.shell: plus

@entry
fn boot() -> i64 {
    return 1;
}

@on_tick
fn tick() {
    cls(1);
    color(12);
    runtime_draw_version(4, 4);
    if (runtime_version() >= 10200) {
        color(14);
        cursor(4, 14);
        text("RUNTIME READY");
    }
}
```

- `version`: semantic version `MAJOR.MINOR.PATCH` (each component `0..99`).
- `version_code`: strictly increasing positive integer (conventionally `MAJOR * 100 + MINOR * 10 + PATCH` for `<= 9.9.9`, e.g. `1.1.0 -> 110`). The Market rejects downgrades or duplicate `version_code` values (`HTTP 409`) and the client blocks older versions during verification.
- `min_runtime_version`: minimum console runtime code (`MAJOR * 10000 + MINOR * 100 + PATCH`, e.g. `1.2.0` is `10200`).
- `shell` (optional): `plus` asks for the Ember Pocket Plus (EP-16+) shell on the web page, with two analog sticks, X Y, L1 L2 R1 R2 and L3 R3 on screen; `pocket` asks for the classic one. Only the first 32 lines are read and any other value is ignored. The player has the last word: `?console=plus` or `?console=pocket` in the page address and the **Console shell** choice in the Screen popover (Auto, Pocket, Plus) both win over the header; with Auto a Market entry's `shell` comes before the cart's own header, and a cart with neither gets Pocket. The header changes only the on-screen controls, so keep every action reachable with the classic buttons and read `pad_caps()` for what the player really has.
- `// @board ...` lines, in the same place, name the scoreboards of the game and say whether the highest or the lowest is the best: section 8.
- **Runtime alerts:** Any cart can query `runtime_version()` or draw the current runtime string with `runtime_draw_version(x, y)`. In the Market, when `index.json` advertises `latest_runtime.version_code > runtime_version()`, the bottom line blinks `UPDATE!` and now and then the box says `THERE IS A NEWER EMBER POCKET`.
- **Sandbox isolation:** All `market_*` natives only operate in Bootloader mode. Inside a normal game cart, `market_available()`, `market_count()`, `market_refresh()`, and `market_install()` return `0` and cannot trigger network or storage actions.

## 3. Ed25519 Official Signing (`tools/market/sign_cart.cjs`)

Official carts (`official: true`) and all bootloader releases carry an Ed25519 signature over the canonical UTF-8 payload:

```text
ember-market-sig-v1
kind:<game|bootloader>
slug:<slug>
version:<MAJOR.MINOR.PATCH>
version_code:<int>
min_runtime_version:<int>
sha256:<64-char-hex-of-cart.ember>
icon_sha256:<64-char-hex-of-icon.bmp-or-none>
```

A release that is signed with an official key and published without an administrator's session also carries a second signature, `meta_signature`, over the words a release shows and its shell (`sign_cart.cjs --sign --words` makes it). Its payload is `ember-market-meta-v1`, then the lines above, then `title:`, `author:`, `tag:`, `summary:`, `changelog:` (each as a JSON string) and `shell:<pocket|plus>`. Releases already in the list and their `meta.json` files are unchanged.

The catalog delivers the second signature with the entry when it checks out (a release published by an administrator with the first signature only has none). The console, on the card and in the browser, checks it with the key it already trusts for the first one, against the words exactly as delivered: right, or none (an older entry), and the entry is official as before; present but wrong (a changed word, the first signature given as the second, bad hex, another key), and the entry is not official in any rule (it is not listed as official, an official install is not replaced by it, a bootloader entry is refused), and the log says why once. An installed cart's record keeps the second signature (`meta_signature` in `.market_meta.json` on the card, in the installed record in the browser) when it checked out; a record without it is read as it always was.

Use `tools/market/sign_cart.cjs` (Node built-in crypto, zero external packages) to manage keys and sign releases:

```bash
# Generate a new Ed25519 keypair (keep the 32-byte seed private!)
node tools/market/sign_cart.cjs --keygen

# Sign a cart's meta.json against its exact cart.ember and optional 24x24 BMP icon
node tools/market/sign_cart.cjs --sign \
  --meta market/carts/ember_spark/meta.json \
  --cart market/carts/ember_spark/cart.ember \
  --icon market/carts/ember_spark/icon.bmp \
  --seed @/path/to/official_seed.hex

# Verify a signed meta.json offline
node tools/market/sign_cart.cjs --verify \
  --meta market/carts/ember_spark/meta.json \
  --cart market/carts/ember_spark/cart.ember \
  --icon market/carts/ember_spark/icon.bmp
```

Icons must be uncompressed 24x24 24-bit (or 32-bit/8-bit) BMP files; magenta (`#FF00FF`) is color-key transparent. Every icon download is verified against `icon_sha256` before decoding.

## 4. Signed Bootloader Self-Updates & Watchdog Fallback

The Bootloader itself (`console/carts/launcher.ember`) can be updated over the Cart Market:

1. Bootloader releases must use `kind: "bootloader"`, `slug: "launcher"`, a strictly higher `version_code`, and a valid Ed25519 signature from a compiled-in official public key. Unsigned or third-party bootloader entries are rejected at both the server (`HTTP 403`) and inside C++/WASM.
2. Before saving the override (`ember-pocket:v1:bootloader:override`), the console hashes the download and dry-run compiles it.
3. **Watchdog fallback:** Before cold-loading a bootloader override, `EP.CartMarket` sets a watchdog flag (`ember-pocket:v1:bootloader:booting = "1"`). Once the new bootloader boots cleanly, the flag is cleared. If the override crashes, traps, or hangs before completing boot, the next load detects the armed watchdog, quarantines the override, logs a warning, and transparently falls back to the built-in launcher cart.

## 5. Signing in, publishing a game and My games

1. **Publish:** open your game and press **Share**, then **Publish**. The page shows on the left how the game will look in the Market. On the right it asks for a **Title**, **One sentence about it**, a **Picture** and the **Kind of game**; an update also asks **What is new?**. Everything else is worked out and stands under **Details**: the address (from the title; it stays once the game is out), the version (1, 2, 3, ...), the handheld (from the code). The files of a game are put together into one, `@cart.*` lines in the code are read (also `min_runtime_version`), and the SHA-256 is computed in the browser.
2. **The picture** is taken from the running game. **Take another** takes the screen as it is now, **Choose a file** takes any picture a browser can read and makes it 24 x 24. An update keeps the picture the game has; a game that has none gets one.
3. **Signing in** happens when it is needed: the button then says **Sign in to publish**, and afterwards the same page is open again with everything you typed. Sign-in goes through GitHub (OAuth 2.0), Google or another OIDC provider, all with PKCE `S256` and single-use `state` cookies. Sessions are `HttpOnly; SameSite=Lax; Secure` HMAC-signed tokens backed by revocable server/KV storage, with double-submit `X-CSRF-Token` protection on every state-changing request. The Market shows your game under the name of your account.
4. **My games in the Market** (press your name at the top) lists what you have published, how far it is and how often it was played, with **Open**, **Update** and **Take off** (`DELETE /api/v1/my-carts/:slug`).
   **On another computer** you find them too: press the name of the game over the code, and under **My games** stand the games of this browser and, once you are signed in, those you have in the Market, also the ones your coding agent published. Pressing one opens it as your own game, with all its files. Each line says how the two stand to each other: **In the Market, version 3**, **Changed here since version 3**, or **The Market has a newer version**. Before a newer one is opened over the one here you are asked, and what you changed here stays as a game of its own.
   **Publishing a game you have in the Market** is always its update: the page opens with the picture, the sentence and the kind it has there, asks **What is new?**, and keeps its address. The last press asks once more and says what would be lost (a scoreboard that is gone or counts something else, a missing picture, a version that came from somewhere else). If only the title is the same you are asked which is meant, and **Details > Publish as a new game instead** makes it another game. A remix of somebody else's game is always a new one.
5. **Without a server:** **Details > Save as a Market file** writes `<address>-market.json` for signing offline or for a pull request (`market/carts/<slug>/{meta.json,cart.ember[,icon.bmp]}`):

```bash
node tools/market/build_index.cjs --carts-dir market/carts --out _site/api/v1
```

## 6. Self-Hosting, Cloudflare Pages SSO & Admin Panel

### Static Catalog Builder

`tools/market/build_index.cjs` scans `market/carts/<slug>/{meta.json,cart.ember[,icon.bmp]}`, validates every hash, BMP, and signature, and emits static `/api/v1/` files (`index.json`, `carts.json`, `carts/<slug>.json`, `carts/<slug>/cart.ember`, `carts/<slug>/icon.bmp`). `tools/stage_console_site.sh` runs this automatically when staging the site.

### Local / Self-Hosted Node Server

`tools/market/server.cjs` is a zero-dependency Node HTTP server implementing the full read/write v1 API (catalog, SSO OAuth2/OIDC+PKCE, authenticated `POST /api/v1/carts`, `GET/DELETE /api/v1/my-carts`, `POST/DELETE /api/v1/carts/:slug/star`, global leaderboards `/api/v1/leaderboards/:slug`, telemetry, and `/api/v1/admin/*`) with 1.5 MiB body caps, path-traversal guards, anti-rollback, ownership enforcement, and per-IP/user rate limiting. What both servers decide in the same way stands once, in `tools/market/rules.cjs`:

```bash
EMBER_ALLOW_DEV_AUTH=1 EMBER_SESSION_SECRET=local-dev-secret-change-me \
node tools/market/server.cjs \
  --host 127.0.0.1 --port 8787 \
  --carts-dir market/carts \
  --static-web web/console
```

Point any Ember Pocket instance at a local server via `?market=http://127.0.0.1:8787/api/v1`. A link that names any other `https://` host is asked about first (the host is shown, the answer is kept for that visit only); `/admin/` always talks to the server that served it.

Sign-in without a provider (the development login of the local server and the Pages Function) is offered only to a loopback address. Publishing (`POST /api/v1/carts`) needs a signed-in session or a valid official Ed25519 signature. For a private test host only, `EMBER_ALLOW_ANON_PUBLISH=1` (or the `allowAnonPublish` option) lifts that.

### Cloudflare Pages Functions & Environment Variables

`functions/api/v1/[[route]].js` and `functions/api/v1/leaderboards/[[route]].js` deploy directly on Cloudflare Pages:

- **Static read-only mode (default):** merges and serves the staged `/api/v1/` static assets from `env.ASSETS` with zero extra bindings.
- **Dynamic publish, SSO login, Admin & Leaderboards:** configure these bindings/secrets in **Cloudflare Dashboard > Workers & Pages > Settings > Environment variables & KV bindings**:
  - `EMBER_MARKET_KV` (KV namespace binding) — stores published carts, revocable sessions, user profiles, leaderboards, telemetry, and the log. (A sign-in that is on its way lives in a signed cookie, not in the store.)
  - `EMBER_SESSION_SECRET` (secret, 32+ random chars) — HMAC-SHA256 signing key for session and OAuth state cookies.
  - **GitHub SSO:** `EMBER_OAUTH_GITHUB_CLIENT_ID` and `EMBER_OAUTH_GITHUB_CLIENT_SECRET` (register callback URL `https://<your-domain>/api/v1/auth/callback`).
  - **Google SSO:** `EMBER_OAUTH_GOOGLE_CLIENT_ID` and `EMBER_OAUTH_GOOGLE_CLIENT_SECRET` (same callback URL).
  - **Generic OIDC SSO:** `EMBER_OIDC_CLIENT_ID`, `EMBER_OIDC_CLIENT_SECRET`, `EMBER_OIDC_AUTH_URL`, `EMBER_OIDC_TOKEN_URL`, `EMBER_OIDC_USERINFO_URL`, and optional `EMBER_OIDC_NAME`.
  - **Admin Panel (`/admin/`):** `EMBER_ADMIN_EMAILS` (an address counts only when the provider says it is verified) and/or `EMBER_ADMIN_SUBS` (comma-separated exact accounts written `provider:id`, for example `github:12345`; a bare number matches nothing). A right that comes from these lists ends when the entry leaves the list. Signed-in admins get the **Admin** link in the header and full catalog moderation, **Review Queue**, user role (`admin` / `trusted` / `author`) & ban management, leaderboard moderation, and backend telemetry at `/admin/`.
  - **Limits:** `EMBER_MAX_COMMUNITY_CARTS` (default 300, 1 to 1000) bounds the community carts that are public; one that waits or is held back takes no place. An author may hold 20, an account of less than a week 2 (`EMBER_NEW_AUTHOR_CARTS`), a trusted author 20 from the start. `EMBER_AI_DAILY_MAX` (default 300) bounds the paid review calls of a day for the whole Market, on top of 20 per sender; a cart past a limit waits for a person. `EMBER_AI_TIMEOUT_MS` (default 10000) bounds one review call. An account may publish 10 versions a minute and 40 a day, star 30 and 100 times, look at its own carts 30 and 500 times and remove 10 and 40. These limits are counted in the memory of the program and write nothing to the store.
  - **The store's writes:** Cloudflare's free plan has 1,000 writes, 1,000 deletes and 1,000 lists of keys a day. What is written for somebody without an account (scores, the counters of downloads) takes at most 600 of the writes together (`EMBER_ANON_WRITES_PER_DAY`; on a paid plan a larger number, 0 for no limit), so that about 400 stay for signing in, publishing and the admin pages. The copies of the program tell one another what they wrote, with about one more write in ten, in sixteen records that each of them reads in one call before its first write of the day and once a minute while it is busy. Together they can go a little past the limit. A new best takes 2 writes, a score that is not better none, a download 1 or less (they are counted together), a sign-in 1 to 3, a new cart 8. `console/tests/market_store_test.cjs` holds the number for each request.
  - **Agent logins:** the codes an agent asks for ("let my coding agent publish one game") have a count of their own: `EMBER_AGENT_CODES_PER_DAY` (default 90 for the whole site) and `EMBER_AGENT_CODES_PER_HOME` (default 12 for one home). Set `EMBER_AGENT_CODES_PER_DAY=0` to switch agent logins off for a day (the agent is told so in a friendly sentence; signing in and publishing by hand go on). An empty value, text or a negative number keeps the default.
  - **Scoreboards:** every board of a game of the site stands in `tools/market/boards.json` with the highest score the game can give (a board of times, where the lowest is the best, also with the time nobody can beat). A board whose values are no plain numbers names its display there (`show`: `{ as: 'time', per_second: 60 }` or `{ as: 'steps', step, word, last, last_word, digits }`), and the Market's page writes them as the game does. A game with more than one board gives each a `label`, its name in the game: the page shows them as a list. `node tools/market/board_table.cjs` makes the file from the games' sources: **a game with a new board needs a line in `RULES` of that tool**, or the test (`market_boards_test`) and the deployment check fail. Other boards of these games are refused. A community cart has the boards its `// @board` lines name (section 8; they are kept with its entry, `boards`, and both servers read them with `web/console/board_words.js`); without such lines it has those whose names stand in its text in quotes, and `main`. Nothing a cart says changes a board of a game of the site. Scores are taken from the site's own pages, from origins in `EMBER_ALLOWED_ORIGINS`, and from programs (which send no `Origin`). One sender may post 30 scores a minute (`EMBER_LB_RATE_IP_MAX`), 5 for one name (`EMBER_LB_RATE_TAG_MAX`) and have 150 new bests stored a day (`EMBER_LB_DAY_IP_MAX`). A sender is an IPv4 address; for a minute an IPv6 /64, for a day the whole home, a /56.
  - **Where records live** (`tools/market/kv_store.cjs` says why): what may not get lost has a key of its own; lists are made from those keys. A score is the key `lbe:<slug>:<board>:<score>:<NAME>:<time>`; `lbv:<slug>:<board>` and `lbq:<slug>:<board>` are the board ready to read (as the last player left it, as the first visitor three quiet minutes later found it), `lb:<slug>:<board>` a board of an earlier version, which goes on counting as it is, `lbx:` the names an admin took off, `lbn:<slug>` how many boards a cart has made while it ran. Where a cart's `// @board` line says `time` or `fewest`, `<board>` is the name with `.t` or `.l` behind it: each kind of value has a list of its own. `stats:v1` holds counters only. A community cart is `cart:`, `icon:`, `meta:`, `auth:` (owner) and `status:<slug>` (what its publishing and review left); `index:slugs` lists them and is compared with the keys `meta:` three minutes after each change and once a day (`index:changed`, `index:checked`). What an admin decides is `held:<slug>`, `ban:<account>` and `role:<account>`, written by admins only and read over the rest; the state of shipped carts is `mod:static`; a removed cart leaves `deleted:<slug>`. The log is `aud:<time>:<id>` for the decisions of admins (kept two years) and `audit:v1` for the newest 100 of everything else. `day:<date>` and `day:<date>:1` to `:15` count the writes without an account (each says what each copy of the program has written, as far as the one that wrote it last knows; the largest number of a copy counts), review quotas are `aiq:<day>:<sender>` and `aiq:<day>:all`. Records of earlier versions are read where they are and are never moved by a program; an admin action writes the new key, which then takes precedence.
  - **Moderator decisions:** a cart an admin rejected, delisted or set to pending stays so when its author publishes again, also after taking it off; an approval is about the version the admin saw. What an admin removed is brought back by an admin only (an official release with a higher number); what its author removed by the author, an admin or an official release. Accounts that the settings name as admins are changed in the settings.
  - **Names:** a game that ships with the site is the one under its name, in the list, the download, the scoreboard and a removal; only an official release that is not older takes its place. Somebody's cart of that name is kept, and its author sees why it is not listed. The names of the site's games are kept for the site (`boards.json`, `names`). The author of a community cart is the handle of its account; an admin may name somebody else. Author names that read as the Market's own (Ember Team and the like) are for official releases and admins.
  - **Policy & Signing:** publishing always requires SSO login or a valid official signature (a made-up key or header does not count; a cart with no owner on record is replaced by an admin only), and optionally set `EMBER_OFFICIAL_PUBKEYS` to a comma-separated list of extra 64-hex Ed25519 public keys.

## 7. Approval Queue & Prompt-Injection-Resistant AI Auto-Reviewer

Community cart submissions (`POST /api/v1/carts`) enter a moderation **Approval Queue** (`status: "pending"`) before appearing in the public catalog unless the submitter is an `admin`, a `trusted` author (granted by an admin in `/admin/`), or uploading a signed official/bootloader release.

### Environment Variables

Configure these in either the Node server (`tools/market/server.cjs`) or Cloudflare Pages environment variables/secrets:

| Variable | Default | Purpose |
|---|---|---|
| `EMBER_APPROVAL_QUEUE` | `1` when `EMBER_OPENAI_API_KEY` is set, else `0` | Set to `1` to enforce the approval queue even without an AI key (human-only triage), or `0` to disable the queue completely. |
| `EMBER_OPENAI_API_KEY` | *(unset)* | API key for any OpenAI-compatible chat completions endpoint. When unset, all non-trusted submissions stay `pending` for human review. |
| `EMBER_OPENAI_BASE_URL` | `https://api.openai.com/v1` | Base URL for OpenAI or an OpenAI-compatible gateway (OpenRouter, local vLLM/Ollama, Azure, etc.). |
| `EMBER_OPENAI_MODEL` | `gpt-4o-mini` | Model ID used for quarantined structured-JSON triage. |
| `EMBER_AI_REVIEW_MODE` | `balanced` | `balanced` (triage + auto-approve clean low-risk carts with `confidence >= 0.80`, fail closed to human review on any error/flag), `triage_only` (attach AI report, always require human approval), `auto_approve` (`confidence >= 0.75`), or `off`. |
| `EMBER_OPENAI_USE_MODERATION` | `1` on `api.openai.com`, else `0` | Runs `/v1/moderations` (`omni-moderation-latest`) over cart metadata and extracted string literals before the LLM verdict. |

### Prompt-Injection-Resistant Review Pipeline

1. **Lexer-accurate comment stripping & Channel A/B separation:** Every `//` and `/* ... */` comment is stripped before any model sees the cart (while preserving string literals and `r"""..."""` raw strings). For **Channel A** (code analysis), string literals are replaced with `"__STR_N__"` placeholders and long (`> 24` chars) or instruction-like non-native identifiers are alpha-renamed (`id_0`, `id_1`, ...) so prompt injections hidden in comments, strings, or variable names never reach the code analyzer. The names that `// @board` lines give to scoreboards are public like the title, so they are shown to the reviewers beside it.
2. **Deterministic Pre-Gate (zero LLM calls on hard blocks):** The reviewer is shown the whole stripped source and the string literals (a string up to 4000 characters, 1024 strings, 60000 characters in all); where a string is cut or dropped the cart goes to a person (`partial_view`), and the checks for addresses and instructions run on the whole string first. Rejects auto-approval and flags for human review if source exceeds 64 KB, contains prompt-injection signatures, contains external phishing/scam URLs, or calls `lb_submit()` unconditionally inside `@on_tick`. Rapid frame-alternating `cls()` calls are attached as a `strobe_risk` advisory.
3. **Quarantined zero-tool LLM triage:** Untrusted code and extracted text are wrapped in per-request randomized XML nonce tags (`<UNTRUSTED_CODE_<hex>>` / `<UNTRUSTED_TEXT_<hex>>`) with `tools` disabled and a strict `json_schema` response (`code_risk`, `ux_hazards`, `content_flags`, `confidence`, `summary`).
4. **Fail-closed deterministic policy engine:** The LLM never approves or deletes a cart directly. In default `balanced` mode, a cart is auto-approved ONLY when pre-gate passes, moderation is clean, the LLM succeeds with valid schema JSON, `code_risk == "low"`, `ux_hazards` and `content_flags` are empty, and `confidence >= 0.80`. Any API error, timeout, malformed JSON, low confidence, or flag holds the cart in `pending` for human moderators in `/admin/` (**Review Queue** tab), where admins can inspect the AI report and source preview, **Approve**, **Reject** with a `review_note` shown in the author's **My Carts** modal, or **Re-run AI Review**.

## 8. Global Scoreboard API (`lb_*`)

Market-synced carts (installed from the Cart Market or linked pre-loaded official carts running unmodified) can read and submit online high scores using the `lb_*` natives. While offline or editing a local draft, `lb_available()` returns `0` and every `lb_*` call safely returns `0` so your cart degrades gracefully.

- **Player tags:** strict `3..8` ASCII characters matching `[A-Z0-9_-]` (lowercase letters are uppercased automatically on submit).
- **Boards:** optional per-mode board names (`1..16` chars `[a-z0-9_-]`, default `"main"`), e.g. `lb_board("hard")` or `lb_fetch("daily")`. Write the name in quotes somewhere in the cart: the Market takes scores for the boards it finds there, and for `main`. A cart that puts its names together while it runs (a board for each day, say) may have 2,000 boards; one player can open 20 new ones in a day and play on all that are open.
- **Names and times:** lines at the top of the game give its boards names and say what they count (below).
- **The best score counts:** a name keeps its best score on a board, whatever is sent later or at the same moment.
- **Status codes (`lb_status()`):** `0` idle, `1` request in flight, `2` ready, `3` error.
- **Anti-abuse:** call `lb_submit()` only on game-over or user button press (never unconditionally inside `@on_tick`).

```ember
global lb_asked: i64 = 0;

@entry
fn boot() -> i64 {
    lb_asked = 0;
    return 1;
}

@on_tick
fn tick() {
    cls(1);
    if (lb_available() != 0 && lb_asked == 0) {
        lb_asked = 1;
        lb_fetch("main");
    }
    if (btnp(4) && lb_available() != 0 && lb_status() != 1) {
        lb_submit("ACE", 12500);
    }
    color(14);
    cursor(8, 8);
    text("TOP SCORES");
    let mut i: i64 = 0;
    while (i < lb_count() && i < 8) {
        let y: i64 = 24 + i * 10;
        color(12); cursor(8, y); num(lb_rank(i));
        color(14); lb_draw_name(i, 24, y);
        color(13); cursor(80, y); num(lb_score(i));
        i += 1;
    }
}
```

### Names for your boards, and boards of times

By default a board is a list of bare numbers, the highest first. Lines at the top of the game say more. They are comments to the language and stand beside the `// @cart.` lines, one for each board:

```ember
// @board main time "BEST TIME" from 900
// @board wild points "WILD CUP" to 9000
// @board shots fewest "FEWEST SHOTS"

@entry
fn boot() -> i64 {
    return 1;
}

@on_tick
fn tick() {
    cls(1);
    if (btnp(4) && lb_available() != 0) {
        lb_board("main");
        lb_submit("ACE", 5400);      // 90 seconds: 5400 ticks, 60 a second
    }
}
```

`// @board NAME KIND "LABEL" [from N] [to N]`

- **NAME** is the one you give to `lb_board()` and `lb_fetch()`: 1 to 16 of `a-z`, `0-9`, `_` and `-`.
- **KIND** says what the number is:

| Kind | The best is | On the Market's page |
|---|---|---|
| `points` | the highest | the number |
| `fewest` | the lowest | the number |
| `time` | the lowest | as a time: `5400` is `1:30.00` |

- A **time** is counted in ticks, 60 a second: count one up in every `tick()` and send that. It is 1 or more.
- **LABEL** is what a player reads: 1 to 16 plain letters, digits and signs, and no two boards with the same. The Market's page shows the boards as a list with these names, in the order of the lines.
- **`from` and `to`** are the lowest and the highest value your game can give. A score outside is refused, and one that is on the list already is not shown any more when an update says so (it is kept, and comes back when the limits are put right). Leave them out when you do not know: a limit that is wrong turns honest players away.
- **With such lines the game has the boards they name and no others**, so `main` needs a line too if you use it. At most 12 boards. Without any such line everything stays as described above.
- The lines are read among the first 32 lines of the game, so they stand in its first file, before any `import`. A line that is not right stops the publishing, and the page says which line it is and what is missing; so does any comment line that was meant as one and is not right (`// @Board main time "A"`, three strokes, one further down). A comment line that begins with `@board` counts as meant when it has two words at least and the second is a kind, or quotes follow, or `from` or `to` with a number; any other (`// @board is rebuilt here`) is only mentioned on the publish page, and you can go on. `/*` and `*/` around a line do not switch it off: take the line out.
- `lb_rank`, `lb_score` and `lb_my_rank` follow the board: place 1 is the shortest time. Your game draws a time itself, from the ticks.
- **Try it before you publish:** **Share > Publish > Details > Try the scoreboard here with made-up scores**. The made-up board follows the lines and refuses what the Market would refuse; the Log says so.

**When an update changes the kind of a board** (points before, times now), the board begins with an empty list: old points are never read as times. The old list is kept and comes back if the board does. Players who still have the older version play on, but what they send to that board is refused until they update. (For up to a minute after the update a score can still be taken into the old list.) A game that is taken off and published again keeps its lists, and its new text counts at once. A new name or other limits change nothing of this.

## 9. Community Features: Deep Links, Author Filter, Stars & Remix

The **Market** button at the top of the page (on a phone: in the menu) opens the Market: the search, the kind of game, and behind **Filter** who made it, by whom and the order; the
button wears a dot while something of that is set. **Play** starts the game and puts its link into the address bar. Besides, every game offers (on a phone behind its three dots):

- **Copy link** copies a `?market_cart=<slug>` link: whoever opens it plays the game at once. If the clipboard is blocked, the link is shown in a read-only field to copy by hand.
- **The star** with its number gives the game your star or takes it back. You need to be signed in; one star per user per cart. The count is public. **Most stars** orders the list by stars (installs break ties) and **With my star** shows only those you gave one.
- **Remix** makes a copy of the published game that is yours to change (see below).
- **Author filter:** the author list behind **Filter** (or a click on the author name on any card) shows only carts by that author. The match is exact and ignores case.

### Deep links

| Link | What it does |
|---|---|
| `?market_cart=<slug>` | Plays the game at once, installed from the Market first when this browser does not have it (or has an older version). A line over the tools says its name, its author and **More in the Market**. An unknown or removed slug says so and offers the Market. |
| `?cart=<slug>` | Plays the cart. A cart you already have (installed, or shipped) loads at once; otherwise the console installs it from the Market first (SHA-256 and signature checks apply as for **Play / Install**). |

Slugs must match `^[a-z][a-z0-9_-]{0,31}$`; anything else in these parameters is ignored. A `?market=<url>` override on the page is carried into copied links, so a link made on a self-hosted market reaches the same market. If both parameters are present, `?market_cart=` wins. Embedded frames (`?embed=1`) ignore `?market_cart=`.

### API additions (`tools/market/server.cjs` and `functions/api/v1/[[route]].js`)

Both backends behave the same:

```text
GET    /api/v1/carts?author=<name>       exact author match, case-insensitive; combines with tag, kind and q
POST   /api/v1/carts/<slug>/star         star a cart
DELETE /api/v1/carts/<slug>/star         remove your star
```

- Starring needs a signed-in session (`401` otherwise), a matching `X-CSRF-Token` (`403`), a valid slug (`400`) and a public, active, non-bootloader cart (`404` / `400`). Banned users are refused.
- Both calls are idempotent: the answer is `{ "ok": true, "slug": ..., "starred": true|false, "changed": true|false, "star_count": N }`. One star per user, however often the call repeats.
- Star calls are rate limited per user: three times the publish budget, 30 per minute by default (`429` after that).
- Catalog and cart responses (`/index.json`, `/carts`, `/carts/<slug>.json`, `/my-carts`) carry `star_count`. `starred_by_me` is `true` only when the request carries your session cookie.
- Stars are stored in the Node server's state file (`.market_state.json`) and, on Cloudflare Pages, in `EMBER_MARKET_KV` (`stars:<slug>`, `ustars:<user_id>` and the `cart_stars` counts in `stats:v1`). Deleting a cart removes its stars, so a cart re-published under the same slug starts at zero.

### Remix / Fork

**Remix** downloads the cart's source, checks it against the catalog SHA-256, and saves it as a new **My cart** named `<title> remix`. The first line of the draft records where it came from:

```text
// remix of <slug>@<version> by <author>
```

The rest of the source is the published cart unchanged. The draft gets a fresh `my_<name>` id (`_2`, `_3`, ... when taken), so it never shares a draft or a save file with the original or with an earlier remix; the original cart is not touched. Remixing counts as one download of the cart in its install telemetry. When you publish a remix under a new slug, the `// remix of` line stays as credit to the original author.
