/* Ember Market Admin Panel client logic.
 * Pure 7-bit ASCII, DOM-only textContent rendering, accessible custom modals. */
(function () {
  'use strict';

  function resolveApiBase() {
    try {
      var u = new URL(window.location.href);
      var m = u.searchParams.get('market');
      if (m) {
        var parsed = new URL(m, window.location.origin);
        if (parsed.protocol === 'https:' || (parsed.protocol === 'http:' && (parsed.hostname === '127.0.0.1' || parsed.hostname === 'localhost'))) {
          return parsed.href.replace(/\/+$/, '');
        }
      }
    } catch (e) { /* ignore */ }
    return '/api/v1';
  }

  var API_BASE = resolveApiBase();

  var state = {
    user: null,
    csrfToken: '',
    providers: [],
    stats: null,
    carts: [],
    users: [],
    activeTab: 'overview',
    cartSearch: '',
    cartStatusFilter: 'all',
    cartTierFilter: 'all',
    userSearch: '',
    auditFilter: 'all',
  };

  function $(id) { return document.getElementById(id); }

  function h(tag, cls, text) {
    var el = document.createElement(tag);
    if (cls) el.className = cls;
    if (text !== undefined) el.textContent = text;
    return el;
  }

  function btn(label, cls, fn) {
    var b = h('button', 'adm-btn ' + (cls || ''), label);
    b.type = 'button';
    if (fn) b.addEventListener('click', fn);
    return b;
  }

  function badge(label, kind) {
    return h('span', 'adm-badge' + (kind ? ' adm-badge-' + kind : ''), label);
  }

  function safeReturnPath() {
    var p = (window.location && window.location.pathname) || '/admin/';
    if (p.charAt(0) !== '/' || p.charAt(1) === '/' || p.indexOf('..') >= 0) return '/admin/';
    return p;
  }

  function fmtDate(iso) {
    if (!iso) return '-';
    var s = String(iso);
    return s.length >= 19 ? s.slice(0, 10) + ' ' + s.slice(11, 19) : s;
  }

  var toastTimer = 0;
  function showToast(msg, kind) {
    var t = $('toast');
    if (!t) return;
    t.textContent = msg;
    t.className = 'adm-toast' + (kind ? ' ' + kind : '');
    t.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { t.hidden = true; }, 4500);
  }

  function askConfirm(title, message, confirmLabel, danger) {
    return new Promise(function (resolve) {
      var host = $('modalHost');
      host.textContent = '';
      var shade = h('div', 'adm-modal');
      var card = h('div', 'adm-modal-card');
      card.setAttribute('role', 'alertdialog');
      card.setAttribute('aria-modal', 'true');
      card.setAttribute('aria-label', title);
      card.appendChild(h('h3', '', title));
      card.appendChild(h('p', '', message));
      var acts = h('div', 'adm-modal-acts');
      function finish(ok) {
        host.textContent = '';
        document.removeEventListener('keydown', onKey, true);
        resolve(ok);
      }
      function onKey(e) {
        if (e.key === 'Escape') { e.preventDefault(); finish(false); }
      }
      var cancelBtn = btn('Cancel', '', function () { finish(false); });
      var okBtn = btn(confirmLabel || 'Confirm', danger ? 'adm-btn-danger' : 'adm-btn-primary', function () { finish(true); });
      acts.appendChild(cancelBtn);
      acts.appendChild(okBtn);
      card.appendChild(acts);
      shade.appendChild(card);
      shade.addEventListener('pointerdown', function (ev) { if (ev.target === shade) finish(false); });
      host.appendChild(shade);
      document.addEventListener('keydown', onKey, true);
      cancelBtn.focus();
    });
  }

  async function apiRequest(method, path, body) {
    var headers = {};
    if (body !== undefined) headers['Content-Type'] = 'application/json';
    if (method !== 'GET' && state.csrfToken) headers['X-CSRF-Token'] = state.csrfToken;
    var resp = await fetch(API_BASE + path, {
      method: method,
      credentials: 'same-origin',
      cache: 'no-store',
      headers: headers,
      body: body !== undefined ? JSON.stringify(body) : undefined,
    });
    var data = null;
    try { data = await resp.json(); } catch (e) { data = null; }
    return { ok: resp.ok, status: resp.status, data: data };
  }

  function renderHeaderUser() {
    var host = $('adminUser');
    var refBtn = $('btnRefresh');
    host.textContent = '';
    if (!state.user) {
      if (refBtn) refBtn.hidden = true;
      return;
    }
    if (refBtn) refBtn.hidden = state.user.role !== 'admin';
    var pill = h('span', 'adm-user-pill');
    pill.appendChild(h('span', '', '@' + state.user.handle));
    pill.appendChild(badge(state.user.role, state.user.role === 'admin' ? 'admin' : ''));
    host.appendChild(pill);
    host.appendChild(btn('Sign Out', 'adm-btn-sm', async function () {
      await apiRequest('POST', '/auth/logout');
      state.user = null;
      state.csrfToken = '';
      boot();
    }));
  }

  function showGate(title, message, buildActions) {
    $('dashboard').hidden = true;
    $('authGate').hidden = false;
    $('gateTitle').textContent = title;
    $('gateMsg').textContent = message;
    var acts = $('gateActions');
    acts.textContent = '';
    if (buildActions) buildActions(acts);
  }

  function startLogin(providerId) {
    var ret = encodeURIComponent(safeReturnPath());
    window.location.assign(API_BASE + '/auth/login?provider=' + encodeURIComponent(providerId) + '&return_to=' + ret);
  }

  function renderOverview() {
    var pane = $('pane-overview');
    pane.textContent = '';
    var st = state.stats;
    if (!st) {
      pane.appendChild(h('p', 'adm-muted', 'No stats loaded yet.'));
      return;
    }

    var kpis = h('div', 'adm-kpis');
    function addKpi(label, val, sub) {
      var k = h('div', 'adm-kpi');
      k.appendChild(h('div', 'adm-kpi-label', label));
      k.appendChild(h('div', 'adm-kpi-val', String(val)));
      if (sub) k.appendChild(h('div', 'adm-kpi-sub', sub));
      kpis.appendChild(k);
    }
    addKpi('Total Carts', st.total_carts, st.active_carts + ' active / ' + st.delisted_carts + ' delisted');
    addKpi('Official vs Community', st.official_carts + ' / ' + st.community_carts, st.featured_carts + ' featured');
    addKpi('Total Installs', st.total_installs, 'Downloads & telemetry');
    addKpi('Registered Users', st.total_users, st.admin_users + ' admin / ' + st.banned_users + ' banned');
    addKpi('Total Publishes', st.total_publishes, 'New releases & updates');
    addKpi('Rate-Limit Blocks', st.rate_limit_rejections, '429 rejections');
    pane.appendChild(kpis);

    var grid = h('div', 'adm-grid-2');

    // Runtime version distribution bar chart
    var rtCard = h('div', 'adm-card');
    rtCard.appendChild(h('h3', '', 'Runtime Version Breakdown'));
    var rtEntries = Object.keys(st.runtime_versions || {}).map(function (k) {
      return { ver: k, count: st.runtime_versions[k] || 0 };
    }).sort(function (a, b) { return b.count - a.count; });

    if (!rtEntries.length) {
      rtCard.appendChild(h('p', 'adm-muted', 'No runtime telemetry recorded yet (clients send X-Ember-Runtime header).'));
    } else {
      var totalRt = rtEntries.reduce(function (s, x) { return s + x.count; }, 0) || 1;
      var bars = h('div', 'adm-bars');
      rtEntries.forEach(function (item) {
        var pct = Math.round((item.count * 100) / totalRt);
        var row = h('div', 'adm-bar-row');
        row.appendChild(h('span', 'mono', item.ver));
        var track = h('div', 'adm-bar-track');
        var fill = h('div', 'adm-bar-fill');
        fill.style.width = Math.max(4, pct) + '%';
        track.appendChild(fill);
        row.appendChild(track);
        row.appendChild(h('span', 'mono', item.count + ' (' + pct + '%)'));
        bars.appendChild(row);
      });
      rtCard.appendChild(bars);
    }
    grid.appendChild(rtCard);

    // Top Carts by Installs
    var topCard = h('div', 'adm-card');
    topCard.appendChild(h('h3', '', 'Top Carts by Installs'));
    var topList = st.top_carts || [];
    if (!topList.length) {
      topCard.appendChild(h('p', 'adm-muted', 'No carts in catalog yet.'));
    } else {
      var wrap = h('div', 'adm-table-wrap');
      var tbl = h('table', 'adm-table');
      var th = h('thead');
      var hr = h('tr');
      ['Cart', 'Tier', 'Status', 'Installs'].forEach(function (c) { hr.appendChild(h('th', '', c)); });
      th.appendChild(hr);
      tbl.appendChild(th);
      var tb = h('tbody');
      topList.forEach(function (c) {
        var tr = h('tr');
        var tdName = h('td');
        tdName.appendChild(h('strong', '', c.title));
        tdName.appendChild(h('div', 'adm-muted mono', c.slug));
        tr.appendChild(tdName);
        var tdTier = h('td');
        tdTier.appendChild(c.official ? badge('Official', 'official') : badge('Community', ''));
        tr.appendChild(tdTier);
        var tdSt = h('td');
        tdSt.appendChild(badge(c.status || 'active', c.status || 'active'));
        tr.appendChild(tdSt);
        tr.appendChild(h('td', 'mono', String(c.installs || 0)));
        tb.appendChild(tr);
      });
      tbl.appendChild(tb);
      wrap.appendChild(tbl);
      topCard.appendChild(wrap);
    }
    grid.appendChild(topCard);
    pane.appendChild(grid);

    // Recent Audit Log
    var audCard = h('div', 'adm-card');
    audCard.appendChild(h('h3', '', 'Recent Audit Log'));
    audCard.appendChild(buildAuditTable((st.recent_audit || []).slice(0, 15)));
    pane.appendChild(audCard);
  }

  function buildAuditTable(entries) {
    if (!entries || !entries.length) {
      return h('p', 'adm-muted', 'No audit events recorded yet.');
    }
    var wrap = h('div', 'adm-table-wrap');
    var tbl = h('table', 'adm-table');
    var thead = h('thead');
    var hr = h('tr');
    ['Time (UTC)', 'Actor', 'Action', 'Target', 'Detail'].forEach(function (c) { hr.appendChild(h('th', '', c)); });
    thead.appendChild(hr);
    tbl.appendChild(thead);
    var tbody = h('tbody');
    entries.forEach(function (ev) {
      var tr = h('tr');
      tr.appendChild(h('td', 'mono', fmtDate(ev.ts)));
      tr.appendChild(h('td', 'mono', ev.actor_handle || ev.actor_id || 'system'));
      tr.appendChild(h('td', 'mono', ev.action));
      tr.appendChild(h('td', 'mono', ev.target || '-'));
      tr.appendChild(h('td', 'adm-muted', ev.detail || ''));
      tbody.appendChild(tr);
    });
    tbl.appendChild(tbody);
    wrap.appendChild(tbl);
    return wrap;
  }

  function renderCatalog() {
    var pane = $('pane-catalog');
    pane.textContent = '';

    var card = h('div', 'adm-card');
    card.appendChild(h('h3', '', 'Catalog Management (' + state.carts.length + ')'));

    var filters = h('div', 'adm-filters');
    var searchIn = h('input', 'adm-input');
    searchIn.type = 'search';
    searchIn.placeholder = 'Search slug, title, or author...';
    searchIn.value = state.cartSearch;
    searchIn.addEventListener('input', function () {
      state.cartSearch = searchIn.value;
      renderCatalogRows(tbody);
    });

    var statusSel = h('select', 'adm-select');
    [['all', 'All statuses'], ['active', 'Active'], ['delisted', 'Delisted'], ['pending', 'Pending']].forEach(function (p) {
      var o = h('option', '', p[1]); o.value = p[0]; statusSel.appendChild(o);
    });
    statusSel.value = state.cartStatusFilter;
    statusSel.addEventListener('change', function () {
      state.cartStatusFilter = statusSel.value;
      renderCatalogRows(tbody);
    });

    var tierSel = h('select', 'adm-select');
    [['all', 'All tiers'], ['official', 'Official'], ['community', 'Community'], ['featured', 'Featured']].forEach(function (p) {
      var o = h('option', '', p[1]); o.value = p[0]; tierSel.appendChild(o);
    });
    tierSel.value = state.cartTierFilter;
    tierSel.addEventListener('change', function () {
      state.cartTierFilter = tierSel.value;
      renderCatalogRows(tbody);
    });

    filters.appendChild(searchIn);
    filters.appendChild(statusSel);
    filters.appendChild(tierSel);
    card.appendChild(filters);

    var wrap = h('div', 'adm-table-wrap');
    var tbl = h('table', 'adm-table');
    var thead = h('thead');
    var hr = h('tr');
    ['Cart', 'Version', 'Author', 'Badges', 'Installs', 'Status', 'Actions'].forEach(function (c) { hr.appendChild(h('th', '', c)); });
    thead.appendChild(hr);
    tbl.appendChild(thead);
    var tbody = h('tbody');
    tbl.appendChild(tbody);
    wrap.appendChild(tbl);
    card.appendChild(wrap);
    pane.appendChild(card);

    renderCatalogRows(tbody);
  }

  function renderCatalogRows(tbody) {
    tbody.textContent = '';
    var q = state.cartSearch.trim().toLowerCase();
    var list = state.carts.filter(function (c) {
      if (state.cartStatusFilter !== 'all' && (c.status || 'active') !== state.cartStatusFilter) return false;
      if (state.cartTierFilter === 'official' && !c.official) return false;
      if (state.cartTierFilter === 'community' && c.official) return false;
      if (state.cartTierFilter === 'featured' && !c.featured) return false;
      if (q) {
        var hay = (c.slug + ' ' + c.title + ' ' + c.author + ' ' + (c.owner_handle || '')).toLowerCase();
        if (hay.indexOf(q) < 0) return false;
      }
      return true;
    });

    if (!list.length) {
      var trEmpty = h('tr');
      var tdEmpty = h('td', 'adm-muted', 'No matching carts.');
      tdEmpty.colSpan = 7;
      trEmpty.appendChild(tdEmpty);
      tbody.appendChild(trEmpty);
      return;
    }

    list.forEach(function (c) {
      var tr = h('tr');
      var tdName = h('td');
      tdName.appendChild(h('strong', '', c.title));
      tdName.appendChild(h('div', 'adm-muted mono', c.slug));
      tr.appendChild(tdName);

      tr.appendChild(h('td', 'mono', c.version + ' (#' + c.version_code + ')'));

      var tdAuth = h('td');
      tdAuth.appendChild(h('div', '', c.author));
      if (c.owner_handle) tdAuth.appendChild(h('div', 'adm-muted mono', '@' + c.owner_handle));
      tr.appendChild(tdAuth);

      var tdBadges = h('td');
      var bg = h('div', 'adm-badges');
      if (c.kind === 'bootloader') bg.appendChild(badge('Bootloader', 'official'));
      if (c.official) bg.appendChild(badge('Official', 'official'));
      else bg.appendChild(badge('Community', ''));
      if (c.signed) bg.appendChild(badge('Signed', 'signed'));
      if (c.featured) bg.appendChild(badge('Featured', 'featured'));
      tdBadges.appendChild(bg);
      tr.appendChild(tdBadges);

      tr.appendChild(h('td', 'mono', String(c.installs || 0)));

      var tdSt = h('td');
      var st = c.status || 'active';
      tdSt.appendChild(badge(st, st));
      tr.appendChild(tdSt);

      var tdAct = h('td');
      var acts = h('div', 'adm-row-acts');
      acts.appendChild(btn(c.featured ? 'Unfeature' : 'Feature', 'adm-btn-sm', async function () {
        var r = await apiRequest('PATCH', '/admin/carts/' + encodeURIComponent(c.slug), { featured: !c.featured });
        if (!r.ok) { showToast((r.data && r.data.error) || 'Update failed', 'err'); return; }
        showToast((!c.featured ? 'Featured ' : 'Unfeatured ') + c.slug, 'ok');
        await loadAllData();
      }));

      var nextStatus = st === 'active' ? 'delisted' : 'active';
      var stLabel = st === 'active' ? 'Delist' : 'Restore';
      acts.appendChild(btn(stLabel, 'adm-btn-sm', async function () {
        if (nextStatus === 'delisted') {
          var yes = await askConfirm('Delist ' + c.slug + '?', 'This hides the cart from the public catalog and blocks downloads until restored.', 'Delist', true);
          if (!yes) return;
        }
        var r = await apiRequest('PATCH', '/admin/carts/' + encodeURIComponent(c.slug), { status: nextStatus });
        if (!r.ok) { showToast((r.data && r.data.error) || 'Status update failed', 'err'); return; }
        showToast('Updated ' + c.slug + ' -> ' + nextStatus, 'ok');
        await loadAllData();
      }));

      acts.appendChild(btn('Delete', 'adm-btn-sm adm-btn-danger', async function () {
        var yes = await askConfirm('Delete ' + c.slug + '?', 'Permanently remove this cart from the market catalog?', 'Delete Cart', true);
        if (!yes) return;
        var r = await apiRequest('DELETE', '/admin/carts/' + encodeURIComponent(c.slug));
        if (!r.ok) { showToast((r.data && r.data.error) || 'Delete failed', 'err'); return; }
        showToast('Deleted cart ' + c.slug, 'ok');
        await loadAllData();
      }));

      tdAct.appendChild(acts);
      tr.appendChild(tdAct);
      tbody.appendChild(tr);
    });
  }

  function renderUsers() {
    var pane = $('pane-users');
    pane.textContent = '';

    var card = h('div', 'adm-card');
    card.appendChild(h('h3', '', 'Users & Access (' + state.users.length + ')'));

    var filters = h('div', 'adm-filters');
    var searchIn = h('input', 'adm-input');
    searchIn.type = 'search';
    searchIn.placeholder = 'Search handle, email, or provider...';
    searchIn.value = state.userSearch;
    searchIn.addEventListener('input', function () {
      state.userSearch = searchIn.value;
      renderUserRows(tbody);
    });
    filters.appendChild(searchIn);
    card.appendChild(filters);

    var wrap = h('div', 'adm-table-wrap');
    var tbl = h('table', 'adm-table');
    var thead = h('thead');
    var hr = h('tr');
    ['User', 'Provider', 'Role', 'Carts', 'Status', 'Last Login', 'Actions'].forEach(function (c) { hr.appendChild(h('th', '', c)); });
    thead.appendChild(hr);
    tbl.appendChild(thead);
    var tbody = h('tbody');
    tbl.appendChild(tbody);
    wrap.appendChild(tbl);
    card.appendChild(wrap);
    pane.appendChild(card);

    renderUserRows(tbody);
  }

  function renderUserRows(tbody) {
    tbody.textContent = '';
    var q = state.userSearch.trim().toLowerCase();
    var list = state.users.filter(function (u) {
      if (!q) return true;
      var hay = (u.handle + ' ' + u.display_name + ' ' + (u.email || '') + ' ' + u.provider).toLowerCase();
      return hay.indexOf(q) >= 0;
    });

    if (!list.length) {
      var trEmpty = h('tr');
      var tdEmpty = h('td', 'adm-muted', 'No users found.');
      tdEmpty.colSpan = 7;
      trEmpty.appendChild(tdEmpty);
      tbody.appendChild(trEmpty);
      return;
    }

    list.forEach(function (u) {
      var isSelf = state.user && u.id === state.user.id;
      var tr = h('tr');
      var tdUser = h('td');
      tdUser.appendChild(h('strong', '', '@' + u.handle + (isSelf ? ' (you)' : '')));
      tdUser.appendChild(h('div', 'adm-muted', u.email || u.display_name));
      tr.appendChild(tdUser);

      tr.appendChild(h('td', 'mono', u.provider));

      var tdRole = h('td');
      tdRole.appendChild(badge(u.role, u.role === 'admin' ? 'admin' : ''));
      tr.appendChild(tdRole);

      tr.appendChild(h('td', 'mono', String(u.cart_count || 0)));

      var tdSt = h('td');
      tdSt.appendChild(u.banned ? badge('Banned', 'delisted') : badge('Active', 'active'));
      tr.appendChild(tdSt);

      tr.appendChild(h('td', 'mono', fmtDate(u.last_login_at)));

      var tdAct = h('td');
      var acts = h('div', 'adm-row-acts');
      var nextRole = u.role === 'admin' ? 'author' : 'admin';
      var roleBtn = btn(u.role === 'admin' ? 'Demote' : 'Make Admin', 'adm-btn-sm', async function () {
        var yes = await askConfirm(
          (nextRole === 'admin' ? 'Promote ' : 'Demote ') + '@' + u.handle + '?',
          'Change role to ' + nextRole + '?',
          'Confirm',
          nextRole !== 'admin'
        );
        if (!yes) return;
        var r = await apiRequest('PATCH', '/admin/users/' + encodeURIComponent(u.id), { role: nextRole });
        if (!r.ok) { showToast((r.data && r.data.error) || 'Role change failed', 'err'); return; }
        showToast('Updated @' + u.handle + ' role to ' + nextRole, 'ok');
        await loadAllData();
      });
      if (isSelf) roleBtn.disabled = true;
      acts.appendChild(roleBtn);

      var banBtn = btn(u.banned ? 'Unban' : 'Ban', 'adm-btn-sm ' + (u.banned ? '' : 'adm-btn-danger'), async function () {
        var nextBan = !u.banned;
        var yes = await askConfirm(
          (nextBan ? 'Ban ' : 'Unban ') + '@' + u.handle + '?',
          nextBan ? 'Active sessions will be revoked and publishing will be blocked.' : 'Restore account access for this user?',
          nextBan ? 'Ban User' : 'Unban User',
          nextBan
        );
        if (!yes) return;
        var r = await apiRequest('PATCH', '/admin/users/' + encodeURIComponent(u.id), { banned: nextBan });
        if (!r.ok) { showToast((r.data && r.data.error) || 'Update failed', 'err'); return; }
        showToast((nextBan ? 'Banned @' : 'Unbanned @') + u.handle, 'ok');
        await loadAllData();
      });
      if (isSelf) banBtn.disabled = true;
      acts.appendChild(banBtn);

      tdAct.appendChild(acts);
      tr.appendChild(tdAct);
      tbody.appendChild(tr);
    });
  }

  function renderHealth() {
    var pane = $('pane-health');
    pane.textContent = '';
    var st = state.stats;
    if (!st) return;

    var grid = h('div', 'adm-health-grid');
    function addHealth(title, value, ok, detail) {
      var c = h('div', 'adm-card');
      c.appendChild(h('div', 'adm-kpi-label', title));
      var valRow = h('div', 'adm-kpi-val');
      valRow.style.fontSize = '18px';
      var dot = h('span', 'adm-status-dot' + (ok ? '' : ' bad'));
      valRow.appendChild(dot);
      valRow.appendChild(document.createTextNode(value));
      c.appendChild(valRow);
      if (detail) c.appendChild(h('div', 'adm-kpi-sub', detail));
      grid.appendChild(c);
    }

    var storage = st.storage || { mode: 'unknown', kv_bound: false, healthy: false };
    addHealth('API Status', 'Online (v1)', true, 'Authenticated admin session active');
    addHealth('Storage Backend', storage.mode, !!storage.healthy, storage.kv_bound ? 'Read/Write store bound' : 'Static read-only mode');
    addHealth('Rate Limiter', String(st.rate_limit_rejections || 0) + ' blocks', true, 'Sliding-window IP + user caps');
    var provNames = (st.providers || []).map(function (p) { return p.name; }).join(', ') || 'None';
    addHealth('SSO Providers', String((st.providers || []).length) + ' active', (st.providers || []).length > 0, provNames);
    pane.appendChild(grid);

    // Leaderboard moderation quick action
    var lbCard = h('div', 'adm-card');
    lbCard.style.marginBottom = '16px';
    lbCard.appendChild(h('h3', '', 'Leaderboard Moderation'));
    lbCard.appendChild(h('p', 'adm-muted', 'Remove an abusive or cheated leaderboard entry by cart slug and entry ID.'));
    var lbForm = h('div', 'adm-lb-form');
    var inSlug = h('input', 'adm-input mono');
    inSlug.placeholder = 'cart slug (e.g. ember_spark)';
    var inEntry = h('input', 'adm-input mono');
    inEntry.placeholder = 'entry_id';
    var lbBtn = btn('Remove Entry', 'adm-btn-danger', async function () {
      var s = inSlug.value.trim(), eid = inEntry.value.trim();
      if (!s || !eid) { showToast('Enter both cart slug and entry ID.', 'err'); return; }
      var yes = await askConfirm('Remove Leaderboard Entry?', 'Delete entry ' + eid + ' from ' + s + '?', 'Remove', true);
      if (!yes) return;
      var r = await apiRequest('DELETE', '/admin/leaderboards/' + encodeURIComponent(s) + '/' + encodeURIComponent(eid));
      if (!r.ok) { showToast((r.data && r.data.error) || 'Delete failed', 'err'); return; }
      showToast(r.data && r.data.removed ? ('Removed entry ' + eid) : ('Entry ' + eid + ' not found (logged)'), 'ok');
      inEntry.value = '';
      await loadAllData();
    });
    lbForm.appendChild(inSlug);
    lbForm.appendChild(inEntry);
    lbForm.appendChild(lbBtn);
    lbCard.appendChild(lbForm);
    pane.appendChild(lbCard);

    // Full Audit Log Viewer
    var audCard = h('div', 'adm-card');
    audCard.appendChild(h('h3', '', 'Audit Log Viewer'));
    var audFilters = h('div', 'adm-filters');
    var actSel = h('select', 'adm-select');
    var actions = ['all', 'auth.login', 'auth.logout', 'cart.publish', 'admin.cart.update', 'admin.cart.delete', 'admin.user.update', 'admin.leaderboard.delete'];
    actions.forEach(function (a) {
      var o = h('option', '', a === 'all' ? 'All actions' : a);
      o.value = a;
      actSel.appendChild(o);
    });
    actSel.value = state.auditFilter;
    var tableHost = h('div');
    function fillAudit() {
      tableHost.textContent = '';
      var list = (st.recent_audit || []).filter(function (ev) {
        return state.auditFilter === 'all' || ev.action === state.auditFilter;
      });
      tableHost.appendChild(buildAuditTable(list));
    }
    actSel.addEventListener('change', function () {
      state.auditFilter = actSel.value;
      fillAudit();
    });
    audFilters.appendChild(actSel);
    audCard.appendChild(audFilters);
    fillAudit();
    audCard.appendChild(tableHost);
    pane.appendChild(audCard);
  }

  function renderAllTabs() {
    renderOverview();
    renderCatalog();
    renderUsers();
    renderHealth();
  }

  function switchTab(name) {
    state.activeTab = name;
    var tabs = document.querySelectorAll('.adm-tab');
    for (var i = 0; i < tabs.length; i++) {
      var t = tabs[i];
      var on = t.getAttribute('data-tab') === name;
      t.setAttribute('aria-selected', on ? 'true' : 'false');
    }
    ['overview', 'catalog', 'users', 'health'].forEach(function (p) {
      var el = $('pane-' + p);
      if (el) el.hidden = p !== name;
    });
  }

  async function loadAllData() {
    var results = await Promise.all([
      apiRequest('GET', '/admin/stats'),
      apiRequest('GET', '/admin/carts'),
      apiRequest('GET', '/admin/users'),
    ]);
    if (!results[0].ok) {
      showToast((results[0].data && results[0].data.error) || 'Failed to load admin stats', 'err');
      return false;
    }
    state.stats = results[0].data.stats;
    state.carts = (results[1].ok && results[1].data && results[1].data.carts) || [];
    state.users = (results[2].ok && results[2].data && results[2].data.users) || [];
    renderAllTabs();
    return true;
  }

  async function boot() {
    try {
      var pRes = await apiRequest('GET', '/auth/providers');
      state.providers = (pRes.ok && pRes.data && Array.isArray(pRes.data.providers)) ? pRes.data.providers : [];
      var mRes = await apiRequest('GET', '/auth/me');
      if (mRes.ok && mRes.data && mRes.data.authenticated && mRes.data.user) {
        state.user = mRes.data.user;
        state.csrfToken = mRes.data.csrf_token || '';
      } else {
        state.user = null;
        state.csrfToken = '';
      }
    } catch (e) {
      renderHeaderUser();
      showGate('Backend Unavailable', 'Could not reach the Ember Market API at /api/v1.', function (acts) {
        acts.appendChild(btn('Retry', 'adm-btn-primary', boot));
      });
      return;
    }

    renderHeaderUser();

    if (!state.user) {
      showGate('Sign In Required', 'Authenticate with Single Sign-On to access the Ember Market Admin Panel.', function (acts) {
        if (!state.providers.length) {
          acts.appendChild(h('p', 'adm-muted', 'No SSO providers are configured on this server. Configure GitHub, Google, or OIDC env vars (or EMBER_ALLOW_DEV_AUTH=1 locally).'));
          return;
        }
        state.providers.forEach(function (p) {
          acts.appendChild(btn('Sign In with ' + p.name, 'adm-btn-primary', function () {
            startLogin(p.id);
          }));
        });
      });
      return;
    }

    if (state.user.role !== 'admin') {
      showGate('403 - Admin Access Required', 'Signed in as @' + state.user.handle + ' (' + state.user.role + '). Administrator privileges are required to view this dashboard.', function (acts) {
        var back = h('a', 'adm-btn adm-btn-primary', 'Return to Ember Pocket');
        back.href = '../';
        acts.appendChild(back);
      });
      return;
    }

    $('authGate').hidden = true;
    $('dashboard').hidden = false;
    await loadAllData();
    switchTab(state.activeTab);
  }

  var tabBtns = document.querySelectorAll('.adm-tab');
  for (var i = 0; i < tabBtns.length; i++) {
    tabBtns[i].addEventListener('click', function (ev) {
      switchTab(ev.currentTarget.getAttribute('data-tab'));
    });
  }
  var refBtn = $('btnRefresh');
  if (refBtn) {
    refBtn.addEventListener('click', function () {
      loadAllData().then(function (ok) { if (ok) showToast('Dashboard refreshed.', 'ok'); });
    });
  }

  boot();
})();
