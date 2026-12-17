# Ember Pocket on Steam: plan and requirements

Status: plan, 2026-12-17. Nothing is implemented. Steam App ID: **1462950**.

This answers the user's request of 2026-12-17:
- "release a version to steam at some point";
- "support swapping out the game market api for Steamworks at build time";
- "integrate the steamworks api into our executable";
- "prepare a release package … with app icons, and everything else steam needs".

The requirements below come from Valve's own documentation as of December 2026; the sources are at the end. Items marked *(unverified)* could not be confirmed from a primary source.

The shipped product is the native Ember Pocket app (`ember_pocket_native`), with its built-in carts.

## 1. Constraints that shape the design

1. **Keep the Steamworks SDK out of the public repo.** This repository is public. The SDK Access Agreement grants local use of the SDK "solely to develop the Licensee Software" (§1.1(a)). It allows distributing only the `redistributable_bin` libraries, together with the game (§1.1(b)), and reserves all other rights (§1.3) [23].
   - Headers and libraries are therefore never committed.
   - The build reads them from `EMBER_STEAMWORKS_SDK_DIR`, which points to a private local copy or, in CI, a private artifact or secret.
   - Our code talks to Steam only through our own interface, so the default build and CI need no SDK.
2. **User scripts in the Workshop need a hard sandbox.** For Workshop items that contain executable code, Valve "strongly urge[s]" a language "that can be more effectively sandboxed". It wants "the sandbox is escape-proofed, with no access to system or native libraries", plus a file-type allowlist that rejects compressed or encrypted files [26].
   - Carts are Ember source compiled by our JIT, so the console's sandbox guarantees become Steam prerequisites:
     - console natives only, with no FFI and no `call_raw`;
     - GA-SAFE-03 memory quotas;
     - GA-SAFE-04 permission split;
     - GA-SAFE-06 stack limit.
   - Workshop items are **source only**. Precompiled `.em` modules are rejected until GA-SAFE-07, the signed and verified IR, lands.
3. **No outside stores or required outside content.** Reviewers check that the build does not link to other stores or payment methods [9]. An app "cannot download additional content that is required to launch outside of Steam" [9]. Every non-Steam account must be disclosed under 3rd Party Accounts, with working test logins for reviewers [9]. Linked accounts must not be detachable from the Steam account [38].
   - That is why the recommendation below is a Steam build that uses only Steam services.
4. **The Steam overlay needs a GPU swap chain.** The overlay "will not be active in software-rasterized games". It needs continuous present or swap calls, at roughly 33 Hz or more, and `SteamAPI_Init` must run before the GL device is created [33][34].
   - The native GLES2 display pipeline on `feat/pocket-native-display` is the right base, but its CPU fallback gets no overlay.
   - An open Valve issue reports that on Linux the overlay hooks `glX*` and not `egl*`, and does not work under native Wayland [35]. A Linux Steam build may therefore need a desktop-GL (GLX) context with a `#version` preamble instead of GLES2 over EGL. This must be tested on the Deck.

## 2. Build-time swap: `MarketBackend`

Today `console/native/market_client.hpp` (`MarketHost`) does all of the following over HTTP (`curl` for https):
- catalog refresh, install and signed official carts;
- the `lb_*` leaderboards;
- the market polling the bootloader uses.

Extract an interface and pick the implementation at build time:

```
cmake -DEMBER_MARKET_BACKEND=http   # default: today's Cart Market HTTP API
cmake -DEMBER_MARKET_BACKEND=steam -DEMBER_STEAM=ON -DEMBER_STEAMWORKS_SDK_DIR=/private/sdk
cmake -DEMBER_MARKET_BACKEND=none   # offline builds (e.g. future iOS review builds)
```

