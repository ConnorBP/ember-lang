# Drafts: a working copy one can share (2027-01-02)

**The wish:** while a game is being made, the agent (or a person) wants to show it: "try this". The link that carries the whole game gets too long after
about 5 KB of text, and the Market is for finished games. A draft is the place between: one short address that always shows the newest version, in no list,
gone by itself when nobody works on it any more.

## 1. What a person sees
- The agent shows a code once. On `/agent/login` the person reads: "Your agent asks to keep a DRAFT of NAME. Anybody with its link can play it. It is in no list
  and ends 7 days after the last change." Yes / No. A tick, off at first: "It may also publish the game in the Market when it is finished."
- From then on each version goes to the same link: `https://SITE/?draft=ID`. The person opens it once and leaves the tab open.
- Over the game stands one small line: "Draft by NAME, version 5, changed 3 minutes ago". When a newer version is there: "Version 6 is here" with a button
  (never a change in the middle of a game). The owner also finds: Publish, End this draft.
- On the page itself: Share has "Send a draft" beside "Publish". A game too large for a link gets a draft instead of an error. My games lists one's drafts.
- After publishing, the draft's link leads to the game in the Market. After its end it says so in one sentence.

## 2. Rules
| | |
|---|---|
| address | 22 random characters, not to be guessed, never in a list, a search, a log line or the site map; `noindex` |
| who | signed-in people, and an agent with a pass for drafts of ONE game |
| pass | drafts: 12 hours from the yes. Publishing stays as it is (a yes of its own, one hour) unless the tick was set, then 12 hours for both |
| life | 7 days after the last change, by the store's own expiry (no deletes needed) |
| how many | 5 living drafts a person, 60 versions a person and day, 200 versions a day for the whole site (`EMBER_DRAFTS_PER_DAY`, 0 switches drafts off) |
| the same text again | costs nothing: the kit and the server compare the SHA-256 first |
| size and content | as for publishing: 1 MB, the shader rules, no control characters; the size of the picture is not asked for |
| scores | a draft sends nothing to a scoreboard; the page's practice board answers it |
| saves | under the draft's ID, apart from the published game |
| removal | the owner at any time; an administrator; with the account's ban |

**Fresh at once:** the store may answer up to 60 seconds late with an old value. Whoever opens the link the agent has just printed must see THAT version. So each
printed link may carry the version (`&v=6`) and each version has a key of its own that was never read before; the plain link may be a minute behind. Old versions
expire after a day. (The server's builder may choose another way that keeps this promise and the number of writes: at most 2 a version.)

## 3. Between page, kit and server
- `POST /api/v1/drafts` { slug, title, source, sha256, id? } -> 201/200 { ok, id, version, url, expires_at, changed } (session with CSRF, or an agent's pass; without `id` the draft of that slug is taken or made)
- `GET /api/v1/drafts/ID[?v=N]` -> { ok, id, version, title, author, updated_at, expires_at, published?: slug } and `GET /api/v1/drafts/ID/game.ember[?v=N]` -> the text
- `GET /api/v1/drafts/ID/version` -> { version } small, for the line "Version 6 is here": asked when the tab is looked at again and every 30 seconds while it is, for 30 minutes at most
- `GET /api/v1/drafts` (session): one's own. `DELETE /api/v1/drafts/ID` (owner, administrator)
- `POST /api/v1/agent/device` gets `want: "draft" | "publish"` (default publish, as today); the pass remembers what it may do
- A made-up ID costs no write, no delete and no list, and its reads are limited for each sender

## 4. Who builds what
1. **Servers and rules** (`feat/drafts-server`): routes, store, passes, limits, both servers from one set of rules, tests with controls.
2. **Page** (`feat/drafts-page`): `?draft=`, the line, Share, My games, `/agent/login`'s words for drafts.
3. **Kit** (on `feat/agent-kit-7`): `draft` (asks for the code the first time, then uploads what changed and prints the link and the number), `publish` from a draft, `link` names `draft` when a game is large; skills and the agent page: draft while working, publish when it is finished.
4. A review with fresh eyes before anything of it is live: guessing and leaking addresses, filling the store, a pass doing more than it may, a draft as a place for things that were taken out of the Market.

## 5. Later
Comments on a draft; going back to an older version on the page; a picture of each version.