| Market feature | HTTP backend (today) | Steam backend |
|---|---|---|
| Browse and search the catalog | `/api/v1` catalog | Workshop query (`CreateQueryAllUGCRequest`, `SendQueryUGCRequest`, 50 results per page) [27] |
| Install or update a cart | download plus Ed25519 check | `SubscribeItem`, then `DownloadItem` (wait for `DownloadItemResult_t`), then `GetItemInstallInfo`; `ItemInstalled_t` signals updates [25][27]. Signature checks still apply to official carts. |
| Publish a cart | web IDE plus SSO | `CreateItem`, then `StartItemUpdate`, `SetItem*`, `SubmitItemUpdate` [25]. Surface the Workshop legal agreement link when `m_bUserNeedsToAcceptWorkshopLegalAgreement` is set [25]. Preview under 1 MB, metadata 5,000 B, tags 255 chars, and files are not zipped [25]. |
| Stars and favourites | `/stars` | `AddItemToFavorites` [27]. Votes *(unverified)*. |
| Official carts | signed market entries | shipped in the base depot, so they need no download to launch |
| `lb_*` leaderboards | `/api/v1/leaderboards/:slug` | `ISteamUserStats` leaderboards (§3) |
| Player identity | SSO accounts and 3-8 char tags | the Steam persona |
| Saves | local `.epsav` | Steam Cloud Auto-Cloud on the pref-dir save folder (§3) |

Rules:
- The `steam` backend compiles only with `EMBER_STEAM=ON`.
- A `fake_steam` implementation of our own interface, written by us with no SDK code, lets CI test the Steam backend's logic on every platform.
- **Decided 2026-12-17 (user):** the Steam build drops the HTTP market and uses the `steam` backend only. That avoids the 3rd-party-account disclosure, reviewer credentials, and the "no outside content" rule. The web console and the other native builds keep the HTTP market unchanged.
- **Decided 2026-12-17 (user): in-app publishing goes to the Workshop.** The player publishes a cart from the app, which uploads it through `CreateItem`, `StartItemUpdate`, `SetItem*` and `SubmitItemUpdate`. The app then sends the player to the new item's Workshop page in the Steam overlay (`ISteamFriends::ActivateGameOverlayToWebPage` with `steam://url/CommunityFilePage/<PublishedFileId>`). There they finish publishing: accept the Workshop legal agreement if pending, set visibility, and edit the description. Valve's implementation guide recommends this flow for the legal agreement [25]. Without the overlay (CPU fallback), print the item URL instead.

## 3. Steamworks integration in the executable

- **Startup:**
  - Call `SteamAPI_RestartAppIfNecessary(1462950)` first and exit if it returns true.
  - Then call `SteamAPI_Init` (or the newer `SteamAPI_InitEx` *(signature unverified)*) before the SDL GL context exists, so the overlay can hook it.
  - Call `SteamAPI_RunCallbacks` once per frame, and `SteamAPI_Shutdown` at exit [21].
- **`steam_appid.txt`** is for development only and is never shipped [21]. Release builds must be tested without it, because with it present `RestartAppIfNecessary` returns false.
- **Leaderboards** [28][29]:
  - Board names are `<cart slug>:<board>`, at most 128 bytes, and must stay within 10,000 boards per title.
  - Scores are int32, with up to 64 int32 details, uploaded with KeepBest.
  - Uploads are rate-limited to 10 per 10 minutes, so the backend queues and coalesces them.
  - Clients can write scores unless a board is "Trusted", which is Web API only. Accept that for v1.
  - **Decided 2026-12-17 (user): Steam names, through the Steamworks API.** Each downloaded entry carries the player's `CSteamID` (`LeaderboardEntry_t::m_steamIDUser`, together with rank and score, from `DownloadLeaderboardEntries` and `GetDownloadedLeaderboardEntry`) [29].
    - The display name comes from `ISteamFriends::GetFriendPersonaName(id)`, after `RequestUserInformation(id, true)` for non-friends; `PersonaStateChange_t` signals when it arrives.
    - The 3-8 char tags and the initials entry are not used on Steam.
    - The Global, GlobalAroundUser and Friends views come for free.
    - Persona names are arbitrary UTF-8, emoji included, so the backend folds them to the console font's character set and truncates them to the board's display width. Names that fold to nothing fall back to `PLAYER`.
- **Steam Cloud:** Auto-Cloud needs no code. Use one root per OS (`WinAppDataRoaming`, `MacAppSupport`, `LinuxXdgDataHome`) with the `.epsav` pattern [30]. This needs GA-POCKET-02's pref-dir save paths. Quotas are set per user per game in App Admin.
- **Rich presence:** a `steam_display` token showing the running cart's name [32].
- **Achievements:** optional, later. They are per official cart, and a cart would declare them through console natives [31].
- **Steam Input:** keep SDL2 (2.0.8 or newer lets Steam hide the devices it remaps from SDL) and ship a gamepad template [36][37].
- **Crash reporting:** Steam Error Reporting only supports 32-bit Windows apps and is nearing end of life [44], so we need our own minidump or crash-log path.

## 4. Steam Deck (the most likely Steam platform for a handheld console)

Verified criteria [41][42]:
- the default configuration reaches all content;
- glyphs match the device, with no keyboard or mouse glyphs by default;
- text entry goes through `ShowFloatingGamepadTextInput` or a controller-only alternative;
- the smallest text is at least 9 px at 1280x800, with 12 px recommended;
- 30 fps at 800p;
- any launcher is controller-friendly;
- offline first run works.

For us that means:
- **A landscape 1280x800 layout.** The `full` border is portrait-first, and the landscape question in GA-BORDER-02 is still open. The Deck has its own buttons, so the likely answer is `handheld`-style framing: screen-first, with the border art cropped to the sides.
- **Controller-only bootloader and settings**, with on-screen hints using Deck glyphs (A/B/START/SELECT map to the Deck's A/B/Menu/View).
- **On-screen keyboard** for leaderboard name entry, if any remains once personas are used, and for Workshop publishing fields.
- **Overlay on Deck/SteamOS (gamescope):** test the GLES2/EGL context against a desktop-GL one (see §1.4).
- `IsSteamRunningOnSteamDeck` is deprecated as of SDK 1.65 [34]: pick defaults from the screen size, not device detection.

## 5. Release package

- **Launch platforms, decided 2026-12-17 (user):** Windows x64 and Linux x64, which also covers the Steam Deck. macOS arm64 comes later, once signing and notarization are in place.
- **Depots** [16]: one shared content depot for all OSes (built-in carts, assets, docs), plus one binary depot per OS:
  - **Windows x64:** `ember_pocket.exe`, `SDL2.dll`, `steam_api64.dll`, and a multi-size `.ico` resource.
  - **Linux x64:** built inside the **Steam Linux Runtime 4.0 (steamrt4)** SDK image, which Valve now recommends for new native games; sniper/3.0 is "older", and scout is the default if nothing is selected. Select it under Installation > Linux Runtime [19][20]. Ships `libsteam_api.so` next to the binary.
  - **macOS arm64:** an `Ember Pocket.app` bundle with `libsteam_api.dylib` (x64 and arm64 in one file) [21], notarized, with hardened runtime and no app sandbox. Steam requires the entitlements `com.apple.security.cs.disable-library-validation` and `com.apple.security.cs.allow-dyld-environment-variables` [18]; the JIT also needs `com.apple.security.cs.allow-jit` *(Apple docs unverified here)*. Tick "64 Bit Binaries Included" and "App Bundles Are Notarized" in Steamworks [18]. Steam's docs say nothing about arm64-only builds *(unverified)*.
- **SteamPipe** [16]:
  - Scripts: `tools/steam/app_build_1462950.vdf` and one `depot_build_<id>.vdf` per depot (`ContentRoot`, `FileMapping`, `FileExclusion` for `steam_appid.txt` and debug symbols).
  - CI runs `steamcmd +login <build account> +run_app_build … +quit` from `release.yml`. It uses a dedicated build account with only "Edit App Metadata" and "Publish App Changes To Steam", and caches `config/config.vdf` so Steam Guard doesn't block it.
  - `SetLive` can only set a beta branch live, so CI uploads to a beta branch and the default branch goes live by hand in App Admin [16][17].
- **Launch options:** at least one per OS, with no leading `./`; macOS points at the `.app` [16].
- **Store graphical assets** (current sizes; the old sizes are no longer accepted) [1][2][3][5]:

  | Asset | Size | Notes |
  |---|---|---|
  | Header capsule | 920x430 | required |
  | Small capsule | 462x174 | required |
  | Main capsule | 1232x706 | required |
  | Vertical capsule | 748x896 | required |
  | Page background | 1438x810 | optional |
  | Screenshots | 1920x1080, 16:9, at least 5 | gameplay only; at least 4 marked all-ages |
  | Trailer | up to 1920x1080, 30 or 60 fps, H.264 plus AAC `.mp4` | one is expected for review [6][9] |
  | Library capsule | 600x900 | required |
  | Library header | 920x430 | required |
  | Library hero | 3840x1240 | no text; keep key content in the central 860x380 |
  | Library logo | transparent PNG, 1280 px wide or 720 px tall | |
  | Shortcut icon | 256x256 or 512x512 `.png` or `.ico` | |
  | App icon | 184x184 JPG | |
  | Mac icon | `.icns` | otherwise shortcuts show the Steam logo |

- **Capsule rules** [4]: artwork plus the game name and an official subtitle only. No review scores, awards, discount text or calls to action, and PG-13 art. A generator under `tools/steam/` can render the icon set and placeholder capsules from the shell spec and palette; the final key art is a design task.

## 6. Store page and release process

Order and timings [8][9][10][13][15]:
1. **Store page:** description, tags, system requirements per OS, EULA (Installation > EULA), and the privacy policy if the build talks to our servers.
2. **Content survey:** general, mature and **Generative AI** sections. Pre-generated AI content must be disclosed. Live-generated content needs guardrails described; nothing in-game generates any today. The survey also produces the regional ratings, including Germany.
3. **Pricing:** at least $0.99, or free. Review takes 1-2 business days. No discount within 30 days of release, except a launch discount.
4. **Store review:** typically 3-5 business days; submit at least 7 business days before the page should go live.
5. **Coming Soon:** the page must be visible for at least 2 weeks.
6. **Build review:** the store page must be submitted first, and a mostly final build must be on the default branch.
   - Reviewers install on clean machines.
   - It needs at least 5 minutes of playtime through Steam in the last 7 days.
   - Every listed feature must work, and the needed redistributables must be selected.
7. **Release:** someone with "Publish app changes" and "Manage pricing" permissions presses "Release App". Approved apps do not release themselves.

Before release, earned achievements don't appear in the Community or library, and "Cloud support for developers only" syncs only the team's saves [9][31].

## 7. Phases (each a `TODO.md` item; IDs GA-STEAM-01..07)

| ID | Phase | Depends on |
|---|---|---|
| GA-STEAM-01 | `EMBER_STEAM` build flavour: a private SDK dir, our own `SteamPlatform` interface (real and fake), init, restart, callbacks and shutdown in `pocket_sdl`, and an overlay check on the GL presenter | `feat/pocket-native-display`, GA-POCKET-01 |
| GA-STEAM-02 | `MarketBackend` interface extracted from `MarketHost`; `EMBER_MARKET_BACKEND=http\|steam\|none`; `fake_steam` tests in CI | GA-POCKET-02 |
| GA-STEAM-03 | Workshop carts: browse, subscribe, install, update and favourites; in-app publishing with the legal-agreement link; source-only files with a file-type allowlist | STEAM-02, GA-SAFE-03, GA-SAFE-04, GA-SAFE-06 |
| GA-STEAM-04 | Steam leaderboards for `lb_*` (rate-limit queue, personas), Steam Cloud Auto-Cloud for `.epsav`, rich presence | STEAM-02, GA-POCKET-02 |
| GA-STEAM-05 | Steam Deck readiness: landscape 1280x800 layout, Deck glyphs, floating keyboard, overlay on gamescope (EGL vs GLX), offline first run | STEAM-01, GA-BORDER-02 landscape decision |
| GA-STEAM-06 | Release package: depots, SteamPipe VDFs and a CI `steamcmd` beta upload, the steamrt4 Linux build, the notarized macOS bundle with entitlements, Windows `.ico`, launch options, own crash reporting, an icon and asset generator | STEAM-01, GA-POCKET-03/04/05 |
| GA-STEAM-07 | Store page and launch, user-gated: key art, capsules, screenshots, trailer, description, content survey (AI disclosure), EULA and privacy policy, pricing, Coming Soon of at least 2 weeks, store and build review, release | STEAM-06 |

## 8. User decisions and open questions

Answered 2026-12-17:
1. **The Steam build drops the HTTP market.** Carts come from the Workshop, and leaderboards and saves from Steam.
2. **Pricing is undecided.** It is needed before the store review (§6.3).
3. **Launch platforms:** Windows and Linux, including the Steam Deck. macOS comes later.
4. **Publishing:** from the app, which sends the player to the Workshop to publish (§2).
5. **Leaderboards show Steam names only,** through the Steamworks API (§3).

Still open:
6. Pricing (question 2).
7. Steam Deck layout. This is the GA-BORDER-02 landscape question again: screen-first with cropped border art, or a side panel?

## Sources

All pages were read in December 2026.
- [1] <https://partner.steamgames.com/doc/store/assets>
- [2] <https://partner.steamgames.com/doc/store/assets/standard>
- [3] <https://partner.steamgames.com/doc/store/assets/libraryassets>
- [4] <https://partner.steamgames.com/doc/store/assets/rules>
- [5] <https://partner.steamgames.com/doc/store/assets/community>
- [6] <https://partner.steamgames.com/doc/store/trailer>
- [8] <https://partner.steamgames.com/doc/store/releasing>
- [9] <https://partner.steamgames.com/doc/store/review_process>
- [10] <https://partner.steamgames.com/doc/store/coming_soon>
- [13] <https://partner.steamgames.com/doc/gettingstarted/contentsurvey>
- [15] <https://partner.steamgames.com/doc/store/pricing>
- [16] <https://partner.steamgames.com/doc/sdk/uploading>
- [17] <https://partner.steamgames.com/doc/store/application/branches>
- [18] <https://partner.steamgames.com/doc/store/application/platforms>
- [19] <https://partner.steamgames.com/doc/store/application/platforms/linux>
- [20] <https://github.com/ValveSoftware/steam-runtime>
- [21] <https://partner.steamgames.com/doc/sdk/api>
- [23] <https://partner.steamgames.com/documentation/sdk_access_agreement>
- [25] <https://partner.steamgames.com/doc/features/workshop/implementation>
- [26] <https://partner.steamgames.com/doc/features/workshop/readytouse>
- [27] <https://partner.steamgames.com/doc/api/ISteamUGC>
- [28] <https://partner.steamgames.com/doc/features/leaderboards>
- [29] <https://partner.steamgames.com/doc/api/ISteamUserStats>
- [30] <https://partner.steamgames.com/doc/features/cloud>
- [31] <https://partner.steamgames.com/doc/features/achievements>
- [32] <https://partner.steamgames.com/doc/features/enhancedrichpresence>
- [33] <https://partner.steamgames.com/doc/features/overlay>
- [34] <https://partner.steamgames.com/doc/api/ISteamUtils>
- [35] <https://github.com/ValveSoftware/steam-for-linux/issues/8020>
- [36] <https://partner.steamgames.com/doc/features/steam_controller/getting_started_for_devs>
- [37] <https://partner.steamgames.com/doc/features/steam_controller/steam_input_gamepad_emulation_bestpractices>
- [38] <https://partner.steamgames.com/doc/features/microtransactions>
- [41] <https://partner.steamgames.com/doc/steamhardware/compat>
- [42] <https://partner.steamgames.com/doc/steamhardware/recommendations>
- [44] <https://partner.steamgames.com/doc/features/error_reporting>
