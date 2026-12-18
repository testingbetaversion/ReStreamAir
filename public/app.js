// MARK: - Icons

// A single consistent line-icon style throughout: 24x24 viewBox, 1.75
// stroke, round caps/joins, no fills except where a solid glyph reads
// better at small sizes (play/stop/close-dot).
const ICONS = {
  sun: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="4"/><path d="M12 2v2.5M12 19.5V22M4.9 4.9l1.8 1.8M17.3 17.3l1.8 1.8M2 12h2.5M19.5 12H22M4.9 19.1l1.8-1.8M17.3 6.7l1.8-1.8"/></svg>`,
  moon: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M20 14.5A8.5 8.5 0 1 1 9.5 4a6.7 6.7 0 0 0 10.5 10.5Z"/></svg>`,
  providers: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="4" width="18" height="6" rx="1.6"/><rect x="3" y="14" width="18" height="6" rx="1.6"/><circle cx="7" cy="7" r=".6" fill="currentColor" stroke="none"/><circle cx="7" cy="17" r=".6" fill="currentColor" stroke="none"/></svg>`,
  monitor: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M3 13h3.5l2-7 4 14 2-9 1.5 2H21"/></svg>`,
  logs: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M14.5 3H7a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V8.5L14.5 3Z"/><path d="M14.5 3v4.5a1 1 0 0 0 1 1H20M9 13h6M9 16.5h6"/></svg>`,
  keys: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="7.5" cy="12" r="4"/><path d="M11.3 12H21M17 12v3.2M20 12v2.2"/></svg>`,
  settings: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 0 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 0 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.6a1.65 1.65 0 0 0 1-1.51V3a2 2 0 0 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 0 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1Z"/></svg>`,
  help: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><path d="M9.3 9.2a2.8 2.8 0 0 1 5.4 1c0 1.8-2.7 2.3-2.7 4"/><circle cx="12" cy="17" r=".7" fill="currentColor" stroke="none"/></svg>`,
  plus: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round"><path d="M12 5v14M5 12h14"/></svg>`,
  search: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="11" r="6.5"/><path d="M20 20l-4.3-4.3"/></svg>`,
  play: `<svg viewBox="0 0 24 24" fill="currentColor" stroke="none"><path d="M7.5 5.1v13.8l11-6.9-11-6.9Z"/></svg>`,
  stop: `<svg viewBox="0 0 24 24" fill="currentColor" stroke="none"><rect x="6" y="6" width="12" height="12" rx="2"/></svg>`,
  check: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M5 12.5l5 5L20 6.5"/></svg>`,
  refresh: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M20 11A8 8 0 1 0 20.9 15.5M20 4v6h-6"/></svg>`,
  trash: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M4 7h16M9.5 7V5a1.5 1.5 0 0 1 1.5-1.5h2A1.5 1.5 0 0 1 14.5 5v2M7 7l.8 12.1a1.6 1.6 0 0 0 1.6 1.4h5.2a1.6 1.6 0 0 0 1.6-1.4L17 7M10.2 11v6M13.8 11v6"/></svg>`,
  copy: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><rect x="8.5" y="8.5" width="11.5" height="11.5" rx="1.8"/><path d="M15.5 8.5V5.8a1.8 1.8 0 0 0-1.8-1.8H5.8A1.8 1.8 0 0 0 4 5.8v7.9a1.8 1.8 0 0 0 1.8 1.8h2.7"/></svg>`,
  logout: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M9.5 21H6a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h3.5M16 16.5l4.5-4.5-4.5-4.5M20.5 12H9.5"/></svg>`,
  broadcast: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="2" fill="currentColor" stroke="none"/><path d="M8.3 8.3a5.2 5.2 0 0 0 0 7.4M15.7 8.3a5.2 5.2 0 0 1 0 7.4M5 5a10 10 0 0 0 0 14M19 5a10 10 0 0 1 0 14"/></svg>`,
  grid: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="8" height="8" rx="1.6"/><rect x="13" y="3" width="8" height="8" rx="1.6"/><rect x="3" y="13" width="8" height="8" rx="1.6"/><rect x="13" y="13" width="8" height="8" rx="1.6"/></svg>`,
  close: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round"><path d="M6 6l12 12M18 6L6 18"/></svg>`,
  pip: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="4.5" width="18" height="14" rx="1.8"/><rect x="12.5" y="12" width="7" height="5" rx="1.1" fill="currentColor" stroke="none"/></svg>`,
  expand: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M8.5 3.5H4v4.5M15.5 3.5H20v4.5M20 15.5V20h-4.5M4 15.5V20h4.5"/></svg>`,
  eye: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12Z"/><circle cx="12" cy="12" r="3"/></svg>`,
  download: `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M12 3.5v11.5M7.5 11l4.5 4.5L16.5 11M5 18.5h14"/></svg>`,
};

function iconSvg(name) {
  const raw = ICONS[name] || "";
  return raw.replace("<svg ", '<svg class="icon" ');
}

function applyIcons(root) {
  (root || document).querySelectorAll("[data-icon]").forEach((el) => {
    const name = el.dataset.icon;
    if (el.dataset.iconApplied === name) return;
    el.innerHTML = iconSvg(name);
    el.dataset.iconApplied = name;
  });
}

// MARK: - State

let state = { providers: [], apiKeys: [] };
let selectedProviderId = null;
let selectedStreamId = null;
let hls = null;
let pipHls = null;
let pipStreamId = null;
let selectedPlaybackKeyId;
let currentView = "server";
// Help: which reference document /help?doc=… shows ("" = the quick-start
// cards), and an anchor inside it to scroll to once it has loaded.
const HELP_DOCS = {
  readme: { file: "README.md", title: "README" },
  api: { file: "API.md", title: "HTTP API reference" },
  events: { file: "EVENTS.md", title: "Events, logs & webhooks" },
  scripting: { file: "SCRIPTING.md", title: "Provider scripting" },
};
let helpDoc = "";
let helpAnchor = location.hash.startsWith("#doc-") ? location.hash.slice(5) : "";
let eventSource = null;
let authenticated = false;
let probeResult = null;
let selectedRepIds = new Set();
let bootStarted = false;
let bootPromise = null;
let editingNewStream = false;
let lastEditorStreamId = null;
let decryptionKeysManuallyShown = false;

const $ = (selector) => document.querySelector(selector);

const refreshSettings = {
  eventsIntervalMs: 1000, stateRefreshMs: 4000,
  logsRefreshMs: 2000, activityRefreshMs: 1000,
};
const refreshPolls = new Set();

function armRefreshPoll(poll) {
  clearInterval(poll.timer);
  poll.timer = null;
  const delay = refreshSettings[poll.key];
  if (!delay) return;
  poll.timer = setInterval(async () => {
    if (poll.busy || !authenticated) return;
    poll.busy = true;
    try { await poll.callback(); } catch (_) { /* request handles sign-in failures */ }
    finally { poll.busy = false; }
  }, delay);
}

function startRefreshPoll(callback, key) {
  const poll = { callback, key, timer: null, busy: false };
  refreshPolls.add(poll);
  armRefreshPoll(poll);
  return poll;
}

function stopRefreshPoll(poll) {
  if (!poll) return;
  clearInterval(poll.timer);
  refreshPolls.delete(poll);
}

function applyRefreshSettings(settings) {
  if (!settings) return;
  const changed = new Set();
  for (const key of Object.keys(refreshSettings)) {
    const value = settings[key];
    if (Number.isInteger(value) && (value === 0 || (value >= 100 && value <= 3600000)) && value !== refreshSettings[key]) {
      refreshSettings[key] = value;
      changed.add(key);
    }
  }
  for (const poll of refreshPolls) if (changed.has(poll.key)) armRefreshPoll(poll);
  if (authenticated) $("#monitorStatus").textContent = refreshSettings.eventsIntervalMs ? "Live" : "Auto-refresh paused";
}


async function request(path, options = {}) {
  // Any change marks the state as moved on, before and after it lands, so a
  // background refresh that was already in flight can't paint its older
  // snapshot over the result (a deleted provider reappearing until the next
  // poll, for one).
  const mutating = Boolean(options.method) && options.method !== "GET";
  if (mutating) stateMutationEpoch++;
  let response;
  try {
    response = await fetch(path, {
      ...options,
      headers: {
        "content-type": "application/json",
        ...(options.headers || {}),
      },
    });
  } finally {
    if (mutating) stateMutationEpoch++;
  }
  if (response.status === 401) {
    authenticated = false;
    showAuthScreen();
    throw new Error("Sign-in required.");
  }
  const payload = await response.json().catch(() => ({}));
  if (!response.ok) {
    const error = new Error(payload.error || `HTTP ${response.status}`);
    error.status = response.status;
    throw error;
  }
  return payload;
}

let refreshPromise = null;
let stateMutationEpoch = 0;

async function refreshOnce() {
  const epoch = stateMutationEpoch;
  const fresh = await request("/api/state");
  // A GET issued just before Start can arrive after the POST response and used
  // to paint the old `stopped` snapshot over the new running state. That made
  // a successful broadcast visibly "drop" until another refresh.
  if (epoch !== stateMutationEpoch) return;
  const previousPlaybackKey = selectedPlaybackKey()?.key;
  state = fresh;
  applyRefreshSettings(state.refresh);
  if (!selectedProviderId && state.providers[0]) selectedProviderId = state.providers[0].id;
  const provider = selectedProvider();
  if (!provider) selectedProviderId = null;
  // Never steal the selection away from an in-progress "New Stream" draft —
  // otherwise the periodic background poll silently swaps selectedStreamId
  // to some existing stream mid-edit, and the whole draft (including any
  // representations just picked) gets replaced by that stream's saved data.
  if (!editingNewStream && !selectedStream() && provider?.streams[0]) selectedStreamId = provider.streams[0].id;
  render();
  if (previousPlaybackKey !== selectedPlaybackKey()?.key) reloadPlaybackForUser();
}

function refresh() {
  // setInterval does not wait for the previous tick. Under load, overlapping
  // state requests and full DOM renders made the panel look frozen precisely
  // when several channels were starting. Coalesce every caller onto one refresh.
  if (!refreshPromise) {
    refreshPromise = refreshOnce().finally(() => { refreshPromise = null; });
  }
  return refreshPromise;
}

function selectedProvider() {
  return state.providers.find((provider) => provider.id === selectedProviderId);
}

function selectedStream() {
  const provider = selectedProvider();
  return provider?.streams.find((stream) => stream.id === selectedStreamId);
}

function render() {
  renderPlaybackUser();
  renderProviders();
  renderEditor();
  renderKeys();
  renderStreamsGrid();
  renderViewHeader();
  renderUpdateBanner();
  applyIcons();
}

function appVersionLabel() {
  const v = state.version || {};
  return v.isRelease ? `v${v.version}` : "dev build";
}

function appVersionSubtitle() {
  const v = state.version || {};
  if (v.updateAvailable) return `update available: v${v.latest}`;
  if (v.commit && v.commit !== "unknown") return v.commit;
  if (v.error) return v.error;
  return v.latest ? "up to date" : "";
}

// A dismissible banner under the nav when a newer release than this binary
// exists on GitHub. Only a real (non-dev) build that the update check found to
// be behind shows it.
let updateBannerDismissed = false;
function renderUpdateBanner() {
  const banner = $("#updateBanner");
  if (!banner) return;
  const v = state.version || {};
  const show = Boolean(v.updateAvailable) && !updateBannerDismissed;
  banner.classList.toggle("hidden", !show);
  if (show) {
    banner.querySelector(".update-banner-text").textContent =
      `A newer build is available — v${v.latest} (you're on v${v.version}). Download it from the latest GitHub release and restart.`;
  }
}

function renderViewHeader() {
  if (currentView === "server") {
    $("#viewTitle").textContent = "Server information";
    $("#viewMeta").textContent = "Host health, capacity, and build information.";
  } else if (currentView === "monitor") {
    $("#viewTitle").textContent = "Monitoring";
    $("#viewMeta").textContent = "Live bandwidth by stream and by connected client.";
  } else if (currentView === "grid") {
    const filtered = streamsGridProviderId && state.providers.find((p) => p.id === streamsGridProviderId);
    $("#viewTitle").textContent = filtered ? filtered.name : "All streams";
    $("#viewMeta").textContent = filtered
      ? `${filtered.streams.length} configured stream${filtered.streams.length === 1 ? "" : "s"}`
      : "Every stream across every provider, at a glance.";
  } else if (currentView === "logs") {
    $("#viewTitle").textContent = "Logs";
    $("#viewMeta").textContent = "Manifest fetches, segment downloads, and proxy activity.";
  } else if (currentView === "keys") {
    $("#viewTitle").textContent = "API Keys";
    $("#viewMeta").textContent = "Generate keys to require authentication for stream playback.";
  } else if (currentView === "settings") {
    $("#viewTitle").textContent = "Settings";
    $("#viewMeta").textContent = "Server port and admin accounts.";
  } else if (currentView === "help") {
    $("#viewTitle").textContent = "Help";
    $("#viewMeta").textContent = "How the panel, scripts, and DRM work.";
  } else {
    $("#viewTitle").textContent = "Providers";
    $("#viewMeta").textContent = "Click a provider to see and manage its streams.";
  }
}

let logsPollTimer = null;

// MARK: - URL routing
//
// Every view has its own address, so the browser's back/forward buttons work,
// a page can be reloaded where you left it, and a view can be linked to or
// bookmarked. The two views that carry context put it in the query string
// (?provider= on All Streams, ?stream= on Logs) so a deep link lands
// pre-filtered exactly the way the in-app shortcuts do.
//
// Real paths rather than a hash, so the URLs read like pages; both servers
// serve index.html for this fixed list (an unknown path still 404s, so a typo
// is not silently swallowed by the SPA). A "#/logs" hash is still honoured on
// the way in, which keeps deep links working if the panel is ever opened from
// a file:// copy or behind a proxy that cannot rewrite paths.
const VIEW_ROUTES = {
  providers: "/providers",
  grid: "/streams",
  server: "/server",
  monitor: "/monitoring",
  logs: "/logs",
  keys: "/keys",
  settings: "/settings",
  help: "/help",
};
const ROUTE_VIEWS = Object.fromEntries(Object.entries(VIEW_ROUTES).map(([view, path]) => [path, view]));
const DEFAULT_VIEW = "server";

// The address that represents the app's current state, including the filter
// context of whichever view is showing.
function urlForView(view) {
  const path = VIEW_ROUTES[view] || VIEW_ROUTES[DEFAULT_VIEW];
  const params = new URLSearchParams();
  if (view === "grid" && streamsGridProviderId) params.set("provider", streamsGridProviderId);
  if (view === "help" && helpDoc) params.set("doc", helpDoc);
  if (view === "logs") {
    const streamId = pendingLogStreamId !== null
      ? pendingLogStreamId
      : ($("#logStreamFilter")?.value || "");
    if (streamId) params.set("stream", streamId);
  }
  const query = params.toString();
  return path + (query ? `?${query}` : "");
}

// Which view the current address names, plus any filter it carries.
function routeFromLocation() {
  const hash = location.hash.replace(/^#/, "");
  const usingHash = hash.startsWith("/");
  const raw = usingHash ? hash : location.pathname;
  const [rawPath, rawQuery] = raw.split("?");
  const path = rawPath.replace(/\/+$/, "") || "/";
  const params = new URLSearchParams(usingHash ? (rawQuery || "") : location.search);
  return {
    view: ROUTE_VIEWS[path] || DEFAULT_VIEW,
    provider: params.get("provider") || "",
    stream: params.get("stream") || "",
    doc: params.get("doc") || "",
  };
}

// Point the address bar at `view` without navigating. Replace rather than push
// when the entry is only being corrected (boot, or a filter change inside the
// view already showing), so the back button does not collect duplicates.
function syncUrl(view, replace) {
  const url = urlForView(view);
  const current = location.pathname + location.search;
  if (url === current) return;
  if (replace) history.replaceState({ view }, "", url);
  else history.pushState({ view }, "", url);
}

// Adopt whatever view the address names — used at boot and on back/forward.
function applyRoute() {
  const route = routeFromLocation();
  if (route.view === "grid") streamsGridProviderId = route.provider;
  if (route.view === "logs" && route.stream) pendingLogStreamId = route.stream;
  if (route.view === "help") helpDoc = HELP_DOCS[route.doc] ? route.doc : "";
  // "replace", not "none": adopting the route should also canonicalise the
  // address, so "/" and the "#/logs" hash form land on the same URL every other
  // navigation produces — without pushing a duplicate history entry.
  switchView(route.view, { history: "replace" });
}

window.addEventListener("popstate", applyRoute);

// `history` is "push" (a normal navigation), "replace" (correcting the current
// entry), or "none" (the address already says this — we are following it).
function switchView(view, { history: historyMode = "push" } = {}) {
  // Before the view transition, not inside it: startViewTransition defers the
  // callback, so anything that read currentView straight after a switchView()
  // call got the previous view.
  currentView = view;
  if (historyMode !== "none") syncUrl(view, historyMode === "replace");
  const apply = () => {
    document.querySelectorAll(".nav-btn").forEach((button) => button.classList.toggle("active", button.dataset.view === view));
    $("#providersView").classList.toggle("hidden", view !== "providers");
    $("#streamsGridView").classList.toggle("hidden", view !== "grid");
    $("#serverView").classList.toggle("hidden", view !== "server");
    $("#monitorView").classList.toggle("hidden", view !== "monitor");
    $("#logsView").classList.toggle("hidden", view !== "logs");
    $("#keysView").classList.toggle("hidden", view !== "keys");
    $("#settingsView").classList.toggle("hidden", view !== "settings");
    $("#helpView").classList.toggle("hidden", view !== "help");
    renderViewHeader();
    if (view === "grid") renderStreamsGrid();
    if (view === "server" || view === "monitor") repaintMonitorIfActive();
    if (view === "server") startProxiesPoll(); else stopProxiesPoll();
    if (view === "settings") loadSettingsView();
    if (view === "help") renderHelpDoc();
    // Logs auto-refresh only while the tab is actually open, same reasoning
    // as the existing "no overhead when closed" comment on loadLogs itself.
    stopRefreshPoll(logsPollTimer);
    logsPollTimer = null;
    if (view === "logs") {
      loadLogs();
      if (!logsPaused) logsPollTimer = startRefreshPoll(loadLogs, "logsRefreshMs");
    }
  };
  // A transition can be refused or aborted — a page opened in a background
  // tab, a second switch arriving mid-transition. The view must still change,
  // so apply it directly when the transition never ran its callback.
  if (document.startViewTransition && !document.hidden) {
    let applied = false;
    const transition = document.startViewTransition(() => { applied = true; apply(); });
    transition.ready.catch(() => {});
    transition.updateCallbackDone.catch(() => { if (!applied) apply(); });
    transition.finished.catch(() => {});
  } else {
    apply();
  }
}

let providerSearchQuery = "";

// The Providers tab is a picker, nothing else — it only ever shows provider
// cards. Streams (for all providers or filtered to one) live entirely in the
// All Streams tab; clicking a card here just jumps there pre-filtered.
function renderProviders() {
  const container = $("#providerChips");
  container.innerHTML = "";
  const query = providerSearchQuery.trim().toLowerCase();
  const providers = query ? state.providers.filter((p) => p.name.toLowerCase().includes(query)) : state.providers;
  if (!state.providers.length) {
    container.className = "provider-grid empty-state";
    container.textContent = "No providers yet — create one to get started.";
    return;
  }
  if (!providers.length) {
    container.className = "provider-grid empty-state";
    container.textContent = "No providers match your search.";
    return;
  }
  container.className = "provider-grid";
  for (const provider of providers) {
    const runningCount = provider.streams.filter((s) => s.running).length;
    const card = document.createElement("div");
    card.className = "provider-grid-card";
    card.innerHTML = `
      <div class="provider-card-corner">
        <button type="button" class="icon-btn ghost" data-action="playlist" title="Export an M3U playlist of this provider's streams"><span data-icon="logs"></span></button>
        <button type="button" class="icon-btn ghost" data-action="export" title="Export this provider (settings, accounts, streams, and its script file) as one file"><span data-icon="download"></span></button>
        <button type="button" class="icon-btn ghost" data-action="settings" title="Provider settings"><span data-icon="settings"></span></button>
        <button type="button" class="icon-btn ghost" data-action="delete" title="Delete this provider"><span data-icon="trash"></span></button>
      </div>
      <span class="provider-logo-lg">${provider.logo ? `<img src="${escapeAttr(provider.logo)}" alt="">` : escapeHtml(provider.name.slice(0, 1).toUpperCase())}</span>
      <div class="provider-card-name">${escapeHtml(provider.name)}</div>
      <div class="provider-card-meta">${provider.streams.length} stream${provider.streams.length === 1 ? "" : "s"}${runningCount ? ` · ${runningCount} running` : ""}</div>
    `;
    card.addEventListener("click", () => {
      selectedProviderId = provider.id;
      streamsGridProviderId = provider.id;
      switchView("grid");
    });
    card.querySelector('[data-action="settings"]').addEventListener("click", (event) => {
      event.stopPropagation();
      selectedProviderId = provider.id;
      openProviderSettingsDialog();
    });
    card.querySelector('[data-action="delete"]').addEventListener("click", async (event) => {
      event.stopPropagation();
      selectedProviderId = provider.id;
      await deleteSelectedProvider();
    });
    card.querySelector('[data-action="export"]').addEventListener("click", (event) => {
      event.stopPropagation();
      exportProvider(provider.id, provider.name);
    });
    card.querySelector('[data-action="playlist"]').addEventListener("click", (event) => {
      event.stopPropagation();
      exportProviderPlaylist(provider.id, provider.name);
    });
    applyIcons(card);
    container.appendChild(card);
  }
}

// MARK: - Provider export / import
//
// Export downloads straight from GET /api/providers/:id/export (the browser
// handles the Content-Disposition attachment on its own — no client-side
// Blob/anchor dance needed, just navigating there). Import reads the picked
// file client-side and POSTs its raw contents, since the endpoint expects
// exactly what export produced.

function exportProvider(providerId, providerName) {
  const link = document.createElement("a");
  link.href = `/api/providers/${providerId}/export`;
  link.download = `${providerName}.restreamair-provider.json`;
  document.body.appendChild(link);
  link.click();
  link.remove();
}

// Saved decryption keys of the provider the grid is filtered to (or all), as
// KID:KEY text. Admin only on the server side.
function exportSavedKeys() {
  const url = new URL("/api/keys/export", location.origin);
  url.searchParams.set("format", "txt");
  const provider = streamsGridProviderId && state.providers.find((p) => p.id === streamsGridProviderId);
  if (provider) url.searchParams.set("provider", provider.id);
  const link = document.createElement("a");
  link.href = url.href;
  link.download = provider ? `${provider.name}-keys.txt` : "restreamair-keys.txt";
  document.body.appendChild(link);
  link.click();
  link.remove();
}

function exportProviderPlaylist(providerId, providerName) {
  const link = document.createElement("a");
  const url = new URL(`/api/providers/${providerId}/playlist.m3u8`, location.origin);
  const key = selectedPlaybackKey();
  if (key) url.searchParams.set("key", key.key);
  link.href = url.href;
  link.download = `${providerName}.m3u8`;
  document.body.appendChild(link);
  link.click();
  link.remove();
}

async function importProviderFromFile(file) {
  const text = await file.text();
  try {
    state = await request("/api/providers/import", { method: "POST", body: text });
  } catch (error) {
    alert(`Couldn't import provider: ${error.message || error}`);
    return;
  }
  render();
}

// MARK: - All streams grid

let streamsGridProviderId = "";
let streamsGridTypeFilter = "";
let streamsGridSearchQuery = "";
let streamsGridRunningOnly = false;
let streamsGridOrderKey = "";
// Ticked cards. Bulk actions apply to these when any are ticked, otherwise to
// everything the filters show. Ids of streams that no longer exist are pruned
// on every render.
const streamsGridSelected = new Set();
let streamsGridPage = 0;
// 0 means "All".
let streamsGridPageSize = (() => {
  try {
    const stored = localStorage.getItem("restreamair-grid-page-size");
    return stored !== null && Number.isFinite(Number(stored)) ? Number(stored) : 100;
  } catch { return 100; }
})();

// Update just the live/changing parts of an already-rendered stream card, so
// the auto-refresh doesn't rebuild (and visually jump) the whole grid.
function updateStreamCardDynamic(card, stream) {
  if (!card) return;
  const badge = card.querySelector(".badge");
  if (badge) {
    badge.textContent = streamStatusLabel(stream);
    badge.classList.toggle("running", Boolean(stream.running));
    badge.classList.toggle("restarting", stream.status === "restarting" || isStreamStarting(stream));
  }
  const stats = card.querySelectorAll(".stream-stats span");
  if (stats.length >= 3) {
    stats[0].textContent = `${stream.activeClients ?? 0} active`;
    stats[1].textContent = `↓ ${formatBytesPerSecond((stream.inputBandwidth || {}).bytesPerSecond)}`;
    stats[2].textContent = `↑ ${formatBytesPerSecond((stream.bandwidth || {}).bytesPerSecond)}`;
  }
  applyRealtimeBadge(card.querySelector(".stream-realtime"), stream);
  applyStreamError(card.querySelector(".stream-error"), stream);
  const selected = streamsGridSelected.has(stream.id);
  card.classList.toggle("selected", selected);
  const box = card.querySelector(".stream-select input");
  if (box) box.checked = selected;
  const toggle = card.querySelector('[data-action="toggle"]');
  if (toggle) {
    applyRunToggle(toggle, stream);
  }
}

// Look a stream up in the current state by id. Click handlers must resolve the
// stream at click time rather than closing over the object they were rendered
// with — see the toggle handler in renderStreamsGrid.
// How fast segments arrive compared with how fast they play, for the slowest
// rendition over the last 30 seconds. Below 1× a viewer runs out of buffer.
// Absent when nothing was fetched recently (nobody watching).
function applyRealtimeBadge(el, stream) {
  if (!el) return;
  const value = stream.realtime;
  const known = typeof value === "number" && Number.isFinite(value);
  el.classList.toggle("hidden", !known);
  if (!known) return;
  // The internal engine reports media published per second, which sits at
  // ~1.0 when a live source is on time, so only a real deficit (the same
  // 0.95 its fallingBehind warning uses) is flagged. Pass-through reports
  // download speed, where 1.0 has no slack left.
  const engine = stream.realtimeSource === "engine";
  el.textContent = `${value >= 10 ? value.toFixed(0) : (engine ? value.toFixed(2) : value.toFixed(1))}× realtime`;
  el.title = engine
    ? "Media the engine publishes per second, slowest rendition, smoothed. About 1.00× means it keeps up with the live source; below 0.95× viewers will stall."
    : "Media seconds delivered per second of downloading, slowest rendition, last 30 s. Below 1× viewers will buffer.";
  el.classList.toggle("slow", engine ? value < 0.95 : value < 1);
  el.classList.toggle("tight", !engine && value >= 1 && value < 1.3);
}

// Why the last start of a stopped stream failed — the only place a start
// nobody clicked (auto-start, a restart timer) can report it.
function applyStreamError(el, stream) {
  if (!el) return;
  const message = !stream.running && stream.lastError ? String(stream.lastError) : "";
  el.classList.toggle("hidden", !message);
  el.textContent = message ? `Last start failed: ${message}` : "";
  el.title = message;
}

function findStreamById(id) {
  for (const provider of state.providers) {
    const found = provider.streams.find((s) => s.id === id);
    if (found) return found;
  }
  return null;
}

// The currently-visible stream rows after all filters (provider, type, search,
// running-only). Shared by the grid render and the bulk actions so "Start all"
// etc. act on exactly what's on screen.
function filteredStreamRows() {
  const query = streamsGridSearchQuery.trim().toLowerCase();
  return state.providers.flatMap((provider) => provider.streams.map((stream) => ({ provider, stream })))
    .filter(({ provider, stream }) => {
      if (streamsGridProviderId && provider.id !== streamsGridProviderId) return false;
      // "manual" means a hand-created stream — sourceType is only ever set by a
      // channels/events import, so an empty sourceType is exactly that.
      if (streamsGridTypeFilter && (stream.sourceType || "manual") !== streamsGridTypeFilter) return false;
      if (streamsGridRunningOnly && !stream.running) return false;
      if (query && !stream.name.toLowerCase().includes(query) && !stream.url.toLowerCase().includes(query)) return false;
      return true;
    })
    // Running channels first, so they don't have to be hunted for among the
    // stopped ones. The sort is stable: within each group the provider's own
    // order is kept.
    .sort((a, b) => Boolean(b.stream.running) - Boolean(a.stream.running));
}

// Enable/disable the bulk buttons to match what the filtered set can do, and
// reflect the running-only toggle's state.
// What the bulk buttons act on: the ticked cards that the filters still show,
// or — with nothing ticked — everything the filters show.
function bulkTargetRows() {
  const rows = filteredStreamRows();
  if (!streamsGridSelected.size) return rows;
  return rows.filter(({ stream }) => streamsGridSelected.has(stream.id));
}

function updateBulkActionBar(rows) {
  const selecting = streamsGridSelected.size > 0;
  const targets = selecting ? rows.filter(({ stream }) => streamsGridSelected.has(stream.id)) : rows;
  const anyStopped = targets.some(({ stream }) => !stream.running);
  const anyRunning = targets.some(({ stream }) => stream.running);
  const label = (button, verb) => {
    if (!button) return;
    button.innerHTML = `<span data-icon="${button.dataset.iconName}"></span>${verb} ${selecting ? `selected (${targets.length})` : "all"}`;
    applyIcons(button);
  };
  const startAll = $("#gridStartAllBtn");
  const stopAll = $("#gridStopAllBtn");
  const deleteAll = $("#gridDeleteAllBtn");
  const runningOnly = $("#gridRunningOnlyBtn");
  label(startAll, "Start");
  label(stopAll, "Stop");
  label(deleteAll, "Delete");
  if (startAll) startAll.disabled = !anyStopped;
  if (stopAll) stopAll.disabled = !anyRunning;
  if (deleteAll) deleteAll.disabled = targets.length === 0;
  if (runningOnly) runningOnly.classList.toggle("active", streamsGridRunningOnly);
  $("#gridClearSelectionBtn")?.classList.toggle("hidden", !selecting);
}

// Stop and delete go to the server as one batch (one state.json write). An
// older server without /api/streams/bulk answers 404, and then this falls back
// to one request per stream — the panel front-end updates itself from GitHub,
// so it can be newer than the binary serving it.
async function bulkStreamRequest(kind, rows) {
  const ids = rows
    .filter(({ stream }) => kind === "delete" || stream.running)
    .map(({ stream }) => stream.id);
  if (!ids.length) return null;
  try {
    return await request("/api/streams/bulk", { method: "POST", body: JSON.stringify({ action: kind, ids }) });
  } catch (error) {
    // 501 is what an older server says for an /api route it doesn't know.
    if (error.status !== 404 && error.status !== 405 && error.status !== 501) throw error;
    return undefined;
  }
}

// Run one action over the targeted streams, then re-render once. Per-stream
// calls go sequentially so the shared state.json write path isn't racing itself.
async function bulkStreamAction(kind) {
  const rows = bulkTargetRows();
  if (kind === "delete") {
    if (!rows.length) return;
    if (!confirm(`Delete ${rows.length} stream${rows.length === 1 ? "" : "s"}? This stops them and removes their configuration. This cannot be undone.`)) return;
  }
  stateMutationEpoch++;
  if (kind !== "start") {
    try {
      const fresh = await bulkStreamRequest(kind, rows);
      if (fresh !== undefined) {
        if (fresh) state = fresh;
        stateMutationEpoch++;
        if (kind === "delete") {
          for (const { stream } of rows) streamsGridSelected.delete(stream.id);
          selectedStreamId = null; lastEditorStreamId = null;
        }
        render();
        return;
      }
    } catch (error) {
      stateMutationEpoch++;
      $("#streamsGridImportStatus").textContent = `${kind} failed: ${error.message || error}`;
      setGridImportHidden(false);
      return;
    }
  }
  let count = 0;
  // Starting many DASH engines simultaneously creates every director, poller,
  // writer and download pool in one spike. Serialize bulk operations; the UI
  // already promised this behavior and it keeps the panel event loop responsive.
  for (const { stream } of rows) {
    let path = null;
    let method = "POST";
    if (kind === "start" && !stream.running) path = `/api/streams/${stream.id}/start`;
    else if (kind === "stop" && stream.running) path = `/api/streams/${stream.id}/stop`;
    else if (kind === "delete") { path = `/api/streams/${stream.id}`; method = "DELETE"; }
    if (!path) continue;
    try {
      await request(path, { method, body: method === "POST" ? "{}" : undefined });
      count++;
    } catch (error) {
      $("#streamsGridImportStatus").textContent = `${kind} failed on "${stream.name}": ${error.message || error}`;
      setGridImportHidden(false);
    }
  }
  if (count > 0) state = await request("/api/state");
  stateMutationEpoch++;

  if (kind === "delete") {
    for (const { stream } of rows) streamsGridSelected.delete(stream.id);
    selectedStreamId = null; lastEditorStreamId = null;
  }
  render();
}

// Page controls plus the "select this page" box, which reflects whether every
// card on the current page is ticked.
function renderStreamsGridPager(pageCount, pageRows) {
  const pager = $("#streamsGridPager");
  if (pager) {
    pager.classList.toggle("hidden", pageCount <= 1);
    $("#streamsGridPageLabel").textContent = `Page ${streamsGridPage + 1} of ${pageCount}`;
    $("#streamsGridPrevBtn").disabled = streamsGridPage <= 0;
    $("#streamsGridNextBtn").disabled = streamsGridPage >= pageCount - 1;
  }
  const sizeSelect = $("#streamsGridPageSize");
  if (sizeSelect) sizeSelect.value = String(streamsGridPageSize);
  const pageBox = $("#gridSelectPageBox");
  if (pageBox) {
    const ticked = pageRows.filter(({ stream }) => streamsGridSelected.has(stream.id)).length;
    pageBox.checked = pageRows.length > 0 && ticked === pageRows.length;
    pageBox.indeterminate = ticked > 0 && ticked < pageRows.length;
    pageBox.disabled = pageRows.length === 0;
  }
}

// The cards on screen right now, in order.
function streamsGridPageRows() {
  const ids = new Set([...$("#streamsGrid").querySelectorAll(".stream-grid-card")].map((card) => card.dataset.streamId));
  return filteredStreamRows().filter(({ stream }) => ids.has(stream.id));
}

// After a tick changes: refresh the bar, the count and the page box without
// rebuilding the cards.
function renderStreamsGridSelectionChrome() {
  const filteredRows = filteredStreamRows();
  updateBulkActionBar(filteredRows);
  const total = state.providers.reduce((sum, provider) => sum + provider.streams.length, 0);
  $("#streamsGridCount").textContent = total
    ? `${filteredRows.length} of ${total} stream${total === 1 ? "" : "s"}${streamsGridSelected.size ? ` · ${streamsGridSelected.size} selected` : ""}`
    : "";
  const pageCount = streamsGridPageSize > 0 ? Math.max(1, Math.ceil(filteredRows.length / streamsGridPageSize)) : 1;
  renderStreamsGridPager(pageCount, streamsGridPageRows());
  for (const card of $("#streamsGrid").querySelectorAll(".stream-grid-card")) {
    const selected = streamsGridSelected.has(card.dataset.streamId);
    card.classList.toggle("selected", selected);
    const box = card.querySelector(".stream-select input");
    if (box) box.checked = selected;
  }
}

function renderStreamsGrid() {
  const container = $("#streamsGrid");
  const providerFilter = $("#streamsGridProviderFilter");
  const currentFilterValue = streamsGridProviderId;
  providerFilter.innerHTML = `<option value="">All providers</option>${state.providers.map((p) => `<option value="${escapeAttr(p.id)}" ${p.id === currentFilterValue ? "selected" : ""}>${escapeHtml(p.name)}</option>`).join("")}`;
  // Adding a stream needs a provider to attach it to — only disabled when
  // there are none at all (create one from the Providers tab first).
  $("#gridNewStreamBtn").disabled = !state.providers.length;
  // Import needs a specific script provider, not "whichever's first". The
  // buttons live in the bulk bar next to Start all so they're always visible
  // (discoverable), but only enable once the grid is filtered down to a single
  // provider that actually has a script configured — the tooltip says so.
  const filteredProvider = state.providers.find((p) => p.id === streamsGridProviderId);
  const showImport = Boolean(filteredProvider?.scriptPath);
  $("#gridImportChannelsBtn").disabled = !showImport;
  $("#gridImportEventsBtn").disabled = !showImport;
  // Unlike import, settings make sense for any filtered provider — script
  // or not.
  $("#gridProviderSettingsBtn").classList.toggle("hidden", !filteredProvider);

  const allRows = state.providers.flatMap((provider) => provider.streams.map((stream) => ({ provider, stream })));
  const filteredRows = filteredStreamRows();
  // Only what the filters show can be ticked: a stream hidden by a filter (or
  // deleted) drops out of the selection, so the count and the bulk buttons
  // always describe the same set.
  const visibleIds = new Set(filteredRows.map(({ stream }) => stream.id));
  for (const id of [...streamsGridSelected]) if (!visibleIds.has(id)) streamsGridSelected.delete(id);

  // Bulk actions and the running-only toggle operate on this same filtered set
  // (all pages of it, or the ticked part of it).
  updateBulkActionBar(filteredRows);

  const pageSize = streamsGridPageSize > 0 ? streamsGridPageSize : filteredRows.length || 1;
  const pageCount = Math.max(1, Math.ceil(filteredRows.length / pageSize));
  streamsGridPage = Math.min(Math.max(0, streamsGridPage), pageCount - 1);
  const rows = filteredRows.slice(streamsGridPage * pageSize, (streamsGridPage + 1) * pageSize);
  renderStreamsGridPager(pageCount, rows);

  $("#streamsGridCount").textContent = allRows.length
    ? `${filteredRows.length} of ${allRows.length} stream${allRows.length === 1 ? "" : "s"}${streamsGridSelected.size ? ` · ${streamsGridSelected.size} selected` : ""}`
    : "";
  if (!allRows.length) {
    container.className = "stream-grid empty-state";
    container.textContent = "No streams yet — create a provider and add one.";
    streamsGridOrderKey = "";
    return;
  }
  if (!rows.length) {
    container.className = "stream-grid empty-state";
    container.textContent = "No streams match your filters.";
    streamsGridOrderKey = "";
    return;
  }
  container.className = "stream-grid";
  // Fast path: when the same streams are shown in the same order (the common
  // case on the 4s auto-refresh), update just the live bits in place instead of
  // rebuilding every card. Rebuilding reloaded each logo <img> and reflowed the
  // grid, so cards visibly flashed and jumped every few seconds.
  // Key on the static card content (not status/bandwidth — those are the live
  // bits the fast path updates), so editing a name/logo/url still rebuilds.
  const orderKey = rows.map(({ provider, stream }) => [stream.id, stream.name, stream.logo, stream.kind, stream.url, provider.name, stream.sourceType].join("|")).join(",");
  if (orderKey === streamsGridOrderKey && container.children.length === rows.length && !container.classList.contains("empty-state")) {
    rows.forEach(({ stream }, index) => updateStreamCardDynamic(container.children[index], stream));
    return;
  }
  streamsGridOrderKey = orderKey;
  container.innerHTML = "";
  for (const { provider, stream } of rows) {
    const bandwidth = stream.bandwidth || {};
    const inputBandwidth = stream.inputBandwidth || {};
    const card = document.createElement("div");
    card.className = "stream-grid-card";
    card.dataset.streamId = stream.id;
    card.classList.toggle("selected", streamsGridSelected.has(stream.id));
    const eventWindow = stream.sourceType === "event" && stream.scriptStart
      ? `${new Date(stream.scriptStart * 1000).toLocaleString()}${stream.scriptEnd ? ` – ${new Date(stream.scriptEnd * 1000).toLocaleTimeString()}` : ""}`
      : "";
    card.innerHTML = `
      <label class="stream-select" title="Select for bulk actions"><input type="checkbox" ${streamsGridSelected.has(stream.id) ? "checked" : ""}></label>
      <div class="provider-tag">${escapeHtml(provider.name)}${stream.sourceType ? ` · <span class="source-type-tag">${stream.sourceType}</span>` : ""}</div>
      <div class="stream-logo-hero">
        <span class="provider-logo">${stream.logo ? `<img src="${escapeAttr(stream.logo)}" alt="">` : escapeHtml(stream.name.slice(0, 1).toUpperCase())}</span>
      </div>
      <div class="stream-title">
        <span class="stream-title-name">
          <strong>${escapeHtml(stream.name)}</strong>
        </span>
        <span class="badge ${stream.running ? "running" : stream.status === "restarting" || isStreamStarting(stream) ? "restarting" : ""}">${escapeHtml(streamStatusLabel(stream))}</span>
      </div>
      <div class="stream-url">${escapeHtml(stream.kind.toUpperCase())} · ${escapeHtml(stream.url)}</div>
      ${eventWindow ? `<div class="stream-url">${escapeHtml(eventWindow)}${stream.autostart ? " · autostart" : ""}</div>` : ""}
      <div class="stream-stats">
        <span>${stream.activeClients ?? 0} active</span>
        <span title="Downloaded from the origin">↓ ${formatBytesPerSecond(inputBandwidth.bytesPerSecond)}</span>
        <span title="Served to viewers">↑ ${formatBytesPerSecond(bandwidth.bytesPerSecond)}</span>
        <span class="stream-realtime hidden" title="Media seconds delivered per second of downloading, slowest rendition, last 30 s. Below 1× viewers will buffer."></span>
      </div>
      <div class="stream-error hidden"></div>
      <div class="actions">
        <button type="button" class="ghost mini-icon-btn" data-action="copyurl" title="Copy the HLS (m3u8) output URL"><span data-icon="copy"></span></button>
        <button type="button" class="ghost mini-icon-btn" data-action="bigplayer" title="Open big player"><span data-icon="expand"></span></button>
        <button type="button" class="ghost mini-icon-btn" data-action="play" title="Play in Picture-in-Picture"><span data-icon="pip"></span></button>
        <button type="button" class="ghost mini-icon-btn" data-action="traffic" title="Live traffic for this channel: proxies, connections and requests"><span data-icon="eye"></span></button>
        <button type="button" class="ghost mini-icon-btn" data-action="logs" title="View logs for this stream"><span data-icon="logs"></span></button>
        <button type="button" class="${stream.running ? "danger" : "success"}" data-action="toggle" ${isStreamStarting(stream) ? "disabled" : ""}><span data-icon="${isStreamStarting(stream) ? "play" : stream.running ? "stop" : "play"}"></span>${isStreamStarting(stream) ? "Starting…" : stream.running ? "Stop" : "Start"}</button>
        <button type="button" class="icon-btn ghost" data-action="delete" title="Delete stream"><span data-icon="trash"></span></button>
      </div>
    `;
    card.addEventListener("click", () => {
      selectedProviderId = provider.id;
      selectedStreamId = stream.id;
      renderEditor();
      openStreamEditorDialog();
    });
    const selectBox = card.querySelector(".stream-select");
    selectBox.addEventListener("click", (event) => event.stopPropagation());
    selectBox.querySelector("input").addEventListener("change", (event) => {
      if (event.currentTarget.checked) streamsGridSelected.add(stream.id);
      else streamsGridSelected.delete(stream.id);
      card.classList.toggle("selected", event.currentTarget.checked);
      renderStreamsGridSelectionChrome();
    });
    card.querySelector('[data-action="copyurl"]').addEventListener("click", async (event) => {
      event.stopPropagation();
      await copyStreamOutputUrl(stream, event.currentTarget);
    });
    card.querySelector('[data-action="bigplayer"]').addEventListener("click", (event) => {
      event.stopPropagation();
      openBigPlayer(provider, stream);
    });
    card.querySelector('[data-action="play"]').addEventListener("click", async (event) => {
      event.stopPropagation();
      await playInPictureInPicture(findStreamById(stream.id) || stream);
    });
    card.querySelector('[data-action="logs"]').addEventListener("click", (event) => {
      event.stopPropagation();
      openStreamLogs(stream.id);
    });
    card.querySelector('[data-action="traffic"]').addEventListener("click", (event) => {
      event.stopPropagation();
      openTrafficDialog(stream.id);
    });
    card.querySelector('[data-action="toggle"]').addEventListener("click", async (event) => {
      event.stopPropagation();
      // Re-read the stream from the live state instead of the object this card
      // was built from. The fast-path refresh above (updateStreamCardDynamic)
      // relabels an existing card without rebuilding it — orderKey deliberately
      // ignores `running` so the grid does not churn — so the captured object
      // goes stale the moment the stream starts or stops. Acting on it sent the
      // opposite request to what the button said: press Stop, then press the
      // button again (now reading "Start") and it POSTed /stop a second time.
      const live = findStreamById(stream.id) || stream;
      await toggleStreamRun(live.id, live.running);
    });
    card.querySelector('[data-action="delete"]').addEventListener("click", async (event) => {
      event.stopPropagation();
      const live = findStreamById(stream.id) || stream;
      await deleteStreamId(live.id, live.name);
    });
    applyRealtimeBadge(card.querySelector(".stream-realtime"), stream);
    applyStreamError(card.querySelector(".stream-error"), stream);
    applyIcons(card);
    container.appendChild(card);
  }
}


function rememberPlaybackKey(id) {
  selectedPlaybackKeyId = id || "";
  try { localStorage.setItem("restreamair-playback-key-id", selectedPlaybackKeyId); } catch {}
}

function selectedPlaybackKey() {
  if (selectedPlaybackKeyId === undefined) {
    try { selectedPlaybackKeyId = localStorage.getItem("restreamair-playback-key-id") || ""; }
    catch { selectedPlaybackKeyId = ""; }
  }
  // An expired key can't play anything, so it is never chosen for the panel's
  // own players — not even when it was selected before it expired.
  const keys = (state.apiKeys || []).filter((entry) => entry.key && !entry.expired);
  const key = keys.find((entry) => entry.id === selectedPlaybackKeyId) || keys[keys.length - 1] || null;
  if ((key?.id || "") !== selectedPlaybackKeyId) rememberPlaybackKey(key?.id);
  return key;
}

// Panel credentials and playback keys are separate. Use the selected account
// only on this server's playback routes, including copied and native-HLS URLs.
function playbackUrl(value) {
  if (!value) return "";
  const url = new URL(value, location.origin);
  const origin = new URL(location.origin);
  if (!/^https?:$/.test(url.protocol) || url.host !== origin.host || !/^\/(play|restream|proxy|direct|download|source)\//.test(url.pathname)) return value;
  url.protocol = origin.protocol;
  const key = selectedPlaybackKey();
  if (key) url.searchParams.set("key", key.key);
  else url.searchParams.delete("key");
  return url.href;
}

function streamPlaybackUrl(stream) {
  return stream ? playbackUrl(stream.playUrl || `/play/${encodeURIComponent(stream.id)}/index.m3u8`) : "";
}

function xtreamPlaylistUrl(key) {
  const url = new URL("/get.php", location.origin);
  url.search = new URLSearchParams({ username: key.label, password: key.key, type: "m3u_plus", output: "m3u8" }).toString();
  return url.href;
}

function renderPlaybackUser() {
  const select = $("#playbackUserSelect");
  const key = selectedPlaybackKey();
  select.innerHTML = key ? (state.apiKeys || []).map((entry) =>
    `<option value="${escapeAttr(entry.id)}">${escapeHtml(entry.label)}</option>`).join("")
    : '<option value="">Open playback — no API key</option>';
  select.value = key?.id || "";
  select.disabled = !key;
  const exportUrl = new URL("/api/playlist.m3u8", location.origin);
  if (key) exportUrl.searchParams.set("key", key.key);
  $("#exportAllPlaylistBtn").href = exportUrl.href;
}

function reloadPlaybackForUser() {
  if (!$("#playerPanel").classList.contains("hidden") && $("#streamEditorDialog").open) loadPlayer();
  const pipStream = pipStreamId && findStreamById(pipStreamId);
  if (pipStream) {
    const url = streamPlaybackUrl(pipStream);
    if (pipHls) pipHls.loadSource(url);
    else { $("#pipVideo").src = url; $("#pipVideo").play().catch(() => {}); }
  }
}

function selectPlaybackUser(id) {
  rememberPlaybackKey(id);
  render();
  reloadPlaybackForUser();
}

// Key mutations return {keys: [...]}, not the full /api/state document.
function applyKeyList(result, preferNew = false) {
  const oldIds = new Set((state.apiKeys || []).map((key) => key.id));
  const previous = selectedPlaybackKey()?.key;
  stateMutationEpoch++;
  state.apiKeys = result.keys || [];
  const added = preferNew && state.apiKeys.find((key) => !oldIds.has(key.id));
  if (added) rememberPlaybackKey(added.id);
  const changed = previous !== selectedPlaybackKey()?.key;
  render();
  if (changed) reloadPlaybackForUser();
}

// Copy the stream's HLS (m3u8) output URL — the panel always serves playback
// as `/play/<id>/index.m3u8`, so this is the one URL to hand a player. Falls
// back to building it from the current origin if the server hasn't populated
// playUrl yet (e.g. the stream has never been started).
async function copyStreamOutputUrl(stream, button) {
  const url = streamPlaybackUrl(stream);
  if (await copyToClipboard(url)) {
    if (button) flashButtonCopied(button);
  } else {
    window.prompt("Copy the output URL:", url);
  }
}

// Copy text to the clipboard, working on plain-HTTP origins too. The modern
// navigator.clipboard API only exists in a "secure context" (https or
// localhost) — the panel is almost always reached over http://<lan-ip>:port,
// where it's undefined and every copy fell through to a manual prompt() popup.
// Fall back to a hidden <textarea> + execCommand("copy"), which works on http.
async function copyToClipboard(text) {
  try {
    if (window.isSecureContext && navigator.clipboard) {
      await navigator.clipboard.writeText(text);
      return true;
    }
  } catch (_) { /* fall through to the legacy path */ }
  try {
    const area = document.createElement("textarea");
    area.value = text;
    area.setAttribute("readonly", "");
    area.style.position = "fixed";
    area.style.top = "-1000px";
    area.style.opacity = "0";
    document.body.appendChild(area);
    area.focus();
    area.select();
    area.setSelectionRange(0, text.length);
    const ok = document.execCommand("copy");
    document.body.removeChild(area);
    return ok;
  } catch (_) {
    return false;
  }
}

// Briefly swap an icon button to a check mark so a copy registers visually.
function flashButtonCopied(button) {
  const original = button.innerHTML;
  button.innerHTML = '<span data-icon="check"></span>';
  applyIcons(button);
  button.classList.add("copied");
  setTimeout(() => {
    button.innerHTML = original;
    applyIcons(button);
    button.classList.remove("copied");
  }, 1200);
}

// CDN mirrors: a progressive list rather than a raw textarea — each mirror is
// its own input row you add/remove, so an empty stream shows just an "Add CDN
// mirror" button instead of a big empty box.
function renderCdnMirrors(urls) {
  const list = $("#cdnMirrorList");
  if (!list) return;
  list.innerHTML = "";
  for (const url of urls) addCdnMirrorRow(url);
}

function addCdnMirrorRow(value = "") {
  const list = $("#cdnMirrorList");
  if (!list) return;
  const row = document.createElement("div");
  row.className = "cdn-mirror-row";
  const input = document.createElement("input");
  input.type = "url";
  input.className = "cdn-mirror-input";
  input.placeholder = "https://cdn2.example.com/index.mpd";
  input.value = value;
  const remove = document.createElement("button");
  remove.type = "button";
  remove.className = "icon-btn ghost";
  remove.title = "Remove this mirror";
  remove.innerHTML = '<span data-icon="trash"></span>';
  remove.addEventListener("click", () => row.remove());
  row.append(input, remove);
  list.appendChild(row);
  applyIcons(row);
  if (!value) input.focus();
}

function collectCdnMirrors() {
  return Array.from(document.querySelectorAll("#cdnMirrorList .cdn-mirror-input"))
    .map((input) => input.value.trim())
    .filter(Boolean);
}

$("#addCdnMirrorBtn")?.addEventListener("click", () => addCdnMirrorRow(""));

// A pasted source URL can carry stray spaces: around it (copy slop), inside
// it (a path or query with a literal space) or a line break from a wrapped
// paste. Trim the ends, drop line breaks, and encode inner spaces so the save
// passes validation and the origin fetch gets a valid URL.
function cleanSourceUrl(value) {
  return String(value || "").trim().replace(/[\r\n\t]+/g, "").replace(/ /g, "%20");
}

function updateKindVisibility() {
  const kind = $("#streamForm").elements.kind.value;
  document.querySelectorAll("[data-kind-group]").forEach((group) => {
    group.classList.toggle("hidden", group.dataset.kindGroup !== kind);
  });
}

// Streams whose Start request is still in flight. /start only answers once
// the manifest script (and any DRM lookup) has finished, which can take many
// seconds; without this the card kept saying "stopped" while logs streamed in.
const startingStreams = new Set();

function isStreamStarting(stream) {
  return Boolean(stream && !stream.running && startingStreams.has(stream.id));
}

function streamStatusLabel(stream) {
  if (isStreamStarting(stream)) return "starting";
  const status = stream.status || "stopped";
  return !stream.running && stream.onDemand && status === "stopped" ? "on demand" : status;
}

function applyRunToggle(button, stream) {
  const starting = isStreamStarting(stream);
  const running = Boolean(stream?.running);
  button.className = running ? "danger" : "success";
  button.innerHTML = `<span data-icon="${running ? "stop" : "play"}"></span>${starting ? "Starting…" : running ? "Stop" : "Start"}`;
  button.disabled = !stream || starting;
  applyIcons(button);
}

function updateRunToggleButton(stream) {
  applyRunToggle($("#toggleRunBtn"), stream);
}

function renderEditor() {
  // Fetches once (memoized) regardless of which entry point opened the
  // editor (New Stream, Open big player, ...) — a narrower trigger missed
  // some paths and left ffmpegStatus stuck at null, which the ffmpeg-gated
  // option-disabling logic below treats as "unavailable" forever.
  fetchFfmpegStatus();
  fetchNM3U8DLREStatus();
  const stream = selectedStream();
  const form = $("#streamForm");
  const disabled = !selectedProvider();
  for (const el of form.elements) el.disabled = disabled;
  $("#deleteStreamBtn").disabled = !stream;
  updateRunToggleButton(stream);

  if (!stream) {
    lastEditorStreamId = null;
    // If the user is mid-way through filling out a brand-new (unsaved)
    // stream, the periodic background refresh() must not wipe their draft
    // out from under them just because no stream is "selected" yet.
    if (!editingNewStream) {
      form.reset();
      form.elements.playlistSegments.value = 6;
      form.elements.hlsSegmentSeconds.value = 10;
      form.elements.playbackDelaySeconds.value = 0;
      form.elements.keepSegments.value = 60;
      form.elements.downloadAhead.value = 20;
      form.elements.parallelDownloads.value = 6;
      form.elements.prioritizeOldest.checked = false;
      form.elements.pollInterval.value = 0;
      form.elements.reducedManifestPolling.checked = false;
      $("#playLink").value = "";
      setLinkField($("#directLink"), {});
      $("#statusBox").textContent = "Select or create a stream.";
      decryptionKeysManuallyShown = false;
      clearRepresentationPicker();
      updateKindVisibility();
    }
    return;
  }

  editingNewStream = false;

  // Read-only live status can always reflect the latest server state.
  $("#playLink").value = streamPlaybackUrl(stream);
  setLinkField($("#directLink"), stream.directStreamUrls || {});
  $("#statusBox").textContent = JSON.stringify({
    status: stream.status,
    running: stream.running,
    activeClients: stream.activeClients,
    playUrl: stream.playUrl,
    directUrl: stream.directUrl,
    autostart: Boolean(stream.autostart),
    directSource: Boolean(stream.directSource),
    sourceUrl: stream.sourceUrl,
    directStreamUrls: stream.directStreamUrls || {},
    lastError: stream.lastError,
  }, null, 2);

  // Only (re)populate the editable fields + representation picker when the
  // selected stream actually changes. Otherwise the periodic background
  // refresh() (every 4s by default) would wipe out in-progress edits — including
  // freshly detected representations that haven't been saved yet.
  if (stream.id === lastEditorStreamId) {
    renderRepresentationPicker();
    updateKindVisibility();
    updateDecryptionKeysVisibility();
    updatePipelineFieldVisibility();
    return;
  }
  lastEditorStreamId = stream.id;
  decryptionKeysManuallyShown = false;

  form.elements.id.value = stream.id;
  form.elements.name.value = stream.name || "";
  form.elements.kind.value = stream.kind || "mpd";
  form.elements.url.value = stream.url || "";
  // Seed the auto-detect dedupe guard so simply clicking into (and back out
  // of) an unmodified Source URL field doesn't silently re-trigger a probe —
  // that would reset selectedRepIds and replace whatever was picked/saved
  // with just the highest-bandwidth default.
  lastAutoDetectedUrl = stream.url || "";
  form.elements.logo.value = stream.logo || "";
  renderCdnMirrors(stream.cdnUrls || []);
  form.elements.representation.value = stream.representation || "";
  form.elements.period.value = stream.period || "";
  form.elements.proxy.value = stream.proxy || "";
  form.elements.downloader.value = stream.downloader || "";
  form.elements.downloaderParams.value = stream.downloaderParams || "";
  form.elements.playlistSegments.value = stream.playlistSegments || 6;
  form.elements.hlsSegmentSeconds.value = stream.hlsSegmentSeconds || 10;
  form.elements.playbackDelaySeconds.value = stream.playbackDelaySeconds || 0;
  form.elements.keepSegments.value = stream.keepSegments || 60;
  form.elements.downloadAhead.value = stream.downloadAhead ?? 20;
  form.elements.parallelDownloads.value = stream.parallelDownloads ?? 6;
  form.elements.prioritizeOldest.checked = stream.prioritizeOldest ?? false;
  form.elements.pollInterval.value = stream.pollInterval ?? 0;
  form.elements.audioDelayMs.value = stream.audioDelayMs || 0;
  form.elements.tvgId.value = stream.tvgId || "";
  form.elements.forceOffline.checked = Boolean(stream.forceOffline);
  form.elements.reducedManifestPolling.checked = Boolean(stream.reducedManifestPolling);
  form.elements.autostart.checked = Boolean(stream.autostart);
  form.elements.onDemand.checked = Boolean(stream.onDemand);
  form.elements.directSource.checked = Boolean(stream.directSource);
  form.elements.manifestHeaders.value = stream.manifestHeaders || "";
  form.elements.mediaHeaders.value = stream.mediaHeaders || "";
  form.elements.hlsKeyHeaders.value = stream.hlsKeyHeaders || "";
  form.elements.decryptionKeys.value = stream.decryptionKeys || "";
  form.elements.hlsKey.value = stream.hlsKey || "";
  form.elements.hlsIV.value = stream.hlsIV || "";
  form.elements.inputMode.value = stream.inputMode || "internal";
  form.elements.outputMode.value = stream.outputMode || "hls";
  form.elements.outputTarget.value = stream.outputTarget || "";
  form.elements.tsOutputs.value = (stream.tsOutputs || [])
    .map((entry) => typeof entry === "string" ? entry : `${entry.mode || ""} ${entry.target || ""}`.trim())
    .filter(Boolean)
    .join("\n");
  form.elements.copySubtitles.checked = Boolean(stream.copySubtitles);
  form.elements.pipeCommand.value = stream.pipeCommand || "";
  if (form.elements.nm3u8dlreParams) {
    form.elements.nm3u8dlreParams.value = stream.nm3u8dlreParams || "";
  }
  form.elements.sessionManifest.checked = Boolean(stream.sessionManifest);
  // null/absent override means "inherit the provider"; an array (even an empty
  // one) means this stream decides for itself.
  const providerActions = selectedProvider()?.scriptActions || [];
  const override = stream.scriptActionsOverride;
  const hasOverride = Array.isArray(override);
  $("#overrideScriptActions").checked = hasOverride;
  $("#streamScriptActions").classList.toggle("hidden", !hasOverride);
  renderScriptActions($("#streamScriptActions"), hasOverride ? override : providerActions);
  form.elements.scriptOverride.value = stream.scriptOverride || "";
  form.elements.heartbeatSeconds.value = stream.heartbeatSeconds || 0;
  form.elements.scriptParams.value = stream.scriptParams || "";
  // Proxy scope defaults to all-on when unset (older streams).
  form.elements.proxyScript.checked = stream.proxyScript !== false;
  form.elements.proxyManifest.checked = stream.proxyManifest !== false;
  form.elements.proxyMedia.checked = stream.proxyMedia !== false;
  // Auto-reveal the Scripting & DRM section when it holds saved values.
  const isImported = stream.sourceType === "channel" || stream.sourceType === "event";
  $("#scriptingGroup").classList.toggle("hidden", !(stream.useCdm || stream.sessionManifest || (stream.scriptOverride || "").trim() || stream.heartbeatSeconds || (stream.scriptParams || "").trim() || isImported));
  const importedHint = $("#importedScriptHint");
  if (importedHint) importedHint.classList.toggle("hidden", !isImported);
  updatePipelineFieldVisibility();

  selectedRepIds = new Set(stream.representations || []);
  const savedMeta = stream.representationMeta || {};
  const savedOrder = Array.isArray(stream.representationOrder) && stream.representationOrder.length
    ? stream.representationOrder
    : Object.keys(savedMeta);
  probeResult = {
    kind: stream.kind,
    representations: savedOrder.filter((id) => savedMeta[id]).map((id) => ({ id, ...savedMeta[id] })),
    protection: {},
  };
  renderRepresentationPicker();
  updateKindVisibility();
  updateDecryptionKeysVisibility();
  // Re-enumerate the source's current qualities so the picker always shows the
  // full list (with the saved selection checked), even for streams saved
  // before all-quality metadata was persisted, or when the source's available
  // renditions have changed. Non-destructive: on any failure the saved picker
  // stays as-is.
  enlistQualitiesForEditor(stream);
}

// Keep refreshed session fields in the editor so Save cannot restore expired
// URLs/headers. Preserve any fields the user changed while the probe ran.
function applyProbeSession(stream, result) {
  const session = result.session;
  if (!stream || !session) return;
  const form = $("#streamForm");
  if (JSON.stringify(collectCdnMirrors()) === JSON.stringify(stream.cdnUrls || []))
    renderCdnMirrors(session.cdnUrls || []);
  for (const field of ["manifestHeaders", "mediaHeaders", "heartbeatSeconds"]) {
    const input = form.elements[field];
    if (input && session[field] !== undefined && input.value === String(stream[field] ?? ""))
      input.value = session[field];
  }
  Object.assign(stream, session);
  form.elements.url.value = session.url;
  lastAutoDetectedUrl = session.url;
}

// Background re-probe for the editor: merges the freshly-detected full
// representation list with whatever was saved, keeping the saved selection.
async function enlistQualitiesForEditor(stream) {
  const url = (stream.url || "").trim();
  if (!url || !/^https?:\/\//i.test(url)) return;
  const streamId = stream.id;
  try {
    const result = await request("/api/probe", {
      method: "POST",
      body: JSON.stringify({ streamId, providerId: selectedProvider()?.id || "", url, proxy: stream.proxy || selectedProvider()?.proxy || "", headers: providerProbeHeaders(stream.manifestHeaders), forceIpv6: Boolean(selectedProvider()?.forceIpv6), rotateProxies: Boolean(selectedProvider()?.rotateProxies) }),
    });
    // The user may have switched to another stream (or started editing the
    // URL, which triggers its own detect) while the probe was in flight.
    if (lastEditorStreamId !== streamId || detecting || cleanSourceUrl($("#streamForm").elements.url.value) !== url) return;
    applyProbeSession(stream, result);
    const detected = result.representations || [];
    const byId = new Map(detected.map((rep) => [rep.id, rep]));
    // Keep any saved representation the probe didn't return (e.g. a selected
    // rendition the source dropped) so the selection isn't silently lost.
    for (const rep of probeResult?.representations || []) {
      if (!byId.has(rep.id)) byId.set(rep.id, rep);
    }
    probeResult = { ...result, representations: Array.from(byId.values()) };
    renderRepresentationPicker();
    updateDecryptionKeysVisibility();
  } catch (_) {
    // Source unreachable / needs headers not set yet — leave the saved picker.
  }
}

function streamPayload() {
  const form = $("#streamForm");
  const representationMeta = {};
  if (probeResult) {
    // Persist metadata for *every* detected representation, not just the
    // selected ones. Storing only the selected set meant that reopening a
    // saved stream rebuilt the picker from that subset, so the qualities you
    // didn't pick vanished and could never be re-selected without a manual
    // re-detect. Keeping them all lets the picker show the full quality list
    // with the saved selection checked; `representations` (below) still
    // records which ones actually get streamed.
    for (const rep of probeResult.representations || []) {
      representationMeta[rep.id] = {
        type: rep.type, bandwidth: rep.bandwidth ?? null, width: rep.width ?? null,
        height: rep.height ?? null, codecs: rep.codecs ?? null, language: rep.language ?? null,
      };
    }
  }
  return {
    name: form.elements.name.value,
    kind: form.elements.kind.value,
    url: cleanSourceUrl(form.elements.url.value),
    logo: form.elements.logo.value,
    cdnUrls: collectCdnMirrors(),
    representation: form.elements.representation.value,
    representations: Array.from(selectedRepIds),
    representationOrder: (probeResult?.representations || []).map((rep) => rep.id),
    representationMeta,
    period: form.elements.period.value,
    proxy: form.elements.proxy.value,
    downloader: form.elements.downloader.value,
    downloaderParams: form.elements.downloaderParams.value,
    playlistSegments: Number(form.elements.playlistSegments.value),
    hlsSegmentSeconds: Number(form.elements.hlsSegmentSeconds.value) || 10,
    playbackDelaySeconds: Number(form.elements.playbackDelaySeconds.value),
    keepSegments: Number(form.elements.keepSegments.value),
    downloadAhead: Number(form.elements.downloadAhead.value),
    parallelDownloads: Number(form.elements.parallelDownloads.value),
    prioritizeOldest: form.elements.prioritizeOldest.checked,
    pollInterval: Number(form.elements.pollInterval.value),
    audioDelayMs: Number(form.elements.audioDelayMs.value) || 0,
    tvgId: form.elements.tvgId.value.trim(),
    forceOffline: form.elements.forceOffline.checked,
    reducedManifestPolling: form.elements.reducedManifestPolling.checked,
    autostart: form.elements.autostart.checked,
    onDemand: form.elements.onDemand.checked,
    directSource: form.elements.inputMode.value === "hlsBuffered" ? false : form.elements.directSource.checked,
    manifestHeaders: form.elements.manifestHeaders.value,
    mediaHeaders: form.elements.mediaHeaders.value,
    hlsKeyHeaders: form.elements.hlsKeyHeaders.value,
    decryptionKeys: form.elements.decryptionKeys.value,
    hlsKey: form.elements.hlsKey.value,
    hlsIV: form.elements.hlsIV.value,
    inputMode: form.elements.inputMode.value,
    outputMode: form.elements.outputMode.value,
    outputTarget: form.elements.outputTarget.value,
    tsOutputs: form.elements.tsOutputs.value.split(/\r?\n/).map((line) => line.trim()).filter(Boolean).map((line) => {
      const match = line.match(/^(\S+)\s+(.+)$/);
      return match ? { mode: match[1], target: match[2].trim() } : { mode: line, target: "" };
    }).filter((entry) => entry.target),
    copySubtitles: form.elements.copySubtitles.checked,
    pipeCommand: form.elements.pipeCommand.value,
    nm3u8dlreParams: form.elements.nm3u8dlreParams?.value || "",
    sessionManifest: form.elements.sessionManifest.checked,
    scriptOverride: form.elements.scriptOverride.value,
    scriptActionsOverride: $("#overrideScriptActions").checked
      ? readScriptActions($("#streamScriptActions"))
      : null,
    heartbeatSeconds: Number(form.elements.heartbeatSeconds.value) || 0,
    scriptParams: form.elements.scriptParams.value,
    proxyScript: form.elements.proxyScript.checked,
    proxyManifest: form.elements.proxyManifest.checked,
    proxyMedia: form.elements.proxyMedia.checked,
  };
}

let savingStream = false;

async function saveStream(event) {
  event.preventDefault();
  // Each click POSTed a new stream before the first reply came back, so
  // clicking Save two or three times created that many duplicate channels.
  if (savingStream) return;
  const provider = selectedProvider();
  if (!provider) return;
  const submitButton = $("#streamForm").querySelector('button[type="submit"]');
  savingStream = true;
  if (submitButton) submitButton.disabled = true;
  try {
    await saveStreamNow(provider);
  } finally {
    savingStream = false;
    if (submitButton) submitButton.disabled = !selectedProvider();
  }
}

async function saveStreamNow(provider) {
  const id = $("#streamForm").elements.id.value;
  const isNewStream = !id;
  // A rejected save (e.g. the server 400s on an empty/invalid URL) used to
  // fail silently here — the dialog just sat there looking like nothing had
  // happened, with no indication anything went wrong. Surface it instead of
  // swallowing it, and leave the dialog open so the fields can be fixed.
  try {
    if (id) {
      state = await request(`/api/streams/${id}`, { method: "PUT", body: JSON.stringify(streamPayload()) });
    } else {
      state = await request(`/api/providers/${provider.id}/streams`, { method: "POST", body: JSON.stringify(streamPayload()) });
      const updated = selectedProvider();
      selectedStreamId = updated?.streams.at(-1)?.id || null;
    }
  } catch (error) {
    alert(`Couldn't save stream: ${error.message || error}`);
    return;
  }
  render();
  // Creating a brand-new stream closes the dialog once it exists; editing an
  // existing one leaves it open so Start/Stop/Delete stay reachable.
  if (isNewStream) closeStreamEditorDialog();
}

async function toggleStreamRun(id, running) {
  if (!running && startingStreams.has(id)) return; // a Start is already in flight
  if (!running) { startingStreams.add(id); render(); }
  try {
    stateMutationEpoch++;
    state = await request(`/api/streams/${id}/${running ? "stop" : "start"}`, { method: "POST", body: "{}" });
    stateMutationEpoch++;
  } catch (error) {
    alert(`Failed to ${running ? "stop" : "start"} stream: ${error.message || error}`);
  } finally {
    if (!running) startingStreams.delete(id);
    render();
  }
}

async function toggleSelectedRun() {
  const stream = selectedStream();
  if (!stream) return;
  await toggleStreamRun(stream.id, stream.running);
}

async function deleteStreamId(id, name) {
  if (!confirm(`Delete stream "${name}"? This stops it and removes its configuration.`)) return;
  state = await request(`/api/streams/${id}`, { method: "DELETE" });
  if (selectedStreamId === id) selectedStreamId = selectedProvider()?.streams[0]?.id || null;
  lastEditorStreamId = null;
  render();
}

async function deleteSelectedStream() {
  const stream = selectedStream();
  if (!stream) return;
  await deleteStreamId(stream.id, stream.name);
}

function newStream() {
  selectedStreamId = null;
  editingNewStream = true;
  lastAutoDetectedUrl = "";
  $("#streamForm").reset();
  // form.reset() doesn't actually clear this: <input type="hidden"> uses
  // "value mode: default", where the .value IDL property *is* the content
  // attribute rather than a separate dirty/default pair like text inputs
  // have — so once renderEditor() has ever done elements.id.value = stream.id
  // for an existing stream, reset() has nothing to restore to and the field
  // is stuck on that id for the rest of the session. Every later "New
  // Stream" would silently reuse it and PUT-overwrite that old stream
  // instead of POSTing a new one — never appearing as an addition.
  $("#streamForm").elements.id.value = "";
  $("#streamForm").elements.kind.value = "mpd";
  $("#streamForm").elements.playlistSegments.value = 6;
  $("#streamForm").elements.hlsSegmentSeconds.value = 10;
  $("#streamForm").elements.playbackDelaySeconds.value = 0;
  $("#streamForm").elements.keepSegments.value = 10;
  $("#streamForm").elements.downloadAhead.value = 20;
  $("#streamForm").elements.parallelDownloads.value = 6;
  $("#streamForm").elements.prioritizeOldest.checked = false;
  $("#streamForm").elements.pollInterval.value = 0;
  $("#streamForm").elements.reducedManifestPolling.checked = false;
  $("#playLink").value = "";
  setLinkField($("#directLink"), {});
  renderCdnMirrors([]);
  $("#statusBox").textContent = "New stream.";
  $("#scriptingGroup").classList.add("hidden");
  clearRepresentationPicker();
  updateKindVisibility();
  updatePipelineFieldVisibility();
}

// MARK: - Stream editor dialog
//
// Adding or editing a stream used to happen inline in a split streams-list/
// editor view. It's now an in-page modal <dialog> instead — a real popup
// window is one more window to manage and gets blocked/hidden by browsers
// too easily, so this stays in the same window/tab.

// Stream settings the server persists but does not act on yet.
//
// The panel and the engine move at different speeds: the panel stores every
// field the editor has ever offered, while the engine reads the subset it has
// implemented.
// A control that silently does nothing is worse than a missing one — the
// rendition picker looked like it worked for months while the engine ignored it
// and auto-selected the top 1080p rendition, so "I selected 720p" and "it plays
// 1080p" were both true. Marking them is the cheap half of the fix; the values
// are still stored and start working the moment the engine reads them.
const INACTIVE_FIELDS = {
  period: "the engine reads every DASH period; selection isn't implemented",
  forceOffline: "not implemented in this build",
  speedUp: "not implemented in this build",
  recordEvent: "not implemented in this build",
  nm3u8dlreParams: "the N_m3u8DL-RE input mode isn't in this build",
  heartbeatEnabled: "the manifest action's cadence is stored, but the periodic ping isn't wired yet",
  heartbeatSeconds: "the manifest action's cadence is stored, but the periodic ping isn't wired yet",
  scriptAudioSelector: "imported from the channel list; the engine picks renditions itself",
  scriptVideoSelector: "imported from the channel list; the engine picks renditions itself",
};

// Dims each unimplemented control and appends the reason to its hint, so the
// operator can tell "this does nothing yet" from "this isn't working".
function markInactiveFields(form) {
  for (const [name, why] of Object.entries(INACTIVE_FIELDS)) {
    for (const el of form.querySelectorAll(`[name="${name}"]`)) {
      const label = el.closest("label") || el.parentElement;
      if (!label || label.dataset.inactiveMarked) continue;
      label.dataset.inactiveMarked = "1";
      label.classList.add("field-inactive");
      label.title = `Not active in this build — ${why}`;
      const badge = document.createElement("span");
      badge.className = "inactive-badge";
      badge.textContent = "inactive";
      badge.title = label.title;
      label.appendChild(badge);
    }
  }
}

function openStreamEditorDialog(createNew) {
  if (createNew) newStream();
  $("#streamEditorTitle").textContent = selectedStream()?.name || "New stream";
  switchTab("editor");
  $("#streamEditorDialog").showModal();
  markInactiveFields($("#streamForm"));
  $("#streamForm").elements.name.focus();
  fetchFfmpegStatus();
}

function closeStreamEditorDialog() {
  if ($("#streamEditorDialog").open) $("#streamEditorDialog").close();
}

function openNewStreamDialog() {
  if (!selectedProvider()) return;
  openStreamEditorDialog(true);
}

// Jumps straight to the Player tab in the (already reasonably large) modal
// dialog — a bigger view than the floating Picture-in-Picture quick-play,
// without leaving the current grid/list.
function openBigPlayer(provider, stream) {
  selectedProviderId = provider.id;
  selectedStreamId = stream.id;
  renderEditor();
  $("#streamEditorTitle").textContent = stream.name;
  $("#streamEditorDialog").showModal();
  switchTab("player");
}

// Populates one of the Direct link / Download link boxes from a
// { repId: url } map as real, individually clickable <a> elements — one row
// per representation — instead of a read-only text field the user has to
// select-all and copy out of.
function setLinkField(container, urls, options = {}) {
  urls = Object.fromEntries(Object.entries(urls).map(([id, url]) => [id, playbackUrl(url)]));
  const keys = Object.keys(urls);
  container.innerHTML = "";
  container.dataset.full = keys.map((k) => (keys.length === 1 ? urls[k] : `${k}: ${urls[k]}`)).join("\n");
  if (!keys.length) {
    container.classList.add("empty-state");
    container.textContent = options.emptyText || "Start a stream to get a link";
    return;
  }
  container.classList.remove("empty-state");
  for (const key of keys) {
    const row = document.createElement("div");
    row.className = "link-list-row";
    if (keys.length > 1) {
      const label = document.createElement("span");
      label.className = "link-list-label";
      label.textContent = `${key}:`;
      row.appendChild(label);
    }
    const a = document.createElement("a");
    a.href = urls[key];
    a.textContent = urls[key];
    a.target = "_blank";
    a.rel = "noopener";
    if (options.download) a.setAttribute("download", "");
    row.appendChild(a);
    container.appendChild(row);
  }
}

function switchTab(tabName) {
  document.querySelectorAll(".tab").forEach((button) => button.classList.toggle("active", button.dataset.tab === tabName));
  $("#streamForm").classList.toggle("hidden", tabName !== "editor");
  $("#playerPanel").classList.toggle("hidden", tabName !== "player");
  if (tabName === "player") loadPlayer();
}

// Closing the dialog (or navigating away from the player tab) used to leave
// hls.js running and the <video> playing in the background — the <dialog>
// hiding is purely visual, nothing about it pauses media — so the stream
// kept fetching segments and using bandwidth with no player visible at all.
function stopPlayer() {
  if (hls) {
    hls.destroy();
    hls = null;
  }
  const video = $("#video");
  video.pause();
  video.removeAttribute("src");
  video.load();
}

// Shared by the main player and the floating Picture-in-Picture player, so
// both behave identically instead of drifting apart as two inline literals.
//
// The retry policy matters: a stream that was *just* started has a live worker
// per representation that hasn't written its live.m3u8 yet, so the playlists
// 404 for the first few seconds. hls.js's default errorRetry gives up after 2
// attempts (~3s), which lands right inside that window — the player then sits
// there dead until a manual reload, even though the stream comes up fine a
// moment later. Retrying persistently with backoff lets playback start on its
// own as soon as the first segments land, and also rides out a transient blip
// mid-stream rather than tearing the player down.
// Use seconds rather than segment counts: output segment duration is
// configurable, and ten-second segments must not turn an 8-segment target
// into 80 seconds of extra latency. Twenty seconds gives the player two full
// default segments while the
// sources this app restreams get fetched through slow/rate-limited proxies,
// so the server's own poll cycle can take 10-20s+ per batch and the live edge
// jumps forward in bursts rather than one segment at a time. hls.js kept
// recomputing its target to stay ~4s behind a point that had already moved by
// the time a fragment finished loading, aborting the in-flight load and
// retargeting forever — buffered stayed empty no matter how long it waited,
// with no error to recover from because nothing was actually failing. Trading
// ~16s more live latency for a target that survives one burst gives it
// something to actually catch up to.
const HLS_CONFIG = {
  liveSyncDuration: 20,
  liveMaxLatencyDuration: 60,
  maxLiveSyncPlaybackRate: 1,
  debug: true,
  playlistLoadPolicy: {
    default: {
      maxTimeToFirstByteMs: 10000,
      maxLoadTimeMs: 20000,
      timeoutRetry: { maxNumRetry: 4, retryDelayMs: 500, maxRetryDelayMs: 4000 },
      errorRetry: { maxNumRetry: 8, retryDelayMs: 1000, maxRetryDelayMs: 8000 },
    },
  },
};

// hls.js surfaces every failure as an ERROR event rather than throwing, so
// with nothing listening a fatal one — a network exhausted retries, or (the
// common case on the flaky live sources this app restreams) an MSE
// buffer-append failure right after an EXT-X-DISCONTINUITY — just left the
// player sitting on a dead <video> forever with no indication why. This is
// hls.js's own documented recovery: network errors resume with startLoad(),
// media errors resume with recoverMediaError(). recoverMediaError() alone
// isn't enough for a source that keeps re-erroring — mediaErrorCount only
// resets on an actual buffered frame, so repeated errors with no progress
// between them escalate to `onUnrecoverable` instead of retrying forever.
function attachHlsErrorRecovery(hlsInstance, onUnrecoverable) {
  let mediaErrorCount = 0;
  hlsInstance.on(window.Hls.Events.FRAG_BUFFERED, () => { mediaErrorCount = 0; });
  hlsInstance.on(window.Hls.Events.ERROR, (_event, data) => {
    if (!data.fatal) return;
    switch (data.type) {
      case window.Hls.ErrorTypes.NETWORK_ERROR:
        hlsInstance.startLoad();
        break;
      case window.Hls.ErrorTypes.MEDIA_ERROR:
        mediaErrorCount++;
        if (mediaErrorCount <= 3) hlsInstance.recoverMediaError();
        else onUnrecoverable?.(data);
        break;
      default:
        onUnrecoverable?.(data);
        break;
    }
  });
}

// Reload attempts are capped and reset whenever the player is (re)loaded for
// a stream the user picked, so a permanently broken source gives up instead
// of hammering the server in a tight loop, while a transient run of errors
// right after opening the player still gets a few full retries.
let playerReloadAttempts = 0;

function loadPlayer() {
  const stream = selectedStream();
  const video = $("#video");
  stopPlayer();
  $("#playerTrackControls").classList.add("hidden");
  $("#qualitySelect").innerHTML = "";
  $("#audioTrackSelect").innerHTML = "";
  if (!stream) {
    video.removeAttribute("src");
    $("#statusBox").textContent = "Start the stream to get a play link.";
    return;
  }
  playerReloadAttempts = 0;
  // hls.js is preferred whenever it can run: some browsers/embedded webviews
  // report native HLS support via canPlayType but handle multi-track audio
  // (a separate EXT-X-MEDIA playlist, which every multi-quality/multi-audio
  // stream here uses) inconsistently or not at all — video plays, audio
  // silently doesn't. hls.js demuxes both into the same <video> via MSE and
  // gets this right. Native <video src> is only the fallback for engines
  // (iOS Safari, mainly) where hls.js can't run at all (no MSE).
  if (window.Hls && window.Hls.isSupported()) {
    hls = new window.Hls(HLS_CONFIG);
    hls.loadSource(streamPlaybackUrl(stream));
    hls.attachMedia(video);
    hls.on(window.Hls.Events.MANIFEST_PARSED, () => {
      video.play().catch(() => {});
      renderTrackControls(hls);
    });
    hls.on(window.Hls.Events.LEVEL_SWITCHED, (_event, data) => {
      if (hls && hls.manualLevel !== -1) $("#qualitySelect").value = String(data.level);
    });
    attachHlsErrorRecovery(hls, (data) => {
      console.error("hls.js gave up on", stream.name, data);
      if (playerReloadAttempts++ < 5 && selectedStream()?.id === stream.id) {
        setTimeout(loadPlayer, 1000);
      } else {
        $("#statusBox").textContent = `Playback stopped: ${data.details || data.type}. Reopen the player to retry.`;
      }
    });
  } else if (video.canPlayType("application/vnd.apple.mpegurl")) {
    video.src = streamPlaybackUrl(stream);
    video.play().catch(() => {});
  } else {
    $("#statusBox").textContent = "This browser cannot play HLS and hls.js is unavailable.";
  }
}

// Quality/audio-track pickers for the main player — hls.js demuxes every
// #EXT-X-STREAM-INF / #EXT-X-MEDIA:TYPE=AUDIO variant into `hls.levels` /
// `hls.audioTracks`, but doesn't offer any UI for switching between them
// itself. Hidden entirely when there's nothing to pick (single quality,
// single or no audio track).
function renderTrackControls(hlsInstance) {
  const qualitySelect = $("#qualitySelect");
  const audioSelect = $("#audioTrackSelect");
  const levels = hlsInstance.levels || [];
  const audioTracks = hlsInstance.audioTracks || [];

  qualitySelect.innerHTML = "";
  if (levels.length > 1) {
    const autoOption = document.createElement("option");
    autoOption.value = "-1";
    autoOption.textContent = "Auto";
    qualitySelect.appendChild(autoOption);
    levels.forEach((level, index) => {
      const option = document.createElement("option");
      option.value = String(index);
      option.textContent = level.height ? `${level.height}p` : (level.bitrate ? `${Math.round(level.bitrate / 1000)} kbps` : `Level ${index}`);
      qualitySelect.appendChild(option);
    });
    qualitySelect.value = String(hlsInstance.currentLevel);
  }

  audioSelect.innerHTML = "";
  if (audioTracks.length > 1) {
    audioTracks.forEach((track, index) => {
      const option = document.createElement("option");
      option.value = String(index);
      option.textContent = track.name || track.lang || `Track ${index}`;
      audioSelect.appendChild(option);
    });
    audioSelect.value = String(hlsInstance.audioTrack);
  }

  $("#qualitySelectField").classList.toggle("hidden", levels.length <= 1);
  $("#audioTrackSelectField").classList.toggle("hidden", audioTracks.length <= 1);
  $("#playerTrackControls").classList.toggle("hidden", levels.length <= 1 && audioTracks.length <= 1);
}

// Same background-playback leak as stopPlayer() above, but for the PiP
// video — closing the floating PiP window (its own native close button,
// outside our DOM) fires "leavepictureinpicture" with no dialog involved at
// all, so this needed its own listener rather than reusing the dialog's.
function stopPipPlayer() {
  pipStreamId = null;
  if (pipHls) {
    pipHls.destroy();
    pipHls = null;
  }
  const video = $("#pipVideo");
  video.pause();
  video.removeAttribute("src");
  video.load();
}

// Quick-play from the All Streams grid: loads the stream into a hidden
// <video> and pops it into a floating Picture-in-Picture window, without
// navigating away from the grid. Starts the stream first if it isn't
// running yet.
async function playInPictureInPicture(stream) {
  if (!document.pictureInPictureEnabled) {
    alert("This browser doesn't support Picture-in-Picture.");
    return;
  }
  hidePipPrompt();
  // The browser only opens a PiP window within a few seconds of a click.
  // Starting a stopped stream runs its manifest script first, which outlasts
  // that window — so the old flow always failed with "Must be handling a user
  // gesture". Ask as soon as the video has metadata, and when the click has
  // expired by then, offer a one-click button that carries a fresh gesture.
  if (!stream.running) {
    await toggleStreamRun(stream.id, false);
    stream = findStreamById(stream.id) || stream;
    if (!stream.running) return; // the start failed and already said why
  }
  const video = $("#pipVideo");
  if (pipHls) {
    pipHls.destroy();
    pipHls = null;
  }
  pipStreamId = stream.id;
  try {
    const metadata = waitForVideoMetadata(video, 30000);
    if (window.Hls && window.Hls.isSupported()) {
      pipHls = new window.Hls(HLS_CONFIG);
      pipHls.loadSource(streamPlaybackUrl(stream));
      pipHls.attachMedia(video);
      // No reload loop here like the main player's — the PiP window can't be
      // reopened later without another click. Once hls.js truly gives up,
      // tear it down so the window doesn't sit frozen on a dead frame.
      attachHlsErrorRecovery(pipHls, (data) => {
        console.error("hls.js gave up on PiP playback for", stream.name, data);
        hidePipPrompt();
        stopPipPlayer();
      });
    } else if (video.canPlayType("application/vnd.apple.mpegurl")) {
      video.src = streamPlaybackUrl(stream);
    } else {
      alert("This browser cannot play HLS and hls.js is unavailable.");
      return;
    }
    video.play().catch(() => {}); // muted, so autoplay is allowed; PiP below doesn't wait on buffering
    await metadata;
    if (pipStreamId !== stream.id) return; // another PiP request replaced this one
    await openPipWindow(video, stream);
  } catch (error) {
    alert(`Couldn't start playback: ${error.message || error}`);
  }
}

function waitForVideoMetadata(video, timeoutMs) {
  return new Promise((resolve, reject) => {
    const done = () => { clearTimeout(timer); video.removeEventListener("loadedmetadata", done); resolve(); };
    const timer = setTimeout(() => {
      video.removeEventListener("loadedmetadata", done);
      reject(new Error("the stream didn't produce video in time — try again in a few seconds"));
    }, timeoutMs);
    video.addEventListener("loadedmetadata", done);
  });
}

async function openPipWindow(video, stream) {
  if (document.pictureInPictureElement === video) return;
  const gestureLive = navigator.userActivation ? navigator.userActivation.isActive : true;
  if (gestureLive) {
    try {
      await video.requestPictureInPicture();
      return;
    } catch (error) {
      if (error.name !== "NotAllowedError") throw error;
    }
  }
  showPipPrompt(video, stream);
}

function showPipPrompt(video, stream) {
  hidePipPrompt();
  const prompt = document.createElement("div");
  prompt.id = "pipPrompt";
  prompt.className = "toast ok pip-prompt";
  prompt.setAttribute("role", "status");
  const label = document.createElement("span");
  label.textContent = `${stream.name} is ready`;
  const open = document.createElement("button");
  open.type = "button";
  open.className = "success";
  open.textContent = "Open Picture-in-Picture";
  open.addEventListener("click", async () => {
    hidePipPrompt();
    try {
      await video.requestPictureInPicture();
    } catch (error) {
      alert(`Couldn't start playback: ${error.message || error}`);
    }
  });
  const close = document.createElement("button");
  close.type = "button";
  close.className = "ghost";
  close.textContent = "Dismiss";
  close.addEventListener("click", () => { hidePipPrompt(); if (!document.pictureInPictureElement) stopPipPlayer(); });
  prompt.append(label, open, close);
  (document.querySelector("dialog[open]") || document.body).append(prompt);
}

function hidePipPrompt() {
  document.getElementById("pipPrompt")?.remove();
}

// MARK: - Stream detect / probe

function clearRepresentationPicker() {
  probeResult = null;
  selectedRepIds = new Set();
  $("#representationPicker").classList.add("hidden");
  $("#representationPicker").innerHTML = "";
  $("#detectStatus").textContent = "";
  updateDecryptionKeysVisibility();
}

// The CENC key box only makes sense once we know the manifest is encrypted —
// stay hidden until a probe finds protection, the field already has
// saved/typed key content in it, or the user asks for it via the "Add
// decryption keys" button (detection isn't reliable for every CENC
// signaling shape, so there has to be a manual escape hatch).
function updateDecryptionKeysVisibility() {
  const form = $("#streamForm");
  const group = $("#decryptionKeysGroup");
  const button = $("#showDecryptionKeysBtn");
  if (!form || !group) return;
  const hasProtection = Boolean(probeResult && Object.keys(probeResult.protection || {}).length);
  const hasExistingKeys = form.elements.decryptionKeys.value.trim().length > 0;
  const shouldShow = hasProtection || hasExistingKeys || decryptionKeysManuallyShown;
  group.classList.toggle("hidden", !shouldShow);
  if (button) button.classList.toggle("hidden", shouldShow);
}

// MARK: - Input/output pipeline
//
// Input=internal runs the built-in engine. The ffmpeg modes spawn a supervised
// resident process that reads the URL directly; pipe instead spawns the entered
// producer argv and connects its stdout to ffmpeg's stdin. Both copy-remux to
// HLS or the selected SRT/UDP/custom output without transcoding.

let ffmpegStatus = null;
let ffmpegStatusPromise = null;

function fetchFfmpegStatus() {
  if (!ffmpegStatusPromise) {
    ffmpegStatusPromise = request("/api/ffmpeg-status")
      .then((result) => { ffmpegStatus = result; updatePipelineFieldVisibility(); return result; })
      .catch(() => { ffmpegStatus = { available: false, installCommand: "", canAutoInstall: false }; });
  }
  return ffmpegStatusPromise;
}

let nm3u8dlreStatus = null;
let nm3u8dlreStatusPromise = null;

function fetchNM3U8DLREStatus() {
  if (!nm3u8dlreStatusPromise) {
    nm3u8dlreStatusPromise = request("/api/nm3u8dlre-status")
      .then((result) => { nm3u8dlreStatus = result; updatePipelineFieldVisibility(); return result; })
      .catch(() => { nm3u8dlreStatus = { available: false, installCommand: "", canAutoInstall: false }; });
  }
  return nm3u8dlreStatusPromise;
}

const OUTPUT_TARGET_HINTS = {
  srtServer: "Port to listen on (e.g. 9000), [host:]port, or srt://[host]:port — the internal engine fans MPEG-TS out to multiple SRT callers; FFmpeg modes use FFmpeg's SRT listener.",
  udpSrt: "udp://host:1234?pkt_size=1316&ttl=1&iface=lo&localaddr=127.0.0.1 or srt://host:1234 — the internal engine pushes MPEG-TS (no FFmpeg); FFmpeg modes use FFmpeg's output URL.",
  customPipe: "Executable plus quoted arguments. The internal engine writes MPEG-TS to its stdin; no shell is implied (use /bin/sh -c explicitly for shell syntax).",
  custom: "Extra FFmpeg output arguments, passed through as-is (FFmpeg modes only).",
};

function updatePipelineFieldVisibility() {
  const form = $("#streamForm");
  if (!form) return;
  const available = Boolean(ffmpegStatus?.available);
  document.querySelectorAll('#streamForm option[data-needs-ffmpeg]').forEach((option) => {
    option.disabled = !available;
  });
  const nmAvailable = Boolean(nm3u8dlreStatus?.available);
  document.querySelectorAll('#streamForm option[data-needs-nm3u8dlre]').forEach((option) => {
    option.disabled = !nmAvailable;
  });

  const inputMode = form.elements.inputMode.value;
  const buffered = inputMode === "hlsBuffered";
  if (buffered) {
    form.elements.directSource.checked = false;
    form.elements.outputMode.value = "hls";
  }
  form.elements.directSource.disabled = buffered;
  form.elements.outputMode.disabled = buffered;
  const outputMode = form.elements.outputMode.value;
  $("#hlsBufferHint").classList.toggle("hidden", inputMode !== "hlsBuffered");
  const targetField = $("#outputTargetField");
  targetField.classList.toggle("hidden", outputMode === "hls");
  $("#outputTargetHint").textContent = OUTPUT_TARGET_HINTS[outputMode] || "";

  const nmParamsField = $("#nm3u8dlreParamsField");
  if (nmParamsField) nmParamsField.classList.toggle("hidden", inputMode !== "nm3u8dlre");
  const pipeCommandField = $("#pipeCommandField");
  if (pipeCommandField) pipeCommandField.classList.toggle("hidden", inputMode !== "pipe");
  if (form.elements.pipeCommand) form.elements.pipeCommand.required = inputMode === "pipe" && !selectedProvider()?.options?.pipeCommand?.trim();
  if (form.elements.url) form.elements.url.required = inputMode !== "pipe";

  const kind = form.elements.kind.value;
  const engineInput = (kind === "mpd" && inputMode === "internal") || (kind === "m3u8" && inputMode === "engine");
  const nativeOutput = outputMode === "hls" ||
    (engineInput && (outputMode === "srtServer" || outputMode === "udpSrt" || outputMode === "customPipe"));
  const needsFfmpeg = (inputMode !== "internal" && inputMode !== "nm3u8dlre") || !nativeOutput;
  const notice = $("#ffmpegNotice");
  const installRow = $("#ffmpegInstallRow");
  if (!ffmpegStatus || available) {
    notice.classList.add("hidden");
    installRow.classList.add("hidden");
  } else {
    notice.classList.remove("hidden");
    notice.textContent = needsFfmpeg
      ? `ffmpeg isn't installed — required for the option${(inputMode !== "internal" && inputMode !== "nm3u8dlre") && outputMode !== "hls" ? "s" : ""} selected above.`
      : `ffmpeg isn't installed. Internal-engine HLS/Direct, UDP/SRT and custom TS pipe outputs work without it.`;
    installRow.classList.toggle("hidden", !ffmpegStatus.canAutoInstall);
    if (!ffmpegStatus.canAutoInstall && ffmpegStatus.installCommand) {
      notice.textContent += ` Install it yourself: ${ffmpegStatus.installCommand}`;
    }
  }

  // Installed is not the same as capable. libavformat only builds the DASH
  // demuxer when configured with --enable-libxml2, and a good number of stock
  // builds leave it out — on those, an .mpd source cannot be opened at all and
  // ffmpeg fails in a way that reads as a broken stream rather than a missing
  // feature. Warn about the specific capability rather than a package name,
  // which is Homebrew-only trivia and wrong everywhere else.
  const capNotice = $("#ffmpegCapsNotice");
  if (capNotice) {
    const missing = [];
    const isDash = (form.elements.kind?.value || "mpd") === "mpd";
    if (available && ffmpegStatus.hasDash === false && isDash && needsFfmpeg) {
      missing.push("no DASH demuxer — this build was compiled without --enable-libxml2, so an .mpd input cannot be opened (and -cenc_decryption_key has nothing to decrypt). On Homebrew use ffmpeg-full; on Debian/Ubuntu a distribution ffmpeg normally has it");
    }
    if (available && needsFfmpeg && ffmpegStatus.hasSrt === false &&
        (outputMode === "srtServer" || outputMode === "udpSrt")) {
      missing.push("no srt:// protocol — this build lacks libsrt, so the SRT output modes cannot connect");
    }
    capNotice.classList.toggle("hidden", missing.length === 0);
    capNotice.textContent = missing.length
      ? `ffmpeg is installed${ffmpegStatus.version ? ` (${ffmpegStatus.version})` : ""} but ${missing.join("; ")}.`
      : "";
  }

  const nmNotice = $("#nm3u8dlreNotice");
  const nmInstallRow = $("#nm3u8dlreInstallRow");
  if (nmNotice && nmInstallRow) {
    if (!nm3u8dlreStatus || nmAvailable || inputMode !== "nm3u8dlre") {
      nmNotice.classList.add("hidden");
      nmInstallRow.classList.add("hidden");
    } else {
      nmNotice.classList.remove("hidden");
      nmNotice.textContent = `N_m3u8DL-RE isn't installed — required for the selected input mode.`;
      nmInstallRow.classList.toggle("hidden", !nm3u8dlreStatus.canAutoInstall);
      if (!nm3u8dlreStatus.canAutoInstall && nm3u8dlreStatus.installCommand) {
        nmNotice.textContent += ` Install it yourself: ${nm3u8dlreStatus.installCommand}`;
      }
    }
  }
}

let ffmpegInstallPollTimer = null;

function stopFfmpegInstallPoll() {
  stopRefreshPoll(ffmpegInstallPollTimer);
  ffmpegInstallPollTimer = null;
}

async function pollFfmpegInstallOutput(box = $("#ffmpegInstallOutput")) {
  try {
    const result = await request(`/api/logs?streamId=${encodeURIComponent("ffmpeg-install")}&limit=500`);
    const lines = (result.entries || []).slice().reverse().map((entry) => entry.message || entry.event).join("\n");
    const text = lines || "(no output yet)";
    if (box.textContent === text) return;
    const wasAtBottom = box.scrollHeight - box.scrollTop - box.clientHeight < 20;
    box.textContent = text;
    if (wasAtBottom) box.scrollTop = box.scrollHeight;
    const latest = (result.entries || [])[0];
    if (latest && latest.event === "installExit") {
      stopFfmpegInstallPoll();
      ffmpegStatusPromise = null;
      await fetchFfmpegStatus();
      if (currentView === "settings") await refreshSettingsFfmpegStatus();
    }
  } catch (error) {
    box.textContent = `Couldn't load install output: ${error.message || error}`;
  }
}

async function startFfmpegInstall(output) {
  output.classList.remove("hidden");
  output.textContent = "Starting installer…";
  try {
    await request("/api/ffmpeg-install", { method: "POST", body: "{}" });
    stopFfmpegInstallPoll();
    pollFfmpegInstallOutput(output);
    ffmpegInstallPollTimer = startRefreshPoll(() => pollFfmpegInstallOutput(output), "activityRefreshMs");
  } catch (error) {
    output.textContent = `Couldn't start install: ${error.message || error}`;
  }
}

$("#ffmpegInstallBtn").addEventListener("click", () => {
  startFfmpegInstall($("#ffmpegInstallOutput"));
});

let nm3u8dlreInstallPollTimer = null;

function stopNm3u8dlreInstallPoll() {
  stopRefreshPoll(nm3u8dlreInstallPollTimer);
  nm3u8dlreInstallPollTimer = null;
}

async function pollNm3u8dlreInstallOutput() {
  const box = $("#nm3u8dlreInstallOutput");
  try {
    const result = await request(`/api/logs?streamId=${encodeURIComponent("nm3u8dlre-install")}&limit=500`);
    const lines = (result.entries || []).slice().reverse().map((entry) => entry.message || entry.event).join("\n");
    const text = lines || "(no output yet)";
    if (box.textContent === text) return;
    const wasAtBottom = box.scrollHeight - box.scrollTop - box.clientHeight < 20;
    box.textContent = text;
    if (wasAtBottom) box.scrollTop = box.scrollHeight;
    const latest = (result.entries || [])[0];
    if (latest && latest.event === "installExit") {
      stopNm3u8dlreInstallPoll();
      nm3u8dlreStatusPromise = null;
      await fetchNM3U8DLREStatus();
    }
  } catch (error) {
    box.textContent = `Couldn't load install output: ${error.message || error}`;
  }
}

$("#nm3u8dlreInstallBtn")?.addEventListener("click", async () => {
  $("#nm3u8dlreInstallOutput").classList.remove("hidden");
  $("#nm3u8dlreInstallOutput").textContent = "Starting…";
  try {
    await request("/api/nm3u8dlre-install", { method: "POST", body: "{}" });
  } catch (error) {
    $("#nm3u8dlreInstallOutput").textContent = `Couldn't start install: ${error.message || error}`;
    return;
  }
  stopNm3u8dlreInstallPoll();
  pollNm3u8dlreInstallOutput();
  nm3u8dlreInstallPollTimer = startRefreshPoll(pollNm3u8dlreInstallOutput, "activityRefreshMs");
});

$("#streamForm").elements.inputMode.addEventListener("change", updatePipelineFieldVisibility);
$("#streamForm").elements.outputMode.addEventListener("change", updatePipelineFieldVisibility);

// Detected KIDs get a zeroed placeholder key line so the user only has to
// paste in the real key rather than also having to copy the KID by hand.
function applyDetectedProtectionPlaceholders(protection) {
  const textarea = $("#streamForm").elements.decryptionKeys;
  const existingLines = textarea.value.split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
  const existingKids = new Set(existingLines.map((line) => line.split(":")[0].trim().toLowerCase()));
  const additions = [];
  for (const kids of Object.values(protection || {})) {
    for (const kid of kids) {
      const normalized = kid.toLowerCase();
      if (!existingKids.has(normalized)) {
        existingKids.add(normalized);
        additions.push(`${normalized}:${"0".repeat(32)}`);
      }
    }
  }
  if (additions.length) textarea.value = [...existingLines, ...additions].join("\n");
}

function ensureProbeResult() {
  if (!probeResult) probeResult = { kind: $("#streamForm").elements.kind.value, representations: [], protection: {} };
  return probeResult;
}

function renderRepresentationPicker() {
  const container = $("#representationPicker");
  const result = ensureProbeResult();
  const reps = result.representations || [];
  container.classList.remove("hidden");
  const video = reps.filter((r) => r.type === "video");
  const audio = reps.filter((r) => r.type === "audio");
  const other = reps.filter((r) => r.type !== "video" && r.type !== "audio");
  const protection = result.protection || {};

  const rows = (list, label, groupKey) => {
    if (!list.length) return "";
    const allSelected = list.every((rep) => selectedRepIds.has(rep.id));
    const items = list.map((rep) => {
      const kid = protection[rep.id];
      const details = rep.type === "video"
        ? [rep.width && rep.height ? `${rep.width}x${rep.height}` : null, rep.bandwidth ? `${Math.round(rep.bandwidth / 1000)}kbps` : null, rep.codecs].filter(Boolean).join(" · ")
        : [rep.language, rep.codecs].filter(Boolean).join(" · ");
      return `
        <label class="rep-row">
          <input type="checkbox" data-rep-id="${escapeAttr(rep.id)}" ${selectedRepIds.has(rep.id) ? "checked" : ""}>
          <span>${escapeHtml(rep.id)}${details ? ` — ${escapeHtml(details)}` : ""}</span>
          ${kid ? `<span class="kid-hint">KID ${escapeHtml(kid[0])}</span>` : ""}
        </label>`;
    }).join("");
    return `
      <div class="rep-group-label">
        <span>${label}</span>
        <button type="button" class="ghost mini-select-all" data-group="${groupKey}">${allSelected ? "Unselect all" : "Select all"}</button>
      </div>
      ${items}`;
  };

  container.innerHTML = rows(video, "Video qualities", "video") + rows(audio, "Audio tracks", "audio") + rows(other, "Other", "other") + `
    <div class="manual-rep-row">
      <input id="manualRepId" placeholder="Representation id (not detected? type it)">
      <select id="manualRepType"><option value="video">Video</option><option value="audio">Audio</option></select>
      <button type="button" class="ghost" id="manualRepAdd"><span data-icon="plus"></span>Add</button>
    </div>
  `;
  container.querySelectorAll("input[type=checkbox]").forEach((box) => {
    box.addEventListener("change", () => {
      const id = box.dataset.repId;
      if (box.checked) selectedRepIds.add(id); else selectedRepIds.delete(id);
    });
  });
  const groups = { video, audio, other };
  container.querySelectorAll(".mini-select-all").forEach((button) => {
    button.addEventListener("click", () => {
      const list = groups[button.dataset.group] || [];
      const allSelected = list.every((rep) => selectedRepIds.has(rep.id));
      for (const rep of list) {
        if (allSelected) selectedRepIds.delete(rep.id); else selectedRepIds.add(rep.id);
      }
      renderRepresentationPicker();
    });
  });
  $("#manualRepAdd").addEventListener("click", () => {
    const id = $("#manualRepId").value.trim();
    if (!id) return;
    const type = $("#manualRepType").value;
    const existing = result.representations.find((r) => r.id === id);
    if (existing) {
      existing.type = type;
    } else {
      result.representations.push({ id, type });
    }
    selectedRepIds.add(id);
    renderRepresentationPicker();
  });
  applyIcons(container);
}

let lastAutoDetectedUrl = "";
let autoDetectTimer = null;
let detecting = false;

// The source URL is auto-probed as soon as it looks usable — pasting,
// typing (debounced), or leaving the field all trigger it — so the user
// never has to remember to press Detect themselves.
function autoDetectFromUrlField() {
  const form = $("#streamForm");
  const url = cleanSourceUrl(form.elements.url.value);
  if (!url || !/^https?:\/\//i.test(url) || url === lastAutoDetectedUrl || detecting) return;
  lastAutoDetectedUrl = url;
  detectSource();
}

function scheduleAutoDetect() {
  clearTimeout(autoDetectTimer);
  autoDetectTimer = setTimeout(autoDetectFromUrlField, 700);
}

// If the user doesn't pick any qualities, default to the highest-bandwidth
// video representation rather than requiring them to also fill in the
// separate manual "Representation" field just to get something playable.
// Default to restreaming every detected quality and every audio track —
// that gives the master playlist real adaptive-bitrate/multi-audio choice,
// and the player (or the user, via the picker below) picks whichever
// combination it wants. Only kicks in when nothing's been picked yet, so it
// never overrides a deliberate manual selection.
function selectAllRepresentationsByDefault() {
  if (selectedRepIds.size || !probeResult) return false;
  const reps = probeResult.representations || [];
  if (!reps.length) return false;
  for (const rep of reps) selectedRepIds.add(rep.id);
  return true;
}

async function detectSource() {
  const form = $("#streamForm");
  const url = cleanSourceUrl(form.elements.url.value);
  if (!url) { $("#detectStatus").textContent = "Enter a source URL first."; return; }
  lastAutoDetectedUrl = url;
  detecting = true;
  $("#forceProbeBtn").disabled = true;
  $("#detectStatus").textContent = "Detecting…";
  try {
    const proxy = form.elements.proxy.value || selectedProvider()?.proxy || "";
    const savedStream = selectedStream();
    const streamId = !editingNewStream && savedStream?.url === url ? savedStream.id : undefined;
    const result = await request("/api/probe", {
      method: "POST",
      body: JSON.stringify({ streamId, cdnUrls: collectCdnMirrors(), providerId: selectedProvider()?.id || "", url, proxy, headers: providerProbeHeaders(form.elements.manifestHeaders.value), forceIpv6: Boolean(selectedProvider()?.forceIpv6), rotateProxies: Boolean(selectedProvider()?.rotateProxies) }),
    });
    if (cleanSourceUrl(form.elements.url.value) !== url || (streamId && selectedStream()?.id !== streamId)) return;
    applyProbeSession(savedStream, result);
    probeResult = result;
    selectedRepIds = new Set();
    const kind = result.kind === "m3u8" ? "m3u8" : "mpd";
    form.elements.kind.value = kind;
    updateKindVisibility();
    applyDetectedProtectionPlaceholders(result.protection);
    const pickedDefault = selectAllRepresentationsByDefault();
    const count = (result.representations || []).length;
    const kindLabel = kind === "m3u8" ? "M3U8 playlist" : "MPD manifest";
    $("#detectStatus").textContent = count
      ? `Detected ${kindLabel} — found ${count} representation${count === 1 ? "" : "s"}${pickedDefault ? " · all selected by default, uncheck any you don't want" : ""}.`
      : `Detected ${kindLabel} — no representations auto-detected, you can still add one manually below.`;
    renderRepresentationPicker();
    updateDecryptionKeysVisibility();
  } catch (error) {
    ensureProbeResult();
    renderRepresentationPicker();
    updateDecryptionKeysVisibility();
    $("#detectStatus").textContent = `${error.message || error} — you can still add a representation manually below.`;
  } finally {
    detecting = false;
    $("#forceProbeBtn").disabled = false;
  }
}

$("#forceProbeBtn").addEventListener("click", () => {
  clearTimeout(autoDetectTimer);
  lastAutoDetectedUrl = "";
  detectSource();
});

// MARK: - Script actions
//
// One catalogue, rendered into both the provider grid (which actions the
// script implements) and the stream grid (this stream's override). Order and
// grouping follow the pipeline rather than the alphabet, so the list reads like
// the sequence it actually runs in. `wired: false` entries are stored and
// respected but never invoked yet — see ScriptAction.isWired in PanelServer.
const SCRIPT_ACTIONS = [
  { id: "login", label: "Login", hint: "Authenticate and persist a session." },
  { id: "pair", label: "Pair", hint: "Device-pairing flow — prints a code and waits." },
  { id: "channels", label: "Channels", hint: "Bulk-import channels as streams." },
  { id: "events", label: "Events", hint: "Bulk-import events as streams." },
  { id: "epg", label: "EPG", hint: "Fetch guide data (XMLTV or JSON), stored per provider." },
  { id: "start", label: "Start", hint: "Claim a source-side session. Run by hand or via the API; playback doesn't call it yet." },
  { id: "stop", label: "Stop", hint: "Release the source-side session. Run by hand or via the API; playback doesn't call it yet." },
  { id: "manifest", label: "Session manifest", hint: "Fresh source URL, CDNs and headers on every start." },
  { id: "url", label: "URL processing", hint: "Rewrite a URL. Run by hand or via the API; playback doesn't call it yet." },
  { id: "downloadmanifest", label: "Manifest download", hint: "The script fetches the manifest itself. Run by hand or via the API; playback doesn't call it yet." },
  { id: "pssh", label: "PSSH parsing", hint: "Post-process the PSSH boxes before the licence call." },
  { id: "initparse", label: "Init parsing", hint: "Inspect the init segment for extra KIDs/PSSH." },
  { id: "cdm", label: "CDM keys", hint: "Return clear KID:KEY pairs." },
  { id: "heartbeat", label: "Heartbeat", hint: "Keep the session alive. Run by hand or via the API; no timer calls it yet." },
  { id: "downloadinit", label: "Init download", hint: "Not wired yet — a subprocess per fetch needs a persistent worker.", wired: false },
  { id: "downloadmedia", label: "Segment download", hint: "Not wired yet — a subprocess per segment needs a persistent worker.", wired: false },
];

// Renders the grid into `container`, ticking whatever's in `selected`.
function renderScriptActions(container, selected) {
  const chosen = new Set(selected || []);
  container.innerHTML = "";
  for (const action of SCRIPT_ACTIONS) {
    const label = document.createElement("label");
    label.className = "check script-action" + (action.wired === false ? " unwired" : "");
    const box = document.createElement("input");
    box.type = "checkbox";
    box.value = action.id;
    box.checked = chosen.has(action.id);
    label.appendChild(box);
    label.appendChild(document.createTextNode(` ${action.label}`));
    const hint = document.createElement("span");
    hint.className = "field-hint sub";
    hint.textContent = action.hint;
    label.appendChild(hint);
    container.appendChild(label);
  }
}

// The ticked ids, in catalogue order so the stored array is stable.
function readScriptActions(container) {
  return Array.from(container.querySelectorAll("input[type=checkbox]"))
    .filter((box) => box.checked)
    .map((box) => box.value);
}

// MARK: - Provider settings

// A click on a dialog's backdrop closes it — but only when the press started
// there too. Selecting text in a field and releasing the mouse outside the
// dialog fires a click whose target is the dialog itself, which used to close
// the provider settings mid-edit and throw away whatever wasn't saved.
function closeOnBackdropClick(dialog, close) {
  let pressedOnBackdrop = false;
  dialog.addEventListener("pointerdown", (event) => { pressedOnBackdrop = event.target === dialog; });
  dialog.addEventListener("click", (event) => {
    if (pressedOnBackdrop && event.target === dialog) close();
    pressedOnBackdrop = false;
  });
}

// Small transient notice in the corner ("Saved", or what went wrong).
let toastTimer = null;
function showToast(text, kind = "ok") {
  const el = $("#toast");
  if (!el) return;
  // A modal dialog sits in the browser's top layer, above everything else in
  // the page, so the notice has to live inside it to be seen.
  const host = document.querySelector("dialog[open]") || document.body;
  if (el.parentElement !== host) host.append(el);
  el.textContent = text;
  el.className = `toast ${kind}`;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.add("hidden"), kind === "error" ? 6000 : 2200);
}

// Provider settings save themselves: a checkbox or dropdown at once, typing
// once it pauses, a text field when it loses focus. One save runs at a time;
// changes made during it are saved straight after.
let providerAutosaveTimer = null;
let providerSaveRunning = false;
let providerSavePending = false;
function scheduleProviderAutosave(delay) {
  clearTimeout(providerAutosaveTimer);
  providerAutosaveTimer = setTimeout(runProviderAutosave, delay);
}
async function runProviderAutosave() {
  if (!$("#providerSettingsDialog").open) return;
  if (providerSaveRunning) { providerSavePending = true; return; }
  const form = $("#providerSettingsForm");
  // Mid-typing an invalid value is normal; say nothing until it is fixed.
  if (!form.checkValidity()) return;
  providerSaveRunning = true;
  try {
    await saveProviderSettings();
    render();
    showToast("Provider settings saved");
  } catch (error) {
    showToast(`Not saved: ${error.message || error}`, "error");
  } finally {
    providerSaveRunning = false;
    if (providerSavePending) { providerSavePending = false; scheduleProviderAutosave(0); }
  }
}

// Sets every one of the provider's existing streams to `mode` in one request.
async function applyInputModeToAllStreams(mode) {
  const provider = selectedProvider();
  if (!provider) return;
  const ids = provider.streams.map((stream) => stream.id);
  if (!ids.length) { showToast("This provider has no streams yet."); return; }
  const label = mode === "internal" ? "Internal remuxer / HLS proxy" : mode;
  if (!confirm(`Set the input mode of all ${ids.length} stream(s) of "${provider.name}" to ${label}? Running streams switch now.`)) return;
  try {
    state = await request("/api/streams/bulk", { method: "POST", body: JSON.stringify({ action: "set", ids, fields: { inputMode: mode } }) });
    render();
    showToast(`Input mode set on ${ids.length} stream(s)`);
  } catch (error) {
    showToast(`Couldn't change the streams: ${error.message || error}`, "error");
  }
}

async function applyParallelDownloadsToAllStreams(count) {
  const provider = selectedProvider();
  if (!provider) return;
  const ids = provider.streams.map((stream) => stream.id);
  if (!ids.length) { showToast("This provider has no streams yet."); return; }
  if (count < 1 || count > 8) { showToast("Use 1–8 parallel downloads.", "error"); return; }
  if (!confirm(`Set parallel downloads to ${count} on all ${ids.length} stream(s) of "${provider.name}"? Running streams reopen their connections now.`)) return;
  try {
    state = await request("/api/streams/bulk", { method: "POST", body: JSON.stringify({ action: "set", ids, fields: { parallelDownloads: count } }) });
    render();
    showToast(`Parallel downloads set to ${count} on ${ids.length} stream(s)`);
  } catch (error) {
    showToast(`Couldn't change the streams: ${error.message || error}`, "error");
  }
}

// Turns On Demand on or off for every one of the provider's existing streams.
async function applyOnDemandToAllStreams(on) {
  const provider = selectedProvider();
  if (!provider) return;
  const ids = provider.streams.map((stream) => stream.id);
  if (!ids.length) { showToast("This provider has no streams yet."); return; }
  const effect = on
    ? "They start when a viewer opens them; running ones stop after 60 seconds with no viewers."
    : "Stopped ones then need Start (or autostart) again; running ones keep running.";
  if (!confirm(`Turn On Demand ${on ? "on" : "off"} for all ${ids.length} stream(s) of "${provider.name}"? ${effect}`)) return;
  try {
    state = await request("/api/streams/bulk", { method: "POST", body: JSON.stringify({ action: "set", ids, fields: { onDemand: on } }) });
    render();
    showToast(`On Demand turned ${on ? "on" : "off"} for ${ids.length} stream(s)`);
  } catch (error) {
    showToast(`Couldn't change the streams: ${error.message || error}`, "error");
  }
}

function updateSegmentUrlParamsVisibility() {
  const form = $("#providerSettingsForm");
  $("#segmentUrlParamsField").classList.toggle("hidden", form.elements.inheritUrlParams.checked);
}

// MARK: - Script provider (accounts + login/pair)
//
// Accounts are edited as a local draft array (deep-copied from the provider
// on open) rather than native form fields — same reasoning as the
// representation picker's selectedRepIds set: an array-of-objects doesn't
// map onto FormData, so it's assembled into the PUT payload by hand on
// submit instead. New accounts get a client-generated id immediately (rather
// than leaving it blank until the server assigns one) so the "which account
// is active" radio selection has something stable to bind to right away,
// before the account is ever saved.
let scriptAccountsDraft = [];
let activeScriptAccountIdDraft = "";
let scriptOutputPollTimer = null;

function renderScriptAccountsList() {
  const container = $("#scriptAccountsList");
  if (!scriptAccountsDraft.length) {
    container.className = "script-accounts-list empty-state";
    container.textContent = "No accounts yet — add one below before Login/Pair.";
    return;
  }
  container.className = "script-accounts-list";
  container.innerHTML = "";
  for (const account of scriptAccountsDraft) {
    const enabled = account.enabled !== false;
    const row = document.createElement("div");
    row.className = `script-account-row${enabled ? "" : " account-disabled"}`;
    row.innerHTML = `
      <label class="check" title="Use this account for Login/Pair"><input type="radio" name="activeScriptAccount" ${account.id === activeScriptAccountIdDraft ? "checked" : ""}></label>
      <label class="check" title="Enabled — uncheck to keep this account configured but skip it for Login/Pair/Load channels/Load events"><input type="checkbox" class="account-enabled" ${enabled ? "checked" : ""}></label>
      <input class="account-username" value="${escapeAttr(account.username || "")}" placeholder="Username">
      <input class="account-password" type="password" value="${escapeAttr(account.password || "")}" placeholder="Password">
      <button type="button" class="mini-icon-btn ghost" data-action="delete" title="Remove account"><span data-icon="trash"></span></button>
    `;
    row.querySelector('input[type="radio"]').addEventListener("change", () => { activeScriptAccountIdDraft = account.id; });
    row.querySelector(".account-enabled").addEventListener("change", (event) => {
      account.enabled = event.currentTarget.checked;
      renderScriptAccountsList();
    });
    // No separate "name" field anymore — the account's Username doubles as
    // its display label (dropdown, logs, export), same value sent as user=.
    row.querySelector(".account-username").addEventListener("input", (event) => {
      account.username = event.currentTarget.value;
      account.name = event.currentTarget.value;
    });
    row.querySelector(".account-password").addEventListener("input", (event) => { account.password = event.currentTarget.value; });
    row.querySelector('[data-action="delete"]').addEventListener("click", () => {
      scriptAccountsDraft = scriptAccountsDraft.filter((a) => a.id !== account.id);
      if (activeScriptAccountIdDraft === account.id) activeScriptAccountIdDraft = scriptAccountsDraft[0]?.id || "";
      renderScriptAccountsList();
    });
    applyIcons(row);
    container.appendChild(row);
  }
}

function stopScriptOutputPoll() {
  stopRefreshPoll(scriptOutputPollTimer);
  scriptOutputPollTimer = null;
}

async function pollScriptOutput(providerId) {
  const box = $("#scriptOutputBox");
  try {
    const result = await request(`/api/logs?streamId=${encodeURIComponent("script:" + providerId)}&limit=500`);
    const text = scriptTranscriptText(result.entries || []) || "(no output yet)";
    // Reassigning textContent on every tick — even to the same text — wipes
    // any active selection and yanks scroll position, making it impossible
    // to select/copy a traceback before the next poll undoes it. Skip the
    // DOM write entirely when nothing changed (the common case once a
    // script has exited and output is just sitting there), and only
    // auto-scroll to the bottom when the user was already there — someone
    // who's scrolled up to read/copy something shouldn't get yanked back
    // down by new output arriving.
    if (box.textContent === text) return;
    const wasAtBottom = box.scrollHeight - box.scrollTop - box.clientHeight < 20;
    box.textContent = text;
    if (wasAtBottom) box.scrollTop = box.scrollHeight;
  } catch (error) {
    box.textContent = `Couldn't load script output: ${error.message || error}`;
  }
}

// Only the actions that actually sign in need an account, plus every action on
// a provider whose script declares a sign-in step — those scripts are handed
// user=/password= for the session they all share. A script that declares
// neither (say channels + manifest against a public catalogue) is invoked
// without credentials by the server, which simply omits the arguments; blocking
// it here on a missing account forced operators to invent a dummy one to get
// past the dialog. Read the actions from the form rather than the saved
// provider, so unticking Login takes effect on the same visit that unticks it.
function scriptActionNeedsAccount(action) {
  if (action === "login" || action === "pair") return true;
  const declared = readScriptActions($("#providerScriptActions"));
  return declared.includes("login") || declared.includes("pair");
}

async function runProviderScript(action) {
  const provider = selectedProvider();
  if (!provider) return;
  if (!$("#providerSettingsForm").elements.scriptPath.value.trim()) { alert("Set a script path first."); return; }
  if (!activeScriptAccountIdDraft && scriptActionNeedsAccount(action)) {
    alert("Add and select an account first.");
    return;
  }
  $("#scriptOutputBox").classList.remove("hidden");
  $("#scriptOutputBox").textContent = "Saving…";
  updateScriptOutputToggleLabel();
  const alsoRefreshState = action === "channels" || action === "events";
  try {
    await saveProviderSettings();
    $("#scriptOutputBox").textContent = "Starting…";
    // The request remains open until the child exits. Start polling before
    // awaiting it so stdout/stderr appears as the server drains each line.
    stopScriptOutputPoll();
    const run = request(`/api/providers/${provider.id}/script/${action}`, { method: "POST", body: "{}" });
    pollScriptOutput(provider.id);
    scriptOutputPollTimer = startRefreshPoll(async () => {
      await pollScriptOutput(provider.id);
      if (alsoRefreshState) await refresh();
    }, "activityRefreshMs");
    await run;
    await pollScriptOutput(provider.id);
    if (alsoRefreshState) await refresh();
  } catch (error) {
    await pollScriptOutput(provider.id);
    const box = $("#scriptOutputBox");
    const prior = box.textContent && box.textContent !== "Starting…" ? `${box.textContent}\n\n` : "";
    box.textContent = `${prior}[failed: ${error.message || error}]`;
    return;
  } finally {
    stopScriptOutputPoll();
  }
}

// Import Channels/Events from the All Streams bulk bar — same backend action
// as the provider settings dialog's buttons. There's no dialog open here, so
// it renders the script's full output into its own live-scrolling terminal
// (#streamsGridImportOutput) below the bar, so when channels don't load you can
// read the script's actual output/error instead of guessing. A one-line status
// (#streamsGridImportStatus) summarises above it. Polling stops once the script
// reports it exited.
let gridImportPollTimer = null;

// The status line and terminal under the bulk bar used to stay on screen for
// good once shown. The "Hide terminal" button in the bar puts them away (and
// brings them back); while hidden, a running script keeps filling them but
// doesn't pop them open again. A new run or a new failure shows them.
let gridImportHidden = false;
function setGridImportHidden(hidden) {
  gridImportHidden = hidden;
  const button = $("#gridImportTerminalBtn");
  let any = false;
  for (const el of [$("#streamsGridImportStatus"), $("#streamsGridImportOutput")]) {
    if (el.textContent) any = true;
    el.classList.toggle("hidden", hidden || !el.textContent);
  }
  button.classList.toggle("hidden", !any);
  button.innerHTML = `<span data-icon="logs"></span>${hidden ? "Show" : "Hide"} terminal`;
  applyIcons(button);
}

async function pollGridImportStatus(providerId) {
  const status = $("#streamsGridImportStatus");
  const term = $("#streamsGridImportOutput");
  try {
    const result = await request(`/api/logs?streamId=${encodeURIComponent("script:" + providerId)}&limit=500`);
    const entries = result.entries || [];
    // Full transcript, oldest→newest, into the terminal — same rendering as
    // the provider dialog's terminal (don't rewrite the DOM when unchanged, so
    // a selection/scroll survives; only auto-scroll if already at the bottom).
    const text = scriptTranscriptText(entries) || "(no output yet)";
    if (term.textContent !== text) {
      const wasAtBottom = term.scrollHeight - term.scrollTop - term.clientHeight < 20;
      term.textContent = text;
      if (wasAtBottom) term.scrollTop = term.scrollHeight;
    }
    const latest = entries[0];
    if (latest) status.textContent = latest.message || latest.event;
  } catch (error) {
    status.textContent = `Couldn't check import status: ${error.message || error}`;
  }
  setGridImportHidden(gridImportHidden);
}

async function runProviderScriptForGrid(action) {
  const provider = state.providers.find((p) => p.id === streamsGridProviderId);
  if (!provider) { alert("Filter All Streams to a single provider first."); return; }
  if (!provider.scriptPath) { alert("This provider has no script configured — set one in Provider settings."); return; }
  const status = $("#streamsGridImportStatus");
  const term = $("#streamsGridImportOutput");
  status.textContent = `Starting ${action}…`;
  term.textContent = "Starting…";
  setGridImportHidden(false);
  try {
    // Keep the terminal moving while the long-running request is in flight.
    // Waiting first made even line-streamed server logs appear only at exit.
    stopRefreshPoll(gridImportPollTimer);
    const run = request(`/api/providers/${provider.id}/script/${action}`, { method: "POST", body: "{}" });
    pollGridImportStatus(provider.id);
    gridImportPollTimer = startRefreshPoll(async () => {
      await pollGridImportStatus(provider.id);
      await refresh();
    }, "activityRefreshMs");
    await run;
    await pollGridImportStatus(provider.id);
    await refresh();
  } catch (error) {
    status.textContent = `Couldn't start ${action}: ${error.message || error}`;
    const prior = term.textContent && term.textContent !== "Starting…" ? `${term.textContent}\n\n` : "";
    term.textContent = `${prior}[failed: ${error.message || error}]`;
    setGridImportHidden(false);
    return;
  } finally {
    stopRefreshPoll(gridImportPollTimer);
    gridImportPollTimer = null;
  }
}

// The server supplies labels, bounds and support status from the same schema
// that validates saved values. Rebuild only when opening, never during polling,
// so a background state refresh cannot overwrite an in-progress edit.
function renderProviderOptions(provider) {
  const container = $("#providerOptionsFields");
  container.replaceChildren();
  const groups = new Map();
  for (const field of state.providerOptionFields || []) {
    if (!groups.has(field.group)) {
      const group = document.createElement("fieldset");
      group.className = "provider-options-group";
      const legend = document.createElement("legend");
      legend.textContent = field.group;
      const grid = document.createElement("div");
      grid.className = "provider-options-grid";
      group.append(legend, grid);
      container.append(group);
      groups.set(field.group, grid);
    }
    const label = document.createElement("label");
    const input = document.createElement(field.type === "select" ? "select" : "input");
    input.name = `providerOption_${field.name}`;
    input.dataset.providerOption = field.name;
    if (field.type !== "select") input.type = field.type;
    const value = provider.options?.[field.name] ?? field.default;
    if (field.type === "select") {
      for (const choice of field.choices || []) input.append(new Option(choice.label, choice.value));
      input.value = value ?? "";
      label.append(document.createTextNode(field.label), input);
      if (field.name === "importInputMode") {
        const apply = document.createElement("button");
        apply.type = "button";
        apply.className = "ghost";
        apply.textContent = `Apply to all ${provider.streams.length} existing stream(s) now`;
        apply.addEventListener("click", () => applyInputModeToAllStreams(input.value || "internal"));
        label.append(apply);
      }
    } else if (field.type === "checkbox") {
      label.className = "check";
      input.checked = Boolean(value);
      label.append(input, document.createTextNode(field.label));
      if (field.name === "importOnDemand") {
        const apply = document.createElement("button");
        apply.type = "button";
        apply.className = "ghost";
        apply.textContent = `Apply to all ${provider.streams.length} existing stream(s) now`;
        apply.addEventListener("click", (event) => { event.preventDefault(); applyOnDemandToAllStreams(input.checked); });
        label.append(apply);
      }
    } else {
      label.append(document.createTextNode(field.label), input);
      input.value = value;
      if (field.type === "number") {
        input.min = field.min;
        input.max = field.max;
        input.step = "1";
        input.required = true;
        if (field.name === "importParallelDownloads") {
          const apply = document.createElement("button");
          apply.type = "button";
          apply.className = "ghost";
          apply.textContent = `Apply to all ${provider.streams.length} existing stream(s) now`;
          apply.addEventListener("click", () => applyParallelDownloadsToAllStreams(Number(input.value) || 6));
          label.append(apply);
        }
        if (field.name === "outputFragmentsCount") {
          input.addEventListener("input", () => {
            input.setCustomValidity([1, 2].includes(Number(input.value)) ? "Use 0 or a whole number from 3 to 240." : "");
          });
        }
      } else {
        input.maxLength = field.max;
        input.autocomplete = "off";
        input.spellcheck = false;
      }
    }
    if (field.inactive) {
      label.classList.add("provider-option-inactive");
      const badge = document.createElement("span");
      badge.className = "inactive-badge";
      badge.textContent = "inactive";
      label.append(badge);
    }
    const hint = document.createElement("span");
    hint.className = "field-hint";
    hint.id = `providerOptionHint_${field.name}`;
    hint.textContent = [field.hint, field.inactive].filter(Boolean).join(" ");
    input.setAttribute("aria-describedby", hint.id);
    label.append(hint);
    groups.get(field.group).append(label);
  }
}

function readProviderOptions() {
  return Object.fromEntries(Array.from($("#providerOptionsFields").querySelectorAll("[data-provider-option]"), (input) => [
    input.dataset.providerOption,
    input.type === "checkbox" ? input.checked : input.type === "number" ? Number(input.value) : input.value.trim(),
  ]));
}

function providerProbeHeaders(specific) {
  const provider = selectedProvider();
  const headers = [provider?.headers || "", specific || ""].filter(Boolean).join("\n");
  const dedicated = [["User-Agent", provider?.options?.userAgent], ["X-Forwarded-For", provider?.options?.xForwardedFor]];
  return [...dedicated.filter(([name, value]) => value && !headers.split(/\r?\n/).some((line) => line.split(":", 1)[0].trim().toLowerCase() === name.toLowerCase()))
    .map(([name, value]) => `${name}: ${value}`), headers].filter(Boolean).join("\n");
}

function openProviderSettingsDialog() {
  const form = $("#providerSettingsForm");
  const provider = selectedProvider();
  if (!provider) return;
  renderProviderOptions(provider);
  form.elements.name.value = provider.name || "";
  form.elements.proxy.value = provider.proxy || "";
  form.elements.errorWebhookUrl.value = provider.errorWebhookUrl || "";
  form.elements.headers.value = provider.headers || "";
  form.elements.downloader.value = provider.downloader || "native";
  form.elements.downloaderParams.value = provider.downloaderParams || "";
  form.elements.forceIpv6.checked = Boolean(provider.forceIpv6);
  form.elements.rotateProxies.checked = Boolean(provider.rotateProxies);
  form.elements.segmentUrlParams.value = provider.segmentUrlParams || "";
  form.elements.inheritUrlParams.checked = Boolean(provider.inheritUrlParams);
  form.elements.scriptPath.value = provider.scriptPath || "";
  form.elements.scriptBind.value = provider.scriptBind || "";
  form.elements.scriptDoh.value = provider.scriptDoh || "";
  form.elements.scriptWorker.value = provider.scriptWorker || "";
  form.elements.accountSelectionMode.value = provider.accountSelectionMode || "fixed";
  renderScriptActions($("#providerScriptActions"), provider.scriptActions || []);
  $("#providerSessionDir").textContent = provider.scriptSessionDir || "—";
  scriptAccountsDraft = (provider.scriptAccounts || []).map((a) => ({ ...a }));
  activeScriptAccountIdDraft = provider.activeScriptAccountId || scriptAccountsDraft[0]?.id || "";
  renderScriptAccountsList();
  $("#newScriptAccountUsername").value = "";
  $("#newScriptAccountPassword").value = "";
  stopScriptOutputPoll();
  $("#scriptOutputBox").classList.add("hidden");
  $("#scriptOutputBox").textContent = "";
  updateScriptOutputToggleLabel();
  updateSegmentUrlParamsVisibility();
  $("#providerSettingsDialog").showModal();
  startProxyStatusPoll(provider.id);
}

// MARK: - Proxy connections and live traffic
//
// Both views poll while their dialog is open and stop when it closes. Proxies
// arrive as host:port only — the server never sends their credentials.

let proxyStatusTimer = null;

function proxyStatusText(entry) {
  if (entry.status === "skipped") return `skipped, back in ${entry.skippedFor}s${entry.failuresInRow > 1 ? ` (${entry.failuresInRow} failures in a row)` : ""}`;
  if (entry.status === "rechecking") return "rechecking";
  if (entry.status === "unchecked") return "—";
  return "healthy";
}

function proxyOpenText(entry) {
  if (entry.open === null || entry.open === undefined) return "n/a";
  return entry.limit ? `${entry.open} / ${entry.limit}` : String(entry.open);
}

// Open at or over the limit is the moment a proxy plan starts refusing.
function proxyOpenClass(entry) {
  if (!entry.limit || entry.open === null || entry.open === undefined) return "";
  return entry.open >= entry.limit ? "proxy-full" : entry.open >= entry.limit - 1 ? "proxy-near" : "";
}

async function refreshProxyStatus(providerId) {
  try {
    const data = await request(`/api/providers/${encodeURIComponent(providerId)}/proxies`);
    const body = $("#proxyStatusBody");
    body.innerHTML = (data.proxies || []).map((p) => `
      <tr>
        <td>${escapeHtml(p.proxy)}</td>
        <td class="${proxyOpenClass(p)}">${escapeHtml(proxyOpenText(p))}</td>
        <td>${p.inUse ?? 0}</td>
        <td>${escapeHtml(proxyStatusText(p))}</td>
      </tr>`).join("");
    $("#proxyStatusEmpty").classList.toggle("hidden", (data.proxies || []).length > 0);
  } catch {
    // A failed refresh leaves the last table up; the next tick tries again.
  }
}

function startProxyStatusPoll(providerId) {
  stopProxyStatusPoll();
  $("#proxyStatusBody").innerHTML = "";
  refreshProxyStatus(providerId);
  proxyStatusTimer = setInterval(() => refreshProxyStatus(providerId), 2000);
}

function stopProxyStatusPoll() {
  if (proxyStatusTimer) clearInterval(proxyStatusTimer);
  proxyStatusTimer = null;
}

// --- Server view: every proxy, measured ---------------------------------------

let proxiesTimer = null;
let lastProxies = [];

// Streams one proxy can carry at `mbps` each, with 25% headroom. Bounded by
// total speed, and by connections: a stream needs enough parallel downloads to
// reach its bitrate at this proxy's one-connection speed, plus one for audio
// and the manifest.
function proxyCapacity(p, mbps) {
  if (!p.totalMbps) return null;
  const need = mbps * 1.25;
  const bySpeed = Math.floor(p.totalMbps / need);
  const perConnection = p.singleMbps || p.totalMbps / (p.parallel || 8);
  const perStream = Math.ceil(need / Math.max(perConnection, 0.01)) + 1;
  const byConnections = p.connectionsCapped ? Math.floor(p.connections / perStream) : Infinity;
  return {
    streams: Math.min(bySpeed, byConnections),
    limit: byConnections < bySpeed ? "connections" : "speed",
    perStream,
  };
}

function formatMbps(value) {
  return value === undefined || value === null ? "—" : `${Number(value).toFixed(value < 10 ? 1 : 0)} Mbps`;
}

function proxyQualityMbps() {
  return Number($("#proxyQuality").value) || 3;
}

// "BR" -> "🇧🇷 Brazil".
function countryName(code) {
  if (!/^[A-Za-z]{2}$/.test(code || "")) return code || "";
  const cc = code.toUpperCase();
  const flag = String.fromCodePoint(...[...cc].map((ch) => 0x1f1e6 + ch.charCodeAt(0) - 65));
  let name = cc;
  try { name = new Intl.DisplayNames(["en"], { type: "region" }).of(cc) || cc; } catch {}
  return `${flag} ${name}`;
}

const placeText = (country, city) => [countryName(country), city].filter(Boolean).join(" · ");

const proxyCheckMark = (c) => (c.state === "ok" ? "✓" : c.state === "failed" ? "✗" : "…");
const proxyCheckClass = (c) => (c.state === "ok" ? "proxy-check-ok" : c.state === "failed" ? "proxy-failed" : "proxy-pending");

// One badge per provider checked through this proxy: ✓ works, ✗ does not.
function proxyCheckBadges(p) {
  const checks = p.providerChecks || [];
  if (!checks.length) return `<span class="field-hint">not checked</span>`;
  return checks.map((c) => `<span class="proxy-badge ${proxyCheckClass(c)}" title="${escapeAttr(`checked with ${c.stream || "a stream"}`)}">${proxyCheckMark(c)} ${escapeHtml(c.provider || "")}</span>`).join("");
}

function proxyRow(p, mbps) {
  const usedBy = (p.usedBy || []).length ? p.usedBy.map(escapeHtml).join("<br>") : `<span class="field-hint">tested by hand</span>`;
  const forget = (p.usedBy || []).length ? "" : `<button type="button" class="ghost" data-proxy-forget="${escapeAttr(p.id)}">Forget</button>`;
  const actions = `<td class="proxy-actions">${p.state === "testing" || p.state === "queued" ? "" : `<button type="button" class="ghost" data-proxy-retest="${escapeAttr(p.id)}">Retest</button>`}${forget}</td>`;
  const head = `<td>${escapeHtml(p.label || "")}</td><td>${usedBy}</td><td>${proxyCheckBadges(p)}</td>`;
  const pending = p.state === "testing" ? "Testing… takes two to three minutes" : p.state === "queued" ? "Waiting for another test to finish" : "";
  // A re-test keeps the previous numbers until the new ones land.
  if (pending && !p.testedAt) return `<tr data-proxy-id="${escapeAttr(p.id)}">${head}<td colspan="6" class="proxy-pending">${pending}</td>${actions}</tr>`;
  const server = p.proxyCountry ? `<br><span class="field-hint">proxy server in ${escapeHtml(placeText(p.proxyCountry, p.proxyCity))}</span>` : "";
  if (p.state === "failed") return `<tr data-proxy-id="${escapeAttr(p.id)}">${head}<td colspan="6"><span class="proxy-failed">Test failed: ${escapeHtml(p.error || "unknown error")}</span>${server}</td>${actions}</tr>`;
  const exit = [p.exitIp, placeText(p.country, p.city), p.isp].filter(Boolean).map(escapeHtml).join("<br>");
  const connections = p.connections === undefined ? "—"
    : p.connectionsCapped ? `${p.connections}` : `${p.connections}+`;
  const connectionsTitle = p.connectionsCapped
    ? `Refused connection ${p.connections + 1}: ${p.connectionsStop || ""}${p.connectionsInUse ? ` (${p.connectionsInUse} were already in use by streams)` : ""}`
    : "Never refused — the test stops at 200";
  const cap = proxyCapacity(p, mbps);
  const streams = cap
    ? `<strong>${cap.streams}</strong> <span class="field-hint">${cap.limit === "connections" ? "connection-bound" : "speed-bound"}</span>`
    : `<span class="proxy-failed">${escapeHtml(p.speedError || "no speed measured")}</span>`;
  const streamsTitle = cap ? `${cap.perStream} connections per stream at this proxy's one-connection speed` : "";
  const tested = p.testedAt ? `tested ${formatAgo(Date.now() / 1000 - p.testedAt)}` : "";
  return `<tr data-proxy-id="${escapeAttr(p.id)}">${head}
    <td>${exit || "—"}</td>
    <td>${p.firstByteMs !== undefined ? formatMs(p.firstByteMs) : "—"}</td>
    <td>${formatMbps(p.singleMbps)}</td>
    <td title="${p.parallel || 8} connections at once">${formatMbps(p.totalMbps)}</td>
    <td title="${escapeAttr(connectionsTitle)}">${connections}</td>
    <td title="${escapeAttr(streamsTitle)}">${streams}${pending ? `<br><span class="proxy-pending">${pending}</span>` : tested ? `<br><span class="field-hint">${tested}</span>` : ""}</td>
    ${actions}</tr>`;
}

function renderProxies() {
  const mbps = proxyQualityMbps();
  $("#proxiesTableBody").innerHTML = lastProxies.map((p) => proxyRow(p, mbps)).join("");
  $("#proxiesEmpty").classList.toggle("hidden", lastProxies.length > 0);
  // Only proxies streams actually use count toward the server's total.
  const used = lastProxies.filter((p) => (p.usedBy || []).length && p.totalMbps);
  const quality = $("#proxyQuality").selectedOptions[0]?.textContent.split(" ")[0] || "";
  $("#proxiesSummary").textContent = used.length
    ? `Across ${used.length} measured proxies in use: ${formatMbps(used.reduce((n, p) => n + p.totalMbps, 0))} total, `
      + `${used.reduce((n, p) => n + (p.connections || 0), 0)}${used.some((p) => !p.connectionsCapped) ? "+" : ""} connections, `
      + `about ${used.reduce((n, p) => n + (proxyCapacity(p, mbps)?.streams || 0), 0)} streams at ${quality}.`
    : "";
}

async function refreshProxies() {
  try {
    lastProxies = (await request("/api/proxies")).proxies || [];
    renderProxies();
    refreshProxyDialog();
  } catch {
    // A failed refresh leaves the last table up; the next tick tries again.
  }
}

function startProxiesPoll() {
  stopProxiesPoll();
  refreshProxies();
  proxiesTimer = setInterval(refreshProxies, 3000);
}

function stopProxiesPoll() {
  if (proxiesTimer) clearInterval(proxiesTimer);
  proxiesTimer = null;
}

async function proxyAction(path, body, okText) {
  try {
    await request(path, { method: "POST", body: JSON.stringify(body) });
    if (okText) showToast(okText);
    refreshProxies();
  } catch (error) {
    showToast(error.message, "error");
  }
}

$("#proxyTestForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const input = $("#proxyTestInput");
  const proxy = input.value.trim();
  if (!proxy) return;
  await proxyAction("/api/proxies/test", { proxy }, "Proxy test started — results in two to three minutes.");
  input.value = "";
});

$("#proxiesTableBody").addEventListener("click", (event) => {
  const retest = event.target.closest("[data-proxy-retest]");
  const forget = event.target.closest("[data-proxy-forget]");
  if (retest) proxyAction("/api/proxies/test", { id: retest.dataset.proxyRetest }, "Proxy test queued.");
  else if (forget) proxyAction("/api/proxies/forget", { id: forget.dataset.proxyForget });
  else {
    const row = event.target.closest("tr[data-proxy-id]");
    if (row) openProxyDialog(row.dataset.proxyId);
  }
});

// --- One proxy's card: every measurement, its streams, and their quality -------

let proxyDialogId = null;

const videoRepLabel = (rep) => [rep.height ? `${rep.height}p` : rep.id, rep.bandwidth ? formatMbps(rep.bandwidth / 1e6) : ""].filter(Boolean).join(" · ");

// What a stream pulls: its chosen video, else the highest (what auto picks).
function streamVideoRep(stream) {
  const reps = stream.videoReps || [];
  return reps.find((r) => r.id === stream.video) || reps.reduce((best, r) => (!best || r.bandwidth > best.bandwidth ? r : best), null);
}

function proxyDialogHtml(p) {
  const mbps = proxyQualityMbps();
  const streams = p.streams || [];
  const fact = (label, value) => `<div><dt>${label}</dt><dd>${value || "—"}</dd></div>`;
  const cap = proxyCapacity(p, mbps);
  const connections = p.connections === undefined ? "" : p.connectionsCapped ? `${p.connections}` : `${p.connections}+`;
  const banner = p.state === "failed"
    ? `<div class="proxy-banner proxy-banner-bad">Test failed: ${escapeHtml(p.error || "unknown error")}</div>`
    : p.state === "testing" ? `<div class="proxy-banner proxy-pending">Testing… takes two to three minutes</div>`
    : p.state === "queued" ? `<div class="proxy-banner proxy-pending">Waiting for another test to finish</div>` : "";
  const place = (country, city, isp, ip) => [placeText(country, city), isp, ip].filter(Boolean).map(escapeHtml).join("<br>");
  const where = [
    fact("Proxy server", place(p.proxyCountry, p.proxyCity, p.proxyIsp, p.proxyIp) || (p.testedAt ? "" : "known after the first test")),
    fact("Exits to the internet from", place(p.country, p.city, p.isp, p.exitIp)
      || (p.state === "failed" ? "unknown — no request got through" : "")),
    fact("Last tested", p.testedAt ? formatAgo(Date.now() / 1000 - p.testedAt) : ""),
    fact("Used by", (p.usedBy || []).length ? p.usedBy.map(escapeHtml).join("<br>") : "tested by hand"),
  ].join("");
  const measured = p.firstByteMs !== undefined || p.totalMbps !== undefined || connections;
  const speed = !measured ? "" : `<h4>Speed and capacity</h4><dl class="proxy-facts">${[
    fact("First byte", p.firstByteMs !== undefined ? formatMs(p.firstByteMs) : ""),
    fact("1 connection", p.singleMbps !== undefined ? formatMbps(p.singleMbps) : ""),
    fact(`Total speed (${p.parallel || 8} connections)`, p.totalMbps !== undefined ? formatMbps(p.totalMbps) : ""),
    fact("Connections accepted", connections ? escapeHtml(connections) + (p.connectionsCapped ? "" : " (never refused)") : ""),
    fact("Capacity", cap ? `${cap.streams} streams at ${formatMbps(mbps)} (${cap.limit}-bound, ${cap.perStream} connections each)` : escapeHtml(p.speedError || "")),
  ].join("")}</dl>`;
  const facts = `${banner}<h4>Location</h4><dl class="proxy-facts">${where}</dl>${speed}`;
  const running = streams.filter((s) => s.running);
  const demand = running.reduce((n, s) => n + (streamVideoRep(s)?.bandwidth || 0) / 1e6, 0);
  const load = !streams.length ? ""
    : `<div class="proxy-load">${running.length} of ${streams.length} streams running, pulling about ${formatMbps(demand)} of video${p.totalMbps ? ` from ${formatMbps(p.totalMbps)} available` : ""}.</div>`;
  const heights = [...new Set(streams.flatMap((s) => (s.videoReps || []).map((r) => r.height)).filter(Boolean))].sort((a, b) => b - a);
  const bulk = heights.length ? `<div class="proxy-quality-bar"><span>Set every stream here to</span>
      <select id="proxyDialogBulk">${heights.map((h) => `<option value="${h}">${h}p</option>`).join("")}</select>
      <button type="button" data-proxy-bulk>Apply</button>
      <span class="field-hint">Streams without that height keep their quality. Running streams restart their video now.</span></div>` : "";
  const rows = streams.map((s) => {
    const reps = [...(s.videoReps || [])].sort((a, b) => b.bandwidth - a.bandwidth);
    const options = (s.video ? "" : `<option value="" selected disabled>Auto (${reps[0] ? videoRepLabel(reps[0]) : "highest"})</option>`)
      + reps.map((r) => `<option value="${escapeAttr(r.id)}"${r.id === s.video ? " selected" : ""}>${escapeHtml(videoRepLabel(r))}</option>`).join("");
    const select = reps.length ? `<select data-stream-quality="${escapeAttr(s.id)}">${options}</select>` : `<span class="field-hint">no qualities detected — open the stream and detect</span>`;
    return `<tr><td>${escapeHtml(s.name)}</td><td>${escapeHtml(s.provider)}${s.ownProxy ? "" : ` <span class="field-hint">(provider proxy)</span>`}</td><td>${s.running ? "running" : "stopped"}</td><td>${select}</td></tr>`;
  }).join("");
  const table = streams.length ? `<h4>Streams on this proxy</h4>${bulk}
    <div class="connections-table-wrap"><table class="connections-table"><thead><tr><th>Stream</th><th>Provider</th><th>Status</th><th>Video quality</th></tr></thead><tbody>${rows}</tbody></table></div>`
    : `<p class="field-hint">No stream goes through this proxy.</p>`;
  const buttons = `<div class="proxy-quality-bar">${p.state === "testing" || p.state === "queued" ? "" : `<button type="button" class="ghost" data-proxy-retest="${escapeAttr(p.id)}">Retest</button>`}${(p.usedBy || []).length ? "" : `<button type="button" class="ghost" data-proxy-forget="${escapeAttr(p.id)}">Forget</button>`}</div>`;
  return `${facts}${load}${buttons}${proxyChecksHtml(p)}${table}`;
}

// Which stream each proxy's provider check runs with, kept across refreshes.
const proxyCheckChoice = {};

// Streams a check can use, grouped by provider; streams on this proxy first.
function proxyCheckOptions(p) {
  const onProxy = new Set((p.streams || []).map((s) => s.id));
  const providers = (state?.providers || []).filter((pr) => (pr.streams || []).length);
  const chosen = proxyCheckChoice[p.id]
    || (p.streams || [])[0]?.id
    || providers.find((pr) => pr.scriptPath)?.streams[0]?.id || providers[0]?.streams[0]?.id || "";
  proxyCheckChoice[p.id] = chosen;
  return providers.map((pr) => {
    const streams = [...pr.streams].sort((a, b) => onProxy.has(b.id) - onProxy.has(a.id));
    return `<optgroup label="${escapeAttr(`${pr.name}${pr.scriptPath ? "" : " (no script)"}`)}">${streams.map((s) =>
      `<option value="${escapeAttr(s.id)}"${s.id === chosen ? " selected" : ""}>${escapeHtml(s.name)}${onProxy.has(s.id) ? " — on this proxy" : ""}</option>`).join("")}</optgroup>`;
  }).join("");
}

function proxyChecksHtml(p) {
  const checks = p.providerChecks || [];
  const options = proxyCheckOptions(p);
  const form = !options ? `<p class="field-hint">Add a stream to a provider to check it through this proxy.</p>`
    : `<div class="proxy-quality-bar"><select id="proxyCheckStream" aria-label="Stream to check with">${options}</select>
      <button type="button" data-proxy-check>Check provider</button></div>
      <p class="field-hint">Runs the stream's provider script through only this proxy — its manifest action, the manifest fetch, then its cdm action with no saved keys — without changing the stream. Takes up to a minute or two.</p>`;
  const rows = checks.map((c) => {
    const steps = c.state === "running" ? `<span class="proxy-pending">Checking…</span>`
      : `<div class="proxy-check-steps">${(c.steps || []).map((step) =>
        `<div class="${step.state === "ok" ? "proxy-check-ok" : step.state === "failed" ? "proxy-failed" : "proxy-check-skip"}">${step.state === "ok" ? "✓" : step.state === "failed" ? "✗" : "–"} ${escapeHtml(step.name)}: ${escapeHtml(step.detail || "")}</div>`).join("")}</div>`;
    const when = c.checkedAt ? formatAgo(Date.now() / 1000 - c.checkedAt) : "";
    return `<tr><td><span class="${proxyCheckClass(c)}">${proxyCheckMark(c)}</span> ${escapeHtml(c.provider || "")}<br><span class="field-hint">${escapeHtml(c.stream || "")}</span></td><td>${steps}</td><td>${when}</td></tr>`;
  }).join("");
  const table = checks.length ? `<div class="connections-table-wrap"><table class="connections-table"><thead><tr><th>Provider</th><th>Script · manifest · keys</th><th>Checked</th></tr></thead><tbody>${rows}</tbody></table></div>` : "";
  return `<h4>Does the provider work through it?</h4>${form}${table}`;
}

function refreshProxyDialog() {
  const dialog = $("#proxyDialog");
  if (!dialog.open) return;
  const p = lastProxies.find((x) => x.id === proxyDialogId);
  if (!p) { dialog.close(); return; }
  // Leave the card alone while a menu inside it is open or being used.
  if (dialog.contains(document.activeElement) && document.activeElement.tagName === "SELECT") return;
  $("#proxyDialogTitle").textContent = p.label || "Proxy";
  $("#proxyDialogBody").innerHTML = proxyDialogHtml(p);
}

function openProxyDialog(id) {
  proxyDialogId = id;
  $("#proxyDialog").showModal();
  refreshProxyDialog();
}

async function setStreamVideoQuality(streamId, rep) {
  try {
    state = await request("/api/streams/bulk", { method: "POST", body: JSON.stringify({ action: "set", ids: [streamId], fields: { videoRepresentation: rep } }) });
    render();
    showToast("Video quality changed");
  } catch (error) {
    showToast(`Couldn't change the quality: ${error.message || error}`, "error");
  }
  await refreshProxies();
}

$("#proxyDialogBody").addEventListener("change", (event) => {
  if (event.target.id === "proxyCheckStream" && proxyDialogId) proxyCheckChoice[proxyDialogId] = event.target.value;
  const select = event.target.closest("[data-stream-quality]");
  if (select && select.value) setStreamVideoQuality(select.dataset.streamQuality, select.value);
});

$("#proxyDialogBody").addEventListener("click", async (event) => {
  const retest = event.target.closest("[data-proxy-retest]");
  const forget = event.target.closest("[data-proxy-forget]");
  if (retest) proxyAction("/api/proxies/test", { id: retest.dataset.proxyRetest }, "Proxy test queued.");
  if (forget) { await proxyAction("/api/proxies/forget", { id: forget.dataset.proxyForget }); $("#proxyDialog").close(); }
  if (event.target.closest("[data-proxy-check]") && proxyDialogId) {
    proxyAction("/api/proxies/check", { id: proxyDialogId, streamId: $("#proxyCheckStream").value }, "Provider check started.");
  }
  if (!event.target.closest("[data-proxy-bulk]")) return;
  const p = lastProxies.find((x) => x.id === proxyDialogId);
  const height = Number($("#proxyDialogBulk").value);
  const targets = (p?.streams || []).map((s) => ({ s, rep: (s.videoReps || []).find((r) => r.height === height) })).filter((t) => t.rep && t.rep.id !== t.s.video);
  if (!targets.length) { showToast(`No stream here needs changing to ${height}p`); return; }
  if (!confirm(`Switch ${targets.length} stream(s) to ${height}p? Running ones restart their video now.`)) return;
  for (const t of targets) await setStreamVideoQuality(t.s.id, t.rep.id);
});

$("#closeProxyDialogBtn").addEventListener("click", () => $("#proxyDialog").close());
$("#proxyDialog").addEventListener("close", () => { proxyDialogId = null; });

try {
  const savedQuality = localStorage.getItem("restreamair-proxy-quality");
  if (savedQuality && [...$("#proxyQuality").options].some((o) => o.value === savedQuality)) $("#proxyQuality").value = savedQuality;
} catch {}
$("#proxyQuality").addEventListener("change", () => {
  try { localStorage.setItem("restreamair-proxy-quality", $("#proxyQuality").value); } catch {}
  renderProxies();
  refreshProxyDialog();
});

let trafficTimer = null;
let trafficStreamId = null;

function formatAgo(seconds) {
  const s = Math.max(0, Math.round(Number(seconds) || 0));
  return s < 60 ? `${s}s ago` : `${Math.floor(s / 60)}m ${s % 60}s ago`;
}

function formatMs(ms) {
  const value = Number(ms) || 0;
  return value >= 1000 ? `${(value / 1000).toFixed(1)} s` : `${Math.round(value)} ms`;
}

function renderTraffic(data) {
  $("#trafficTitle").textContent = `Live traffic · ${data.name || ""}`;
  $("#trafficSummary").innerHTML = `
    <span title="Downloaded from the origin over the last 10 s">↓ ${formatBytesPerSecond(data.bytesPerSecond)}</span>
    <span>${data.requestsPerMinute ?? 0} requests / min</span>
    <span class="${data.errorsPerMinute ? "traffic-bad" : ""}">${data.errorsPerMinute ?? 0} errors / min</span>
    ${data.proxyStatus?.limit ? `<span>limit ${data.proxyStatus.limit} connections per proxy</span>` : ""}`;
  // Every proxy the channel can use, merged with what this channel sent
  // through it — a proxy it has not touched yet still shows its open count.
  const status = new Map((data.proxyStatus?.proxies || []).map((p) => [p.proxy, p]));
  const used = new Map((data.proxies || []).map((p) => [p.proxy, p]));
  const names = [...new Set([...status.keys(), ...used.keys()])];
  $("#trafficProxiesBody").innerHTML = names.map((name) => {
    const s = status.get(name) || {};
    const u = used.get(name) || {};
    const lastError = u.lastError ? `last error ${formatAgo(u.lastErrorAgo)}: ${u.lastError}` : "";
    return `
      <tr>
        <td>${escapeHtml(name)}</td>
        <td class="${proxyOpenClass(s)}">${escapeHtml(s.proxy ? proxyOpenText(s) : "—")}</td>
        <td>${u.inUse ?? 0}</td>
        <td>${u.requests ?? 0}</td>
        <td class="${u.errors ? "traffic-bad" : ""}" title="${escapeAttr(lastError)}">${u.errors ?? 0}</td>
        <td>${u.requests ? formatMs(u.avgMs) : "—"}</td>
        <td>${formatBytes(u.bytes)}</td>
        <td>${escapeHtml(s.proxy ? proxyStatusText(s) : "—")}</td>
      </tr>`;
  }).join("");
  const recent = data.recent || [];
  $("#trafficRequestsBody").innerHTML = recent.map((r) => {
    const speed = r.ok && r.ms > 0 && r.bytes > 0 ? formatBytesPerSecond((r.bytes * 1000) / r.ms) : "—";
    return `
      <tr class="${r.ok ? "" : "traffic-failed"}">
        <td>${formatAgo(r.ago)}</td>
        <td>${escapeHtml(r.kind)}</td>
        <td>${escapeHtml(r.proxy)}</td>
        <td title="${escapeAttr(r.host)}">${escapeHtml(r.name || r.host)}</td>
        <td title="${escapeAttr(r.error || "")}">${r.ok ? r.status : escapeHtml(r.error ? `failed: ${r.error}` : "failed")}</td>
        <td>${r.ok ? formatBytes(r.bytes) : "—"}</td>
        <td>${formatMs(r.ms)}</td>
        <td>${speed}</td>
      </tr>`;
  }).join("");
  $("#trafficEmpty").classList.toggle("hidden", recent.length > 0);
}

async function refreshTraffic() {
  if (!trafficStreamId) return;
  try {
    renderTraffic(await request(`/api/streams/${encodeURIComponent(trafficStreamId)}/traffic`));
  } catch {
    // Keep the last view; the next tick retries.
  }
}

function openTrafficDialog(streamId) {
  trafficStreamId = streamId;
  const stream = findStreamById(streamId);
  $("#trafficTitle").textContent = `Live traffic · ${stream?.name || ""}`;
  $("#trafficProxiesBody").innerHTML = "";
  $("#trafficRequestsBody").innerHTML = "";
  $("#trafficSummary").innerHTML = "";
  $("#trafficEmpty").classList.add("hidden");
  $("#trafficDialog").showModal();
  refreshTraffic();
  if (trafficTimer) clearInterval(trafficTimer);
  trafficTimer = setInterval(refreshTraffic, 1000);
}

function stopTrafficPoll() {
  if (trafficTimer) clearInterval(trafficTimer);
  trafficTimer = null;
  trafficStreamId = null;
}

// The terminal auto-shows whenever Login/Pair/Load channels/Load events is
// clicked (so you see what just happened without an extra click), but can
// also be shown/hidden by hand at any other time — e.g. to peek at the
// previous run's output, or to tuck it away once you're done reading it.
function updateScriptOutputToggleLabel() {
  const hidden = $("#scriptOutputBox").classList.contains("hidden");
  $("#toggleScriptOutputBtn").innerHTML = `<span data-icon="logs"></span>${hidden ? "Show" : "Hide"} terminal`;
  applyIcons($("#toggleScriptOutputBtn"));
}

async function clearScriptOutput() {
  const provider = selectedProvider();
  if (!provider) return;
  try {
    const params = new URLSearchParams({ streamId: `script:${provider.id}` });
    await request(`/api/logs?${params.toString()}`, { method: "DELETE" });
    $("#scriptOutputBox").textContent = "";
  } catch (error) {
    alert(`Couldn't clear the terminal: ${error.message || error}`);
  }
}

function closeProviderSettingsDialog() {
  if ($("#providerSettingsDialog").open) $("#providerSettingsDialog").close();
}

async function deleteSelectedProvider() {
  const provider = selectedProvider();
  if (!provider) return;
  const streamCount = provider.streams.length;
  const warning = streamCount
    ? `Delete provider "${provider.name}" and all ${streamCount} of its stream${streamCount === 1 ? "" : "s"}? This stops them and cannot be undone.`
    : `Delete provider "${provider.name}"?`;
  if (!confirm(warning)) return;
  try {
    state = await request(`/api/providers/${provider.id}`, { method: "DELETE" });
  } catch (error) {
    // Already gone (deleted from another tab, or a stale card): just resync.
    if (error.status !== 404) { showToast(`Couldn't delete the provider: ${error.message || error}`, "error"); return; }
    state = await request("/api/state");
  }
  selectedProviderId = state.providers[0]?.id || null;
  selectedStreamId = selectedProvider()?.streams[0]?.id || null;
  lastEditorStreamId = null;
  closeProviderSettingsDialog();
  render();
}


// Shared by the form's own submit AND by Login/Pair/Load channels/Load
// events (see runProviderScript) — those all call a backend endpoint that
// reads the *saved* provider from disk, not this open form, so running one
// without saving first used to silently act on stale (often blank) config,
// e.g. "no script configured" right after typing a script path in. One
// save path means that class of bug can't come back by drifting the two
// out of sync again.
async function saveProviderSettings() {
  const provider = selectedProvider();
  if (!provider) throw new Error("No provider selected.");
  const form = $("#providerSettingsForm");
  if (!form.reportValidity()) throw new Error("Check the highlighted provider settings.");
  state = await request(`/api/providers/${provider.id}`, {
    method: "PUT",
    body: JSON.stringify({
      name: form.elements.name.value, logo: provider.logo,
      proxy: form.elements.proxy.value, errorWebhookUrl: form.elements.errorWebhookUrl.value,
      headers: form.elements.headers.value, segmentUrlParams: form.elements.segmentUrlParams.value,
      downloader: form.elements.downloader.value, downloaderParams: form.elements.downloaderParams.value,
      forceIpv6: form.elements.forceIpv6.checked,
      rotateProxies: form.elements.rotateProxies.checked,
      inheritUrlParams: form.elements.inheritUrlParams.checked,
      scriptPath: form.elements.scriptPath.value, scriptBind: form.elements.scriptBind.value,
      scriptDoh: form.elements.scriptDoh.value, scriptWorker: form.elements.scriptWorker.value,
      scriptAccounts: scriptAccountsDraft, activeScriptAccountId: activeScriptAccountIdDraft,
      accountSelectionMode: form.elements.accountSelectionMode.value,
      scriptActions: readScriptActions($("#providerScriptActions")),
      options: readProviderOptions(),
    }),
  });
}

$("#testProviderWebhookBtn").addEventListener("click", async () => {
  const button = $("#testProviderWebhookBtn");
  try {
    button.disabled = true;
    await saveProviderSettings();
    const provider = selectedProvider();
    if (!provider?.errorWebhookUrl) throw new Error("Enter a webhook URL first.");
    await request(`/api/providers/${provider.id}/webhook/test`, { method: "POST", body: "{}" });
    button.textContent = "Test queued";
    setTimeout(() => { button.innerHTML = '<span data-icon="play"></span>Send test notification'; applyIcons(button); }, 1800);
  } catch (error) {
    alert(`Couldn't send webhook test: ${error.message || error}`);
  } finally {
    button.disabled = false;
  }
});

$("#providerSettingsForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  clearTimeout(providerAutosaveTimer);
  try {
    await saveProviderSettings();
  } catch (error) {
    alert(`Couldn't save provider settings: ${error.message || error}`);
    return;
  }
  closeProviderSettingsDialog();
  render();
});

// MARK: - API keys

function renderKeys() {
  const list = $("#keyList");
  const keys = state.apiKeys || [];
  if (!keys.length) {
    list.className = "key-list empty-state";
    list.textContent = "No keys yet — playback is open to anyone on the network.";
    return;
  }
  list.className = "key-list";
  list.innerHTML = "";
  for (const key of keys) {
    const row = document.createElement("div");
    row.className = "key-row";
    row.innerHTML = `
      <div class="key-top">
        <strong>${escapeHtml(key.label)}</strong>
        ${key.api ? '<span class="badge">API</span>' : ""}
        <span class="badge ${key.expired ? "danger-badge" : ""}">${escapeHtml(keyExpiryText(key))}</span>
        <div class="actions">
          <button type="button" class="ghost" data-use-key ${selectedPlaybackKey()?.id === key.id || key.expired ? "disabled" : ""}>${selectedPlaybackKey()?.id === key.id ? "Selected for playback" : key.expired ? "Expired" : "Use this user"}</button>
          <button type="button" class="danger" data-revoke-key><span data-icon="trash"></span>Revoke</button>
        </div>
      </div>
      <div class="field-hint">Xtream server: ${escapeHtml(location.origin)} · Username: ${escapeHtml(key.label)} · Password:</div>
      <div class="key-value">${escapeHtml(key.key)}</div>
      <div class="link-row">
        <input readonly aria-label="${escapeAttr(key.label)} M3U playlist URL" value="${escapeAttr(xtreamPlaylistUrl(key))}">
        <button type="button" class="ghost" data-copy-playlist>Copy M3U URL</button>
      </div>
      <div class="key-meta">${key.requests || 0} requests · ${formatBytes(key.bytes || 0)} · last seen ${key.lastSeenAt ? new Date(key.lastSeenAt).toLocaleString() : "never"}</div>
      <div class="actions key-settings">
        <select data-key-expiry aria-label="Change expiry">
          <option value="">Change expiry…</option>
          <option value="0">Never expires</option>
          <option value="1">1 hour from now</option>
          <option value="24">1 day from now</option>
          <option value="168">7 days from now</option>
          <option value="720">30 days from now</option>
          <option value="2160">90 days from now</option>
          <option value="8760">1 year from now</option>
        </select>
        <label class="inline-check"><input type="checkbox" data-key-api ${key.api ? "checked" : ""}>API access (playlists &amp; events, read-only)</label>
      </div>
    `;
    row.querySelector("[data-key-expiry]").addEventListener("change", (event) => {
      if (event.currentTarget.value === "") return;
      updateKey(key.id, { expiresInHours: Number(event.currentTarget.value) });
    });
    row.querySelector("[data-key-api]").addEventListener("change", (event) => updateKey(key.id, { api: event.currentTarget.checked }));
    row.querySelector("[data-revoke-key]").addEventListener("click", () => revokeKey(key.id));
    row.querySelector("[data-use-key]").addEventListener("click", () => selectPlaybackUser(key.id));
    row.querySelector("[data-copy-playlist]").addEventListener("click", async (event) => {
      const url = xtreamPlaylistUrl(key);
      if (await copyToClipboard(url)) flashButtonCopied(event.currentTarget);
      else window.prompt("Copy the M3U playlist URL:", url);
    });
    list.appendChild(row);
  }
  applyIcons(list);
}

function keyExpiryText(key) {
  if (!key.expiresAt) return "Never expires";
  const at = new Date(key.expiresAt).toLocaleString();
  return key.expired ? `Expired ${at}` : `Expires ${at}`;
}

async function updateKey(id, changes) {
  try { applyKeyList(await request(`/api/keys/${id}`, { method: "PUT", body: JSON.stringify(changes) })); }
  catch (error) { alert(`Couldn't update key: ${error.message || error}`); }
}

async function revokeKey(id) {
  try { applyKeyList(await request(`/api/keys/${id}`, { method: "DELETE" })); }
  catch (error) { alert(`Couldn't revoke key: ${error.message || error}`); }
}

$("#playbackUserSelect").addEventListener("change", (event) => selectPlaybackUser(event.currentTarget.value));

$("#keyForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  try {
    applyKeyList(await request("/api/keys", {
      method: "POST",
      body: JSON.stringify({
        label: form.elements.label.value,
        expiresInHours: Number(form.elements.expiresInHours.value) || 0,
        api: form.elements.api.checked,
      }),
    }), true);
    form.reset();
  } catch (error) { alert(`Couldn't generate key: ${error.message || error}`); }
});

// MARK: - Logs

let logMode = "normal";
let logLevelFilter = "";
let logsPaused = false;
let pendingLogStreamId = null;

// Deep-link from a stream card's Logs button straight into the Logs view,
// pre-filtered to that stream.
function openStreamLogs(streamId) {
  pendingLogStreamId = streamId;
  switchView("logs");
}

const scriptTerminalEvents = new Set(["scriptStart", "scriptCommand", "scriptOutput", "scriptError", "scriptEnd"]);

function isScriptTerminalEntry(entry) {
  // Provider actions use script:<providerId>; automatic playback actions use
  // the real stream id. Both are subprocess transcripts and belong in the
  // same terminal renderer — restricting this to script: made failed
  // manifest/CDM runs explode into hundreds of ordinary red log rows.
  return Boolean(entry.streamId) && scriptTerminalEvents.has(entry.event);
}

// Text-only transcript used by the smaller terminals in Provider settings and
// All Streams. The main Logs view uses the richer per-line renderer below.
function scriptTranscriptText(entries) {
  return entries.slice().reverse().map((entry) => {
    if (entry.event === "scriptStart") return `[started ${entry.message || "script"}]`;
    if (entry.event === "scriptCommand") return `$ ${entry.message || ""}`;
    if (entry.event === "scriptEnd") return `[process exited with code ${entry.status ?? 0}]`;
    if (entry.event === "scriptImport") return `[${entry.message || "import"}]`;
    return entry.message || entry.event;
  }).join("\n");
}

// Entries arrive newest-first. Script records can be separated by unrelated
// stream activity while the command runs, so adjacency is not a reliable run
// boundary. Build one terminal per stream/run, from scriptEnd back through
// scriptStart, and leave ordinary log rows in their original timeline order.
function groupLogEntries(entries) {
  const groups = [];
  const openRuns = new Map();
  for (const entry of entries) {
    if (!isScriptTerminalEntry(entry)) {
      groups.push({ type: "single", entry });
      continue;
    }
    let group = openRuns.get(entry.streamId);
    if (!group || entry.event === "scriptEnd") {
      group = { type: "script", streamId: entry.streamId, entries: [] };
      groups.push(group);
      openRuns.set(entry.streamId, group);
    }
    group.entries.push(entry);
    if (entry.event === "scriptStart") openRuns.delete(entry.streamId);
  }
  return groups;
}

function logGroupHtml(group) {
  if (group.type === "single") return logRowHtml(group.entry);
  const entries = group.entries.slice().reverse();
  const providerRun = group.streamId.startsWith("script:");
  const providerId = providerRun ? group.streamId.slice("script:".length) : null;
  const provider = providerRun
    ? state.providers.find((candidate) => candidate.id === providerId)
    : state.providers.find((candidate) => candidate.streams.some((stream) => stream.id === group.streamId));
  const stream = providerRun ? null : provider?.streams.find((candidate) => candidate.id === group.streamId);
  const start = entries.find((entry) => entry.event === "scriptStart");
  const action = start?.message || "script";
  const end = entries.find((entry) => entry.event === "scriptEnd");
  const hasError = entries.some((entry) => entry.level === "error");
  const status = end ? (end.status ?? 0) === 0 ? "Exited 0" : `Exited ${end.status}` : "Running";
  const lines = entries.map((entry) => {
    const time = new Date(entry.timestamp).toLocaleTimeString();
    let content = escapeHtml(entry.message || entry.event);
    let kind = "output";
    if (entry.event === "scriptCommand") {
      kind = "command";
      content = `<span class="terminal-prompt">$</span> ${content}`;
    } else if (entry.event === "scriptStart") {
      kind = "meta";
      content = `Started <b>${content}</b>`;
    } else if (entry.event === "scriptEnd") {
      kind = (entry.status ?? 0) === 0 ? "meta" : "error";
      content = `Process exited with code ${entry.status ?? 0}`;
    } else if (entry.event === "scriptError") {
      kind = "error";
    }
    return `<div class="terminal-line terminal-line-${kind}"><span class="terminal-line-time">${time}</span><span class="terminal-line-text">${content}</span></div>`;
  }).join("");
  return `
    <section class="script-terminal ${hasError ? "script-terminal-error" : ""}">
      <header class="script-terminal-head">
        <span class="terminal-dots" aria-hidden="true"><i></i><i></i><i></i></span>
        <span class="script-terminal-title">${escapeHtml(stream?.name || provider?.name || providerId || group.streamId)} · ${escapeHtml(action)}</span>
        <span class="script-terminal-status ${end ? "finished" : "running"}">${status}</span>
      </header>
      <div class="script-terminal-body">${lines}</div>
    </section>
  `;
}

function logRowHtml(entry) {
  const time = new Date(entry.timestamp).toLocaleTimeString();
  if (logMode === "verbose") {
    // Verbose: every field of the entry, laid out to read rather than as a
    // JSON dump, with the server's debug-level detail (HTTP attempts with
    // headers and timings, DRM discovery, playback requests) mixed in.
    const facts = [];
    if (entry.streamId) facts.push(["stream", entry.streamId]);
    if (entry.status) facts.push(["status", String(entry.status)]);
    if (entry.bytes !== undefined && entry.bytes >= 0) facts.push(["bytes", entry.bytes.toLocaleString()]);
    if (entry.url) facts.push(["url", entry.url]);
    const level = entry.level || "info";
    return `
      <div class="log-row log-row-verbose log-level-${escapeAttr(level)} ${level === "error" ? "log-error" : ""}">
        <div class="log-verbose-head">
          <span class="log-time">${new Date(entry.timestamp).toLocaleTimeString([], { hour12: false })}.${String(Math.floor(entry.timestamp % 1000)).padStart(3, "0")}</span>
          <span class="log-level-badge">${escapeHtml(level)}</span>
          <span class="log-event">${escapeHtml(entry.event)}</span>
        </div>
        ${facts.length ? `<dl class="log-facts">${facts.map(([k, v]) => `<dt>${k}</dt><dd>${escapeHtml(v)}</dd>`).join("")}</dl>` : ""}
        ${entry.message ? `<pre class="log-detail-verbose">${escapeHtml(entry.message)}</pre>` : ""}
      </div>
    `;
  }
  const detailText = [entry.url, entry.message].filter(Boolean).join(" · ");
  // Multi-line messages (a script's Python traceback, say) render as one
  // unreadable jumble in a plain span because HTML collapses newlines. Detect
  // them and lay them out in a pre-wrap block so each line stays on its own.
  const isMultiline = /\n/.test(detailText);
  const detail = isMultiline
    ? `<pre class="log-detail-multiline">${escapeHtml(detailText)}</pre>`
    : `<span class="log-detail" title="${escapeAttr(detailText)}">${escapeHtml(detailText)}</span>`;
  return `
    <div class="log-row ${entry.level === "error" ? "log-error" : ""} ${isMultiline ? "log-row-multiline" : ""}">
      <span class="log-time">${time}</span>
      <span class="log-event">${escapeHtml(entry.event)}</span>
      ${detail}
    </div>
  `;
}

async function loadLogs() {
  const list = $("#logList");
  const streamId = pendingLogStreamId !== null ? pendingLogStreamId : $("#logStreamFilter").value;
  pendingLogStreamId = null;
  const options = state.providers.flatMap((p) => p.streams.map((s) => `<option value="${escapeAttr(s.id)}" ${s.id === streamId ? "selected" : ""}>${escapeHtml(s.name)}</option>`));
  // Login/Pair/Load channels/Load events output is recorded under a
  // synthetic "script:<providerId>" id (see PanelServer's script action
  // handlers) rather than a real stream id — list it here too so it's
  // reachable from the main Logs tab, not just the provider dialog's own
  // transient terminal.
  const scriptOptions = state.providers.filter((p) => p.scriptPath).map((p) => `<option value="${escapeAttr("script:" + p.id)}" ${("script:" + p.id) === streamId ? "selected" : ""}>${escapeHtml(p.name)} (script)</option>`);
  // Panel-level events (server start, auth, stream start/stop, supervisor) are
  // recorded under a synthetic "__panel__" id — surface them here too.
  const panelOption = `<option value="__panel__" ${streamId === "__panel__" ? "selected" : ""}>Panel (server events)</option>`;
  $("#logStreamFilter").innerHTML = `<option value="">All streams</option>${panelOption}${options.join("")}${scriptOptions.join("")}`;
  $("#logLevelFilter").value = logLevelFilter;
  try {
    const params = new URLSearchParams({ limit: logMode === "verbose" ? "2000" : "500" });
    if (streamId) params.set("streamId", streamId);
    // Asking for verbose also keeps the server recording debug detail for the
    // next minute; the Logs refresh timer renews that while this view is open.
    if (logMode === "verbose") params.set("verbose", "1");
    const result = await request(`/api/logs?${params.toString()}`);
    const banner = $("#logVerboseBanner");
    if (banner) {
      banner.classList.toggle("hidden", logMode !== "verbose");
      banner.textContent = result.verbose?.forced
        ? "Verbose: the server was started with --verbose, so debug detail is always recorded."
        : "Verbose: recording debug detail (every HTTP request with headers and timings, DRM discovery, playback requests) while this view is open. Recording stops a minute after you leave.";
    }

    const allEntries = result.entries || [];
    const allGroups = groupLogEntries(allEntries);
    // An Errors-only terminal still needs its command and surrounding stdout
    // for context, so filter whole script runs when any line matches.
    const groups = logLevelFilter ? allGroups.filter((group) => group.type === "script"
      ? group.entries.some((entry) => entry.level === logLevelFilter)
      : group.entry.level === logLevelFilter) : allGroups;
    if (!allEntries.length) {
      list.className = "log-list empty-state";
      list.textContent = "No log entries yet — start a stream to see fetch/download activity here.";
      return;
    }
    if (!groups.length) {
      list.className = "log-list empty-state";
      list.textContent = "No log entries match this filter.";
      return;
    }
    list.className = `log-list ${logMode === "verbose" ? "log-list-verbose" : ""}`;
    list.innerHTML = groups.map(logGroupHtml).join("");
  } catch (error) {
    list.className = "log-list empty-state";
    list.textContent = String(error.message || error);
  } finally {
    // In finally so the empty-list returns above refresh it too; otherwise a
    // stream with no entries kept the previous selection's Stop/Start label.
    updateLogStreamToggleBtn();
  }
}

function updateLogStreamToggleBtn() {
  const streamId = $("#logStreamFilter").value;
  const btn = $("#toggleLogStreamRunBtn");
  if (!btn) return;
  if (!streamId || streamId === "__panel__" || streamId.startsWith("script:")) {
    btn.disabled = true;
    btn.innerHTML = `<span data-icon="play"></span>Start Stream`;
    btn.className = "ghost";
    applyIcons(btn);
    return;
  }
  const stream = state.providers.flatMap(p => p.streams).find(s => s.id === streamId);
  if (!stream) {
    btn.disabled = true;
    return;
  }
  btn.disabled = false;
  const running = Boolean(stream.running);
  btn.className = running ? "ghost danger-ghost" : "ghost success-ghost";
  btn.innerHTML = `<span data-icon="${running ? "stop" : "play"}"></span>${running ? "Stop Stream" : "Start Stream"}`;
  applyIcons(btn);
}

$("#refreshLogsBtn").addEventListener("click", loadLogs);
$("#toggleLogStreamRunBtn")?.addEventListener("click", async () => {
  const streamId = $("#logStreamFilter").value;
  const stream = state.providers.flatMap(p => p.streams).find(s => s.id === streamId);
  if (stream) {
    await toggleStreamRun(stream.id, stream.running);
    updateLogStreamToggleBtn();
  }
});
$("#pauseLogsBtn").addEventListener("click", (event) => {
  logsPaused = !logsPaused;
  const button = event.currentTarget;
  button.innerHTML = logsPaused ? '<span data-icon="play"></span>Resume' : '<span data-icon="stop"></span>Pause';
  button.classList.toggle("active", logsPaused);
  applyIcons(button);
  // Restart or stop the poll to match.
  stopRefreshPoll(logsPollTimer);
  logsPollTimer = null;
  if (!logsPaused && currentView === "logs") {
    loadLogs();
    logsPollTimer = startRefreshPoll(loadLogs, "logsRefreshMs");
  }
});
$("#clearLogsBtn").addEventListener("click", async () => {
  const streamId = $("#logStreamFilter").value;
  const label = streamId ? "this stream's" : "all";
  if (!confirm(`Clear ${label} logs? This removes the in-memory log lines shown here (saved daily files are kept).`)) return;
  const params = new URLSearchParams();
  if (streamId) params.set("streamId", streamId);
  try {
    await request(`/api/logs?${params.toString()}`, { method: "DELETE" });
    loadLogs();
  } catch (error) {
    alert(`Couldn't clear logs: ${error.message || error}`);
  }
});
$("#providerSearch").addEventListener("input", (event) => {
  providerSearchQuery = event.currentTarget.value;
  renderProviders();
  applyIcons();
});
$("#streamsGridProviderFilter").addEventListener("change", (event) => {
  streamsGridProviderId = event.currentTarget.value;
  streamsGridPage = 0;
  renderStreamsGrid();
  // The provider filter is part of this view's address; replace rather than
  // push so flicking through providers does not fill up the back button.
  syncUrl("grid", true);
});
$("#streamsGridTypeFilter").addEventListener("change", (event) => {
  streamsGridTypeFilter = event.currentTarget.value;
  streamsGridPage = 0;
  renderStreamsGrid();
});
$("#streamsGridSearch").addEventListener("input", (event) => {
  streamsGridSearchQuery = event.currentTarget.value;
  streamsGridPage = 0;
  renderStreamsGrid();
});
$("#gridRunningOnlyBtn").addEventListener("click", () => {
  streamsGridRunningOnly = !streamsGridRunningOnly;
  streamsGridPage = 0;
  renderStreamsGrid();
});
$("#updateBannerDismiss")?.addEventListener("click", () => {
  updateBannerDismissed = true;
  $("#updateBanner").classList.add("hidden");
});
$("#gridStartAllBtn").addEventListener("click", () => bulkStreamAction("start"));
$("#gridStopAllBtn").addEventListener("click", () => bulkStreamAction("stop"));
$("#gridDeleteAllBtn").addEventListener("click", () => bulkStreamAction("delete"));
$("#gridExportKeysBtn")?.addEventListener("click", exportSavedKeys);
$("#gridSelectPageBox").addEventListener("change", (event) => {
  for (const { stream } of streamsGridPageRows()) {
    if (event.currentTarget.checked) streamsGridSelected.add(stream.id);
    else streamsGridSelected.delete(stream.id);
  }
  renderStreamsGridSelectionChrome();
});
$("#gridClearSelectionBtn").addEventListener("click", () => {
  streamsGridSelected.clear();
  renderStreamsGridSelectionChrome();
});
$("#streamsGridPageSize").addEventListener("change", (event) => {
  streamsGridPageSize = Number(event.currentTarget.value) || 0;
  try { localStorage.setItem("restreamair-grid-page-size", String(streamsGridPageSize)); } catch {}
  streamsGridPage = 0;
  renderStreamsGrid();
});
$("#streamsGridPrevBtn").addEventListener("click", () => { streamsGridPage--; renderStreamsGrid(); });
$("#streamsGridNextBtn").addEventListener("click", () => { streamsGridPage++; renderStreamsGrid(); });
$("#gridNewStreamBtn").addEventListener("click", () => {
  // Attach to whichever provider the grid is currently filtered to; with no
  // filter (viewing every provider's streams at once) fall back to the
  // first provider rather than blocking the action entirely.
  selectedProviderId = streamsGridProviderId || state.providers[0]?.id || null;
  openNewStreamDialog();
});
$("#gridImportChannelsBtn").addEventListener("click", () => runProviderScriptForGrid("channels"));
$("#gridImportEventsBtn").addEventListener("click", () => runProviderScriptForGrid("events"));
$("#gridProviderSettingsBtn").addEventListener("click", () => {
  if (!streamsGridProviderId) return;
  selectedProviderId = streamsGridProviderId;
  openProviderSettingsDialog();
});
document.querySelectorAll(".find-logo-btn").forEach((button) => {
  button.addEventListener("click", async (event) => {
    const form = event.currentTarget.closest("form");
    const name = form.elements.name.value.trim();
    if (!name) return;
    event.currentTarget.disabled = true;
    try {
      const result = await request(`/api/logo-lookup?name=${encodeURIComponent(name)}`);
      if (result.logo) {
        form.elements.logo.value = result.logo;
      } else {
        alert(`No logo match found for "${name}".`);
      }
    } catch (error) {
      alert(`Logo lookup failed: ${error.message || error}`);
    } finally {
      event.currentTarget.disabled = false;
    }
  });
});
$("#connectionsSearch").addEventListener("input", (event) => {
  connectionsSearchQuery = event.currentTarget.value;
  renderConnectionsTable();
});
$("#logStreamFilter").addEventListener("change", () => {
  syncUrl("logs", true);
  loadLogs();
});
$("#logLevelFilter").addEventListener("change", (event) => {
  logLevelFilter = event.currentTarget.value;
  loadLogs();
});
document.querySelectorAll(".log-mode-btn").forEach((button) => {
  button.addEventListener("click", () => {
    logMode = button.dataset.mode;
    document.querySelectorAll(".log-mode-btn").forEach((b) => b.classList.toggle("active", b === button));
    loadLogs();
  });
});

// MARK: - Help: reference documentation
//
// The repository's own Markdown (README, API, EVENTS, SCRIPTING), copied into
// public/docs/ by scripts/sync-panel-docs.py, rendered here so the panel never
// carries a second, drifting copy of the reference. The quick-start cards stay
// in index.html; ?doc=<name> on /help shows one document instead.

// HELP_DOCS, helpDoc and helpAnchor are declared near the top of the file:
// boot-time routing reads them before this section runs.
const HELP_REPO_URL = "https://github.com/testingbetaversion/ReStreamAir/blob/main/";
const helpDocCache = new Map();

function openHelpDoc(name, anchor = "") {
  helpDoc = HELP_DOCS[name] ? name : "";
  helpAnchor = anchor;
  if (currentView !== "help") switchView("help");
  else { syncUrl("help"); renderHelpDoc(); }
}

// The reference docs are written for any install, so their examples name a
// placeholder server. Shown inside the panel, the reader's own server is known:
// swap it in so copied commands work as they are.
const DOC_PLACEHOLDER_SERVERS = /https?:\/\/(?:your-server:1234|streams\.example\.com|127\.0\.0\.1:8787|localhost:8787)/g;
function withThisServer(markdown) {
  return markdown.replace(DOC_PLACEHOLDER_SERVERS, location.origin);
}

async function renderHelpDoc() {
  const cards = $("#helpCards");
  const docEl = $("#helpDoc");
  if (!cards || !docEl) return;
  document.querySelectorAll(".help-toc [data-doc]").forEach((link) =>
    link.classList.toggle("active", link.dataset.doc === helpDoc));
  if (!helpDoc) {
    cards.classList.remove("hidden");
    docEl.classList.add("hidden");
    return;
  }
  cards.classList.add("hidden");
  docEl.classList.remove("hidden");
  const meta = HELP_DOCS[helpDoc];
  const loading = docEl.dataset.doc !== helpDoc;
  if (loading) {
    docEl.dataset.doc = helpDoc;
    docEl.innerHTML = `<p class="help-note">Loading ${escapeHtml(meta.title)}…</p>`;
    try {
      let text = helpDocCache.get(meta.file);
      if (!text) {
        const response = await fetch(`/docs/${meta.file}`, { cache: "no-cache" });
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        text = await response.text();
        helpDocCache.set(meta.file, text);
      }
      if (docEl.dataset.doc !== helpDoc) return;  // switched while loading
      docEl.innerHTML = `<div class="help-doc-bar"><span>${escapeHtml(meta.file)}</span>` +
        `<a href="${HELP_REPO_URL}${meta.file}" target="_blank" rel="noopener">View on GitHub</a></div>` +
        renderMarkdown(withThisServer(text));
    } catch (error) {
      docEl.dataset.doc = "";
      docEl.innerHTML = `<p class="help-note">Could not load ${escapeHtml(meta.file)} (${escapeHtml(error.message || error)}). ` +
        `Read it on <a href="${HELP_REPO_URL}${meta.file}" target="_blank" rel="noopener">GitHub</a>.</p>`;
      return;
    }
  }
  const anchor = helpAnchor;
  helpAnchor = "";
  const target = anchor ? document.getElementById(`doc-${anchor}`) : null;
  // A re-render of the document already showing keeps the reader's place.
  if (target) target.scrollIntoView({ block: "start" });
  else if (loading) docEl.scrollIntoView({ block: "start" });
}

// GitHub's heading anchor rule, so links like API.md#playback-and-xtream work.
function markdownSlug(text, used) {
  let slug = text.toLowerCase().replace(/<[^>]+>/g, "").replace(/[^\p{L}\p{N}\s_-]/gu, "").trim().replace(/\s/g, "-");
  const base = slug;
  for (let n = 1; used.has(slug); n++) slug = `${base}-${n}`;
  used.add(slug);
  return slug;
}

function markdownLink(href) {
  if (/^(https?:|mailto:)/i.test(href)) return { href, external: true };
  if (href.startsWith("#")) return { href: `#doc-${href.slice(1)}`, anchor: href.slice(1), doc: helpDoc };
  const [path, anchor = ""] = href.split("#");
  const name = Object.keys(HELP_DOCS).find((key) => HELP_DOCS[key].file === path.replace(/^\.\//, ""));
  if (name) return { href: `/help?doc=${name}${anchor ? `#doc-${anchor}` : ""}`, anchor, doc: name };
  return { href: HELP_REPO_URL + path.replace(/^\.\//, "") + (anchor ? `#${anchor}` : ""), external: true };
}

// Inline Markdown: code spans first (their content is literal), then links,
// bold, italic. Everything is escaped; only the tags built here are emitted.
function markdownInline(text) {
  const codes = [];
  let out = text.replace(/(`+)([\s\S]*?[^`])\1(?!`)/g, (_, __, code) => {
    codes.push(`<code>${escapeHtml(code.trim() === "" ? code : code.replace(/^ (.*) $/, "$1"))}</code>`);
    return `\u0000${codes.length - 1}\u0000`;
  });
  out = escapeHtml(out);
  out = out.replace(/!\[([^\]]*)\]\(&lt;?([^)]*?)&gt;?\)/g, (_, alt) => `<i>[screenshot: ${alt}]</i>`);
  out = out.replace(/\[([^\]]+)\]\(([^)\s]+)\)/g, (_, label, rawHref) => {
    const link = markdownLink(rawHref.replace(/&amp;/g, "&"));
    const attrs = link.external
      ? ` target="_blank" rel="noopener"`
      : ` data-doc-link="${escapeAttr(link.doc || "")}" data-doc-anchor="${escapeAttr(link.anchor || "")}"`;
    return `<a href="${escapeAttr(link.href)}"${attrs}>${label}</a>`;
  });
  out = out.replace(/\*\*([^*]+)\*\*/g, "<b>$1</b>");
  out = out.replace(/(^|[^\w*])\*([^*\s][^*]*?)\*(?!\w)/g, "$1<i>$2</i>");
  out = out.replace(/(^|[^\w])_([^_\s][^_]*?)_(?!\w)/g, "$1<i>$2</i>");
  return out.replace(/\u0000(\d+)\u0000/g, (_, i) => codes[Number(i)]);
}

// Splits a table row on pipes that are not inside a code span.
function markdownCells(line) {
  const cells = [];
  let cell = "", ticks = 0;
  const body = line.trim().replace(/^\|/, "").replace(/\|$/, "");
  for (let i = 0; i < body.length; i++) {
    const c = body[i];
    if (c === "`") ticks ^= 1;
    if (c === "\\" && body[i + 1] === "|") { cell += "|"; i++; continue; }
    if (c === "|" && !ticks) { cells.push(cell.trim()); cell = ""; continue; }
    cell += c;
  }
  cells.push(cell.trim());
  return cells;
}

// Block Markdown: the subset the repository's docs use — ATX headings, fenced
// code, GFM tables, ordered/unordered lists, blockquotes, rules, paragraphs.
function renderMarkdown(text) {
  const lines = text.replace(/\r\n?/g, "\n").split("\n");
  const used = new Set();
  const html = [];
  let i = 0;
  const isBlockStart = (line) => /^(#{1,6}\s|```|\s*[-*+]\s|\s*\d+[.)]\s|>|\|)/.test(line) || /^(-{3,}|\*{3,})\s*$/.test(line);
  while (i < lines.length) {
    const line = lines[i];
    if (!line.trim()) { i++; continue; }
    const fence = line.match(/^(`{3,})\s*([\w+-]*)/);
    if (fence) {
      const body = [];
      for (i++; i < lines.length && !lines[i].startsWith(fence[1]); i++) body.push(lines[i]);
      i++;
      html.push(`<pre class="help-pre"><code>${escapeHtml(body.join("\n"))}</code></pre>`);
      continue;
    }
    const heading = line.match(/^(#{1,6})\s+(.*?)\s*#*\s*$/);
    if (heading) {
      const level = Math.min(heading[1].length + 1, 6);  // h1 → h2: the view header owns h1
      const slug = markdownSlug(heading[2].replace(/`/g, ""), used);
      html.push(`<h${level} id="doc-${slug}" class="help-doc-h">${markdownInline(heading[2])}</h${level}>`);
      i++;
      continue;
    }
    if (/^(-{3,}|\*{3,})\s*$/.test(line)) { html.push("<hr>"); i++; continue; }
    if (line.trim().startsWith("|") && i + 1 < lines.length && /^\s*\|?\s*:?-{2,}/.test(lines[i + 1])) {
      const head = markdownCells(line);
      const align = markdownCells(lines[i + 1]).map((c) => c.endsWith(":") ? (c.startsWith(":") ? "center" : "right") : "");
      const rows = [];
      for (i += 2; i < lines.length && lines[i].trim().startsWith("|"); i++) rows.push(markdownCells(lines[i]));
      const cell = (tag, value, col) => `<${tag}${align[col] ? ` style="text-align:${align[col]}"` : ""}>${markdownInline(value)}</${tag}>`;
      html.push(`<div class="help-table-wrap"><table class="help-table"><thead><tr>${head.map((c, n) => cell("th", c, n)).join("")}</tr></thead>` +
        `<tbody>${rows.map((r) => `<tr>${head.map((_, n) => cell("td", r[n] || "", n)).join("")}</tr>`).join("")}</tbody></table></div>`);
      continue;
    }
    if (line.startsWith(">")) {
      const quote = [];
      for (; i < lines.length && lines[i].startsWith(">"); i++) quote.push(lines[i].replace(/^>\s?/, ""));
      html.push(`<blockquote class="help-callout">${renderMarkdown(quote.join("\n"))}</blockquote>`);
      continue;
    }
    const item = line.match(/^(\s*)([-*+]|\d+[.)])\s+(.*)$/);
    if (item) {
      const ordered = /\d/.test(item[2]);
      const indent = item[1].length;
      const items = [];
      while (i < lines.length) {
        const m = lines[i].match(/^(\s*)([-*+]|\d+[.)])\s+(.*)$/);
        if (m && m[1].length === indent && /\d/.test(m[2]) === ordered) {
          items.push([m[3]]);
          i++;
        } else if (items.length && lines[i].trim() && (/^\s/.test(lines[i]) || !isBlockStart(lines[i]))) {
          items[items.length - 1].push(lines[i]);  // continuation or nested content
          i++;
        } else if (!lines[i].trim() && i + 1 < lines.length && /^\s+\S/.test(lines[i + 1])) {
          items[items.length - 1].push("");
          i++;
        } else break;
      }
      const tag = ordered ? "ol" : "ul";
      html.push(`<${tag}>${items.map((parts) => {
        const [first, ...rest] = parts;
        const nested = rest.map((l) => l.replace(/^ {1,4}/, "")).join("\n");
        return `<li>${markdownInline(first)}${nested.trim() ? (/^\s*([-*+]|\d+[.)])\s|```/m.test(nested) ? renderMarkdown(nested) : " " + markdownInline(nested.replace(/\n/g, " "))) : ""}</li>`;
      }).join("")}</${tag}>`);
      continue;
    }
    const para = [];
    for (; i < lines.length && lines[i].trim() && !(para.length && isBlockStart(lines[i])); i++) para.push(lines[i].trim());
    html.push(`<p>${markdownInline(para.join(" "))}</p>`);
  }
  return html.join("\n");
}

document.addEventListener("click", (event) => {
  if (event.metaKey || event.ctrlKey || event.shiftKey || event.button !== 0) return;
  // A quick-start card link while a document is showing: back to the cards.
  const card = event.target.closest('.help-toc a[href^="#help-"]');
  if (card && helpDoc) {
    event.preventDefault();
    helpDoc = "";
    syncUrl("help");
    renderHelpDoc().then(() => document.querySelector(card.getAttribute("href"))?.scrollIntoView({ block: "start" }));
    return;
  }
  const link = event.target.closest("a[data-doc-link], .help-toc a[data-doc]");
  if (!link) return;
  event.preventDefault();
  const name = link.dataset.doc !== undefined ? link.dataset.doc : link.dataset.docLink;
  openHelpDoc(name, link.dataset.docAnchor || "");
});

// MARK: - Settings (port + users)

async function loadSettingsView() {
  try {
    const settings = await request("/api/settings");
    applyRefreshSettings(settings);
    for (const key of Object.keys(refreshSettings)) $("#refreshForm").elements[key].value = refreshSettings[key];
    // `port` is the port actually bound; `storedPort` is the saved preference.
    // Show the saved value (it is what this form edits) but say so when the
    // running server is on a different one, which is exactly the state that
    // used to make this field look wrong.
    const stored = settings.storedPort ?? settings.port;
    $("#portForm").elements.port.value = stored;
    const note = $("#portRunningNote");
    if (note) {
      const differs = settings.port && Number(stored) !== Number(settings.port);
      note.textContent = differs ? `currently listening on ${settings.port} — restart to apply ${stored}` : "";
      note.classList.toggle("hidden", !differs);
    }
    $("#portForm").elements.bindAddress.value = settings.bindAddress || "";
    $("#portForm").elements.trustedProxies.value = settings.trustedProxies || "";
    if (settings.backupHours !== undefined) {
      $("#backupForm").elements.backupHours.value = settings.backupHours;
      $("#backupForm").elements.backupKeep.value = settings.backupKeep;
    }
  } catch (error) { /* ignore */ }
  await refreshBackupList();
  await refreshServiceStatus();
  await refreshSettingsFfmpegStatus();
  await refreshUserList();
}

async function refreshSettingsFfmpegStatus() {
  const status = $("#settingsFfmpegStatus");
  const button = $("#settingsFfmpegInstallBtn");
  if (!status || !button) return;
  const result = await fetchFfmpegStatus();
  if (result.available) {
    status.textContent = `Installed${result.version ? ` — ${result.version}` : ""}${result.hasDash === false ? " · this build has no DASH demuxer" : ""}`;
    button.classList.add("hidden");
  } else {
    status.textContent = "FFmpeg is not installed. The internal remuxer still works without it.";
    button.classList.toggle("hidden", !result.installCommand);
  }
}

$("#settingsFfmpegInstallBtn")?.addEventListener("click", () => {
  startFfmpegInstall($("#settingsFfmpegInstallOutput"));
});

// Service panel. The port setting says "takes effect after restart", so the
// restart has to be reachable from the same page; and a fresh install often has
// no unit at all — just a binary someone started by hand, which does not survive
// a reboot — so offer to create one from the paths already in use.
async function refreshServiceStatus() {
  const panel = $("#servicePanel");
  if (!panel) return;
  let s;
  try { s = await request("/api/service"); } catch { panel.classList.add("hidden"); return; }
  if (!s.systemdAvailable) { panel.classList.add("hidden"); return; }
  panel.classList.remove("hidden");

  const bits = [];
  bits.push(s.unitInstalled ? `${s.unitName} installed` : "no unit installed");
  if (s.unitInstalled) {
    bits.push(s.active ? "running" : "not running");
    bits.push(s.enabled ? "starts on boot" : "does not start on boot");
  }
  $("#serviceStatus").textContent = bits.join(" · ");

  const note = $("#serviceNote");
  if (!s.canManage) {
    note.textContent = "Managing the service needs root; these buttons are disabled.";
  } else if (s.unitInstalled && s.execStart) {
    note.textContent = `ExecStart: ${s.execStart}`;
  } else if (!s.unitInstalled) {
    note.textContent = `Would install a unit running ${s.selfPath || "this binary"} from ${s.workingDir || "the current directory"}.`;
  } else {
    note.textContent = "";
  }

  $("#serviceRestartBtn").disabled = !s.canManage || !s.unitInstalled;
  $("#serviceInstallBtn").disabled = !s.canManage;
  $("#serviceInstallBtn").textContent = s.unitInstalled ? "Reinstall systemd service" : "Install systemd service";
}

$("#serviceRestartBtn")?.addEventListener("click", async (event) => {
  if (!confirm("Restart the panel service now? The panel will be briefly unreachable and any running stream is interrupted.")) return;
  const button = event.currentTarget;
  button.disabled = true;
  try {
    await request("/api/service/restart", { method: "POST" });
    $("#serviceNote").textContent = "Restarting — reconnecting…";
    // The server goes away mid-restart, so poll /ping until it answers again
    // rather than leaving the page looking hung.
    for (let i = 0; i < 30; i++) {
      await new Promise((r) => setTimeout(r, 1000));
      try {
        const res = await fetch("/ping", { cache: "no-store" });
        if (res.ok) { $("#serviceNote").textContent = "Back up."; await refreshServiceStatus(); return; }
      } catch { /* still down */ }
    }
    $("#serviceNote").textContent = "Still not answering — check `systemctl status` on the host.";
  } catch (error) {
    $("#serviceNote").textContent = `Restart failed: ${error.message || error}`;
    button.disabled = false;
  }
});

$("#serviceInstallBtn")?.addEventListener("click", async () => {
  const form = $("#portForm");
  const port = Number(form.elements.port.value) || undefined;
  const bindAddress = form.elements.bindAddress.value || "";
  if (!confirm("Write a systemd unit for this install and enable it at boot?")) return;
  try {
    await request("/api/service/install", { method: "POST", body: JSON.stringify({ port, bindAddress }) });
    $("#serviceNote").textContent = "Unit installed and enabled.";
    await refreshServiceStatus();
  } catch (error) {
    $("#serviceNote").textContent = `Install failed: ${error.message || error}`;
  }
});

async function refreshUserList() {
  const list = $("#userList");
  try {
    const result = await request("/api/users");
    const users = result.users || [];
    if (!users.length) {
      list.className = "key-list empty-state";
      list.textContent = "No accounts found.";
      return;
    }
    // The last admin can't be removed (the server refuses too), but viewers
    // alongside it can — so the button depends on the admin count, not the
    // account count.
    const admins = users.filter((user) => (user.role || "admin") === "admin").length;
    list.className = "key-list";
    list.innerHTML = users.map((user) => {
      const role = user.role || "admin";
      const removable = role !== "admin" || admins > 1;
      return `
      <div class="key-row">
        <div class="key-top">
          <strong>${escapeHtml(user.username)}</strong>
          <span class="pill">${role === "viewer" ? "Read-only" : "Admin"}</span>
          ${removable ? `<button type="button" class="danger" data-user-id="${escapeAttr(user.id)}"><span data-icon="trash"></span>Remove</button>` : ""}
        </div>
        <div class="key-meta">Created ${new Date(user.createdAt).toLocaleString()}</div>
      </div>
    `;
    }).join("");
    list.querySelectorAll("button[data-user-id]").forEach((button) => {
      button.addEventListener("click", async () => {
        await request(`/api/users/${button.dataset.userId}`, { method: "DELETE" });
        refreshUserList();
      });
    });
    applyIcons(list);
  } catch (error) {
    list.className = "key-list empty-state";
    list.textContent = String(error.message || error);
  }
}

$("#portForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  await request("/api/settings", {
    method: "POST",
    body: JSON.stringify({
      port: Number(form.elements.port.value),
      bindAddress: form.elements.bindAddress.value,
      trustedProxies: form.elements.trustedProxies.value,
    }),
  });
  $("#viewMeta").textContent = "Saved — restart the server for it to take effect.";
});

function renderBackupList(backups) {
  const list = $("#backupList");
  if (!backups.length) { list.textContent = "No backups yet."; return; }
  const shown = backups.slice(0, 10).map((b) =>
    `<div><code>${escapeHtml(b.name)}</code> · ${escapeHtml(new Date(b.time * 1000).toLocaleString())} · ${escapeHtml(formatBytes(b.bytes))}</div>`);
  list.innerHTML = `${shown.join("")}${backups.length > 10 ? `<div>…and ${backups.length - 10} older</div>` : ""}`;
}

// An older server has no /api/backups; the section then just says so.
async function refreshBackupList() {
  try {
    renderBackupList((await request("/api/backups")).backups || []);
  } catch (error) {
    $("#backupList").textContent = [404, 501].includes(error.status) ? "This server version does not support backups yet." : "";
  }
}

$("#backupForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  const status = $("#backupStatus");
  try {
    await request("/api/settings", {
      method: "POST",
      body: JSON.stringify({
        backupHours: Number(form.elements.backupHours.value),
        backupKeep: Number(form.elements.backupKeep.value),
      }),
    });
    status.textContent = "Saved — backup schedule applied.";
  } catch (error) {
    status.textContent = `Could not save: ${error.message}`;
  }
});

$("#backupNowBtn").addEventListener("click", async () => {
  const status = $("#backupStatus");
  try {
    const result = await request("/api/backups", { method: "POST", body: "{}" });
    status.textContent = `Backed up to backups/${result.name}.`;
    renderBackupList(result.backups || []);
  } catch (error) {
    status.textContent = `Backup failed: ${error.message}`;
  }
});

$("#refreshForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  const body = {};
  for (const key of Object.keys(refreshSettings)) body[key] = Number(form.elements[key].value);
  const status = $("#refreshSettingsStatus");
  try {
    const settings = await request("/api/settings", { method: "POST", body: JSON.stringify(body) });
    applyRefreshSettings(settings);
    status.textContent = "Saved — refresh intervals applied.";
  } catch (error) {
    status.textContent = `Could not save: ${error.message}`;
  }
});

$("#userForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  await request("/api/users", {
    method: "POST",
    body: JSON.stringify({
      username: form.elements.username.value,
      password: form.elements.password.value,
      role: form.elements.role.value,
    }),
  });
  form.reset();
  refreshUserList();
});

// MARK: - Live monitoring (SSE)

function statTile(label, value, sub) {
  return `<div class="stat-tile"><span class="stat-label">${escapeHtml(label)}</span><span class="stat-value">${escapeHtml(value)}</span>${sub ? `<span class="stat-sub">${escapeHtml(sub)}</span>` : ""}</div>`;
}

function formatBytes(bytes) {
  const value = Number(bytes) || 0;
  const units = ["B", "KB", "MB", "GB", "TB"];
  let size = value;
  let unit = 0;
  while (size >= 1024 && unit < units.length - 1) {
    size /= 1024;
    unit += 1;
  }
  return `${size.toFixed(size >= 10 || unit === 0 ? 0 : 1)} ${units[unit]}`;
}

function formatBytesPerSecond(bytes) {
  return `${formatBytes(bytes)}/s`;
}

let lastConnections = [];
let connectionsSearchQuery = "";

let lastMetricsPayload = null;

function applyMetrics(payload) {
  applyRefreshSettings(payload.refresh);
  // Everything below paints into the monitor view, which is display:none on
  // every other tab. SSE metrics frames arrive at the configured interval regardless of
  // which tab is open, so rebuilding all these tiles' and the connections
  // table's innerHTML while they're hidden is pure wasted DOM work. Cache the
  // frame and skip the repaint unless the monitor view is actually visible;
  // switchView repaints from this cache the instant the user comes back.
  lastMetricsPayload = payload;
  if (currentView !== "monitor" && currentView !== "server") return;
  const global = payload.global || {};
  const globalInput = payload.globalInput || {};
  const system = payload.system || {};
  const cpuPercent = Number(system.cpuPercent || 0);
  const loadAverage = Number(system.loadAverage || 0);
  const memUsed = Number(system.memoryUsedBytes || 0);
  const memTotal = Number(system.totalMemoryBytes || 1);

  $("#serverTiles").innerHTML = [
    statTile("CPU", `${cpuPercent.toFixed(1)}%`, `${system.cpuModel || ""} · ${system.coreCount || "?"} cores · peak ${Number(system.peakCPUPercent || 0).toFixed(1)}%`),
    statTile("Memory", formatBytes(memUsed), `of ${formatBytes(memTotal)} · peak ${formatBytes(system.peakMemoryBytes)}`),
    statTile("Disk", formatBytes((system.diskTotalBytes || 0) - (system.diskAvailableBytes || 0)), `of ${formatBytes(system.diskTotalBytes)} used`),
    statTile("Uptime", formatUptime(system.uptimeSeconds), system.osVersion || ""),
    statTile("Build", appVersionLabel(), appVersionSubtitle()),
    statTile("All-time served", formatBytes(global.allTimeBytes), `${formatBytes(globalInput.allTimeBytes)} pulled from origins`),
  ].join("");

  if (currentView === "server") return;

  // Out (↑) is what viewers are taking; in (↓) is what the engines are pulling
  // from the origins, which keeps running with nobody connected.
  $("#headlineTiles").innerHTML = [
    statTile("Live bandwidth", `↑ ${formatBytesPerSecond(global.bytesPerSecond)}`, `↓ ${formatBytesPerSecond(globalInput.bytesPerSecond)} from origins`),
    statTile("Active clients", String(global.activeClients || 0)),
    statTile("All-time served", formatBytes(global.allTimeBytes), `${formatBytes(globalInput.allTimeBytes)} pulled`),
    statTile("Connected IPs", String(new Set((payload.connections || []).map((c) => c.clientIP).filter(Boolean)).size)),
  ].join("");

  const streams = payload.streams || {};
  const streamIds = Object.keys(streams).sort((a, b) => {
    const nameA = findStreamName(a) || a;
    const nameB = findStreamName(b) || b;
    return nameA.localeCompare(nameB);
  });
  const container = $("#streamTiles");
  if (!streamIds.length) {
    container.className = "tile-grid empty-state";
    container.textContent = "No streams yet.";
  } else {
    container.className = "tile-grid";
    container.innerHTML = streamIds.map((id) => {
      const info = streams[id];
      const name = findStreamName(id) || id;
      const bw = info.bandwidth || info;
      const inBps = info.inputBytesPerSecond ?? (info.inputBandwidth || {}).bytesPerSecond;
      return statTile(name, `${info.activeClients || 0} active`,
                      `↓ ${formatBytesPerSecond(inBps)} · ↑ ${formatBytesPerSecond(bw.bytesPerSecond)}`);
    }).join("");
  }

  lastConnections = payload.connections || [];
  renderConnectionsTable();
}

function repaintMonitorIfActive() {
  if ((currentView === "server" || currentView === "monitor") && lastMetricsPayload) applyMetrics(lastMetricsPayload);
}

function renderConnectionsTable() {
  const query = connectionsSearchQuery.trim().toLowerCase();
  const rows = query
    ? lastConnections.filter((c) => [c.streamName, c.providerName, c.clientIP, c.userAgent, c.user].some((v) => String(v || "").toLowerCase().includes(query)))
    : lastConnections;
  $("#connectionsEmpty").classList.toggle("hidden", rows.length > 0);
  $("#connectionsTableBody").innerHTML = rows.map((c) => `
    <tr>
      <td>${escapeHtml(c.streamName || c.streamId || "")}</td>
      <td>${escapeHtml(c.providerName || "")}</td>
      <td>${escapeHtml((c.kind || "").toUpperCase())}</td>
      <td>${escapeHtml(c.user || "")}</td>
      <td>${escapeHtml(c.clientIP || "")}</td>
      <td class="ua-cell" title="${escapeAttr(c.userAgent || "")}">${escapeHtml(c.userAgent || "")}</td>
      <td>${escapeHtml(c.uid || "")}</td>
      <td>${formatUptime(c.uptimeSeconds)}</td>
      <td class="${Number(c.errors) > 0 ? "errors-cell" : ""}">${Number(c.errors) || 0}</td>
      <td>${formatBytesPerSecond(c.bytesPerSecond)}</td>
    </tr>
  `).join("");
}

function findStreamName(streamId) {
  for (const provider of state.providers) {
    const match = provider.streams.find((stream) => stream.id === streamId);
    if (match) return match.name;
  }
  return null;
}

function formatUptime(seconds) {
  const total = Math.floor(Number(seconds) || 0);
  const days = Math.floor(total / 86400);
  const hours = Math.floor((total % 86400) / 3600);
  const minutes = Math.floor((total % 3600) / 60);
  if (days > 0) return `${days}d ${hours}h`;
  if (hours > 0) return `${hours}h ${minutes}m`;
  return `${minutes}m`;
}

function connectEvents() {
  if (eventSource) return;
  eventSource = new EventSource("/api/events");
  eventSource.onopen = () => { $("#monitorStatus").textContent = refreshSettings.eventsIntervalMs ? "Live" : "Auto-refresh paused"; };
  eventSource.onerror = () => { $("#monitorStatus").textContent = "Reconnecting…"; };
  eventSource.onmessage = (event) => {
    try {
      applyMetrics(JSON.parse(event.data));
    } catch (error) {
      // ignore malformed frame
    }
  };
}

// MARK: - Auth

function showAuthScreen() {
  $("#app").classList.add("hidden");
  $("#authScreen").classList.remove("hidden");
  if (eventSource) { eventSource.close(); eventSource = null; }
}

function showApp() {
  $("#authScreen").classList.add("hidden");
  $("#app").classList.remove("hidden");
}

async function checkAuth() {
  let status;
  try {
    const response = await fetch("/api/auth/status", { cache: "no-store" });
    status = await response.json().catch(() => ({}));
    if (!response.ok) throw new Error(status.error || `HTTP ${response.status}`);
    $("#authError").classList.add("hidden");
  } catch (error) {
    authenticated = false;
    $("#authSubtitle").textContent = "Can't reach the server";
    $("#authForm").dataset.mode = "retry";
    $("#authSubmit").textContent = "Try again";
    $("#authError").textContent = String(error.message || error);
    $("#authError").classList.remove("hidden");
    showAuthScreen();
    return false;
  }
  authenticated = Boolean(status.authenticated);
  if (status.needsSetup) {
    $("#authSubtitle").textContent = "Create the admin account";
    $("#authForm").dataset.mode = "setup";
    $("#authSubmit").textContent = "Create account";
    showAuthScreen();
    return false;
  }
  $("#authForm").dataset.mode = "login";
  if (!authenticated) {
    $("#authSubtitle").textContent = "Sign in";
    $("#authSubmit").textContent = "Sign in";
    showAuthScreen();
    return false;
  }
  const role = status.role || "admin";
  // A viewer's writes are refused by the server with a 403; say so up front
  // rather than letting them find out one failed save at a time.
  $("#whoami").textContent = status.username
    ? `Signed in as ${status.username}${role === "viewer" ? " (read-only)" : ""}`
    : "";
  document.body.dataset.role = role;
  showApp();
  return true;
}

$("#authForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  const button = $("#authSubmit");
  if (button.disabled) return;
  $("#authError").classList.add("hidden");
  button.disabled = true;
  try {
    const statusResponse = await fetch("/api/auth/status", { cache: "no-store" });
    const status = await statusResponse.json().catch(() => ({}));
    if (!statusResponse.ok) throw new Error(status.error || `HTTP ${statusResponse.status}`);
    const settingUp = Boolean(status.needsSetup);
    const path = settingUp ? "/api/auth/setup" : "/api/auth/login";
    form.dataset.mode = settingUp ? "setup" : "login";
    button.textContent = settingUp ? "Creating…" : "Signing in…";
    const response = await fetch(path, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        username: form.elements.username.value,
        password: form.elements.password.value,
        remember: form.elements.remember.checked ? "true" : "false",
      }),
    });
    const payload = await response.json().catch(() => ({}));
    if (!response.ok) throw new Error(payload.error || `HTTP ${response.status}`);
    form.reset();
    await boot();
  } catch (error) {
    $("#authError").textContent = String(error.message || error);
    $("#authError").classList.remove("hidden");
  } finally {
    button.disabled = false;
    button.textContent = form.dataset.mode === "setup" ? "Create account"
      : form.dataset.mode === "retry" ? "Try again" : "Sign in";
  }
});

$("#signOutBtn").addEventListener("click", async (event) => {
  const button = event.currentTarget;
  if (button.disabled) return;
  button.disabled = true;
  try {
    await fetch("/api/auth/logout", { method: "POST" });
  } catch {
    // Still return to the sign-in screen when the server disappears mid-request.
  } finally {
    authenticated = false;
    showAuthScreen();
    button.disabled = false;
    // Refresh the auth mode and labels. The polling/event infrastructure stays
    // alive and boot() will reconnect it after the next successful sign-in.
    await checkAuth();
  }
});

// MARK: - Theme

function applyThemeIcon() {
  const current = document.documentElement.dataset.theme;
  const prefersDark = window.matchMedia("(prefers-color-scheme: dark)").matches;
  const isDark = current ? current === "dark" : prefersDark;
  $("#themeToggle").dataset.icon = isDark ? "sun" : "moon";
  applyIcons($("#themeToggle"));
}

function applyTheme(theme) {
  if (theme) {
    document.documentElement.dataset.theme = theme;
    localStorage.setItem("restreamair-theme", theme);
  } else {
    delete document.documentElement.dataset.theme;
    localStorage.removeItem("restreamair-theme");
  }
  applyThemeIcon();
}

function toggleTheme() {
  const current = document.documentElement.dataset.theme;
  const prefersDark = window.matchMedia("(prefers-color-scheme: dark)").matches;
  if (!current) {
    applyTheme(prefersDark ? "light" : "dark");
  } else if (current === "dark") {
    applyTheme("light");
  } else {
    applyTheme(null);
  }
}

// MARK: - Misc helpers

function escapeHtml(value) {
  return String(value).replace(/[&<>"']/g, (char) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#039;" }[char]));
}

function escapeAttr(value) {
  return escapeHtml(value);
}

function openNewProviderDialog() {
  const form = $("#providerForm");
  form.reset();
  $("#newProviderDialog").showModal();
  form.elements.name.focus();
}

function closeNewProviderDialog() {
  if ($("#newProviderDialog").open) $("#newProviderDialog").close();
}

$("#newProviderBtn").addEventListener("click", openNewProviderDialog);
$("#importProviderBtn").addEventListener("click", () => $("#importProviderFile").click());
$("#importProviderFile").addEventListener("change", async (event) => {
  const file = event.currentTarget.files[0];
  event.currentTarget.value = "";
  if (file) await importProviderFromFile(file);
});
$("#closeNewProviderBtn").addEventListener("click", closeNewProviderDialog);
closeOnBackdropClick($("#newProviderDialog"), closeNewProviderDialog);

// A second click or Enter while the first save is still on its way used to
// create the provider twice.
let providerCreateRunning = false;
$("#providerForm").addEventListener("submit", async (event) => {
  event.preventDefault();
  if (providerCreateRunning) return;
  providerCreateRunning = true;
  const form = event.currentTarget;
  try {
    state = await request("/api/providers", {
      method: "POST",
      body: JSON.stringify({ name: form.elements.name.value, logo: form.elements.logo.value }),
    });
    selectedProviderId = state.providers.at(-1)?.id || selectedProviderId;
    closeNewProviderDialog();
    render();
  } catch (error) {
    showToast(`Couldn't create the provider: ${error.message || error}`, "error");
  } finally {
    providerCreateRunning = false;
  }
});

$("#streamForm").addEventListener("submit", saveStream);
$("#toggleRunBtn").addEventListener("click", toggleSelectedRun);
$("#deleteStreamBtn").addEventListener("click", deleteSelectedStream);
$("#deleteProviderBtn").addEventListener("click", deleteSelectedProvider);
$("#closeStreamEditorBtn").addEventListener("click", closeStreamEditorDialog);
closeOnBackdropClick($("#streamEditorDialog"), closeStreamEditorDialog);
$("#streamEditorDialog").addEventListener("close", () => { editingNewStream = false; stopPlayer(); });
$("#pipVideo").addEventListener("leavepictureinpicture", stopPipPlayer);
$("#themeToggle").addEventListener("click", toggleTheme);
$("#streamForm").elements.url.addEventListener("input", scheduleAutoDetect);
$("#streamForm").elements.url.addEventListener("blur", () => { clearTimeout(autoDetectTimer); autoDetectFromUrlField(); });
$("#streamForm").elements.url.addEventListener("paste", () => setTimeout(autoDetectFromUrlField, 30));
$("#streamForm").elements.decryptionKeys.addEventListener("input", updateDecryptionKeysVisibility);
$("#showDecryptionKeysBtn").addEventListener("click", () => {
  decryptionKeysManuallyShown = true;
  updateDecryptionKeysVisibility();
  $("#streamForm").elements.decryptionKeys.focus();
});
$("#showScriptingBtn").addEventListener("click", () => {
  const group = $("#scriptingGroup");
  group.classList.toggle("hidden");
  if (!group.classList.contains("hidden")) $("#streamForm").elements.sessionManifest.focus();
});
$("#closeProviderSettingsBtn").addEventListener("click", closeProviderSettingsDialog);
closeOnBackdropClick($("#providerSettingsDialog"), closeProviderSettingsDialog);
$("#providerSettingsDialog").addEventListener("close", stopScriptOutputPoll);
$("#providerSettingsDialog").addEventListener("close", stopProxyStatusPoll);
$("#trafficDialog").addEventListener("close", stopTrafficPoll);
$("#closeTrafficBtn").addEventListener("click", () => $("#trafficDialog").close());
$("#providerSettingsForm").elements.inheritUrlParams.addEventListener("change", updateSegmentUrlParamsVisibility);
$("#providerSettingsForm").addEventListener("change", (event) => {
  // Buttons inside the form (Apply to all, account editing) handle their own saves.
  if (event.target.closest("[data-no-autosave]")) return;
  scheduleProviderAutosave(150);
});
$("#providerSettingsForm").addEventListener("input", (event) => {
  if (event.target.matches("input[type=text], input:not([type]), input[type=number], textarea")) scheduleProviderAutosave(900);
});
$("#addScriptAccountBtn").addEventListener("click", () => {
  const username = $("#newScriptAccountUsername").value.trim();
  if (!username) return;
  const account = {
    id: `account_${Date.now()}_${Math.random().toString(36).slice(2, 8)}`,
    name: username, username,
    password: $("#newScriptAccountPassword").value,
    params: "",
    enabled: true,
  };
  scriptAccountsDraft.push(account);
  if (!activeScriptAccountIdDraft) activeScriptAccountIdDraft = account.id;
  $("#newScriptAccountUsername").value = "";
  $("#newScriptAccountPassword").value = "";
  renderScriptAccountsList();
});
$("#scriptLoginBtn").addEventListener("click", () => runProviderScript("login"));
$("#scriptPairBtn").addEventListener("click", () => runProviderScript("pair"));
$("#scriptLoadChannelsBtn").addEventListener("click", () => runProviderScript("channels"));
$("#scriptLoadEventsBtn").addEventListener("click", () => runProviderScript("events"));
$("#scriptLoadEpgBtn").addEventListener("click", () => runProviderScript("epg"));
$("#overrideScriptActions").addEventListener("change", (event) => {
  const grid = $("#streamScriptActions");
  grid.classList.toggle("hidden", !event.target.checked);
  if (event.target.checked && !readScriptActions(grid).length) {
    renderScriptActions(grid, selectedProvider()?.scriptActions || []);
  }
});
$("#clearScriptSessionBtn").addEventListener("click", async () => {
  const provider = selectedProvider();
  if (!provider) return;
  if (!confirm("Delete this provider's stored session and cookies? The script will have to log in again.")) return;
  try {
    await request(`/api/providers/${provider.id}/script/clear-session`, { method: "POST" });
    alert("Session store cleared.");
  } catch (error) {
    alert(`Couldn't clear the session store: ${error.message || error}`);
  }
});
$("#gridImportTerminalBtn").addEventListener("click", () => setGridImportHidden(!gridImportHidden));
$("#toggleScriptOutputBtn").addEventListener("click", () => {
  $("#scriptOutputBox").classList.toggle("hidden");
  updateScriptOutputToggleLabel();
});
$("#clearScriptOutputBtn").addEventListener("click", clearScriptOutput);
$("#copyBtn").addEventListener("click", async (event) => {
  const link = $("#playLink").value;
  if (!link) return;
  if (await copyToClipboard(link)) flashButtonCopied(event.currentTarget);
  else window.prompt("Copy the output URL:", link);
});
$("#copyDirectBtn").addEventListener("click", async (event) => {
  const link = $("#directLink").dataset.full;
  if (!link) return;
  if (await copyToClipboard(link)) flashButtonCopied(event.currentTarget);
  else window.prompt("Copy the URL:", link);
});
$("#qualitySelect").addEventListener("change", (event) => {
  if (hls) {
    const level = Number(event.currentTarget.value);
    hls.currentLevel = level;
    if (level >= 0) hls.nextLevel = level;
  }
});
$("#audioTrackSelect").addEventListener("change", (event) => {
  if (hls) hls.audioTrack = Number(event.currentTarget.value);
});
document.querySelectorAll(".tab").forEach((button) => button.addEventListener("click", () => switchTab(button.dataset.tab)));
document.querySelectorAll(".nav-btn").forEach((button) => button.addEventListener("click", () => switchView(button.dataset.view)));

async function pollLatestScriptRun(logStreamId) {
  const result = await request(`/api/logs?streamId=${encodeURIComponent(logStreamId)}&limit=500`);
  const group = groupLogEntries(result.entries || []).find((candidate) => candidate.type === "script");
  const text = group ? scriptTranscriptText(group.entries) : "";
  const box = $("#streamScriptOutputBox");
  if (box && text && box.textContent !== text) {
    const wasAtBottom = box.scrollHeight - box.scrollTop - box.clientHeight < 20;
    box.textContent = text;
    if (wasAtBottom) box.scrollTop = box.scrollHeight;
  }
  return text;
}

async function runStreamScriptAction(action, button) {
  const stream = selectedStream();
  if (!stream) return;
  const provider = selectedProvider();
  if (!provider) return;
  const box = $("#streamScriptOutputBox");
  if (!box) return;
  box.classList.remove("hidden");
  box.textContent = "Running...";
  button.disabled = true;
  let pollTimer = null;
  try {
    const run = request(`/api/providers/${provider.id}/script/run`, {
      method: "POST",
      body: JSON.stringify({ action, streamId: stream.id })
    });
    pollTimer = startRefreshPoll(() => pollLatestScriptRun(`script:${provider.id}`), "activityRefreshMs");
    const result = await run;
    const transcript = await pollLatestScriptRun(`script:${provider.id}`);
    box.textContent = transcript || result.output || "No output";
  } catch (err) {
    let transcript = "";
    try { transcript = await pollLatestScriptRun(`script:${provider.id}`); } catch (_) {}
    box.textContent = `${transcript ? `${transcript}\n\n` : ""}[failed: ${err.message}]`;
  } finally {
    stopRefreshPoll(pollTimer);
    button.disabled = false;
  }
}

// DRM cannot be tested as an isolated script call: discovery needs the fresh
// session manifest, its media playlist and sometimes its init segment. Use the
// exact Start pipeline so matching cached keys can be reused; action=cdm runs
// only when a discovered KID is missing or changed.
async function runStreamCdmPipeline(button) {
  const stream = selectedStream();
  if (!stream) return;
  const box = $("#streamScriptOutputBox");
  if (!box) return;
  box.classList.remove("hidden");
  box.textContent = "Running manifest, discovering DRM, then checking cached keys...";
  button.disabled = true;
  let pollTimer = null;
  try {
    const run = request(`/api/streams/${stream.id}/start`, { method: "POST", body: "{}" });
    pollTimer = startRefreshPoll(() => pollLatestScriptRun(stream.id), "activityRefreshMs");
    state = await run;
    const transcript = await pollLatestScriptRun(stream.id);
    stateMutationEpoch++;
    render();
    const refreshedBox = $("#streamScriptOutputBox");
    if (refreshedBox) {
      refreshedBox.classList.remove("hidden");
      refreshedBox.textContent = `${transcript ? `${transcript}\n\n` : ""}[manifest and DRM check completed; stream is running]`;
    }
  } catch (err) {
    try {
      const logs = await request(`/api/logs?streamId=${encodeURIComponent(stream.id)}&limit=500`);
      const transcript = scriptTranscriptText((logs.entries || []).filter(isScriptTerminalEntry));
      box.textContent = `${transcript || "(no script output was recorded)"}\n\n[failed: ${err.message}]`;
    } catch (_) {
      box.textContent = `Error: ${err.message}`;
    }
  } finally {
    stopRefreshPoll(pollTimer);
    button.disabled = false;
  }
}

// "Run manifest" is the session-manifest action — the one Start runs to get a
// fresh source URL — not `downloadmanifest`, which is the separate hook for a
// script that fetches the manifest document itself. Wiring the button to the
// latter meant the button people press to test their session URL ran an action
// most scripts don't implement, with an empty url= into the bargain.
$("#scriptRunManifestBtn")?.addEventListener("click", (e) => runStreamScriptAction("manifest", e.currentTarget));
$("#scriptRunCdmBtn")?.addEventListener("click", (e) => runStreamCdmPipeline(e.currentTarget));
$("#scriptRunPsshBtn")?.addEventListener("click", (e) => runStreamScriptAction("pssh", e.currentTarget));
$("#scriptRunDownloadManifestBtn")?.addEventListener("click", (e) => runStreamScriptAction("downloadmanifest", e.currentTarget));

applyIcons();
const savedTheme = localStorage.getItem("restreamair-theme");
if (savedTheme) applyTheme(savedTheme);
else applyThemeIcon();
updateKindVisibility();

if ("serviceWorker" in navigator) {
  navigator.serviceWorker.register("/sw.js").catch(() => {});
}

async function boot() {
  // Coalesce simultaneous boot attempts (for example Enter plus a button
  // click), but do not permanently short-circuit here. A signed-out or expired
  // session must be able to refresh state and reconnect SSE after signing in
  // again without requiring a page reload.
  if (bootPromise) return bootPromise;
  bootPromise = (async () => {
    const ok = await checkAuth();
    if (!ok) return false;

    if (!bootStarted) {
      bootStarted = true;
      document.querySelectorAll(".stream-form label, #providerChips").forEach((el) => el.classList.add("skeleton"));
      startRefreshPoll(() => authenticated ? refresh() : undefined, "stateRefreshMs");
    }

    try {
      // A poll sent with the expired cookie may still be in flight while the
      // login request succeeds. Let that stale request finish before starting
      // the authenticated refresh; otherwise refresh() would coalesce onto its
      // 401 and put the sign-in screen straight back.
      if (refreshPromise) await refreshPromise.catch(() => {});
      await refresh();
      authenticated = true;
      showApp();
      document.querySelectorAll(".skeleton").forEach((el) => el.classList.remove("skeleton"));
      // Once state exists, open whichever view the address names. Deferred to
      // here because the per-view loaders (logs, settings) need state and an
      // authenticated session, and because the log/provider filters are only
      // populated after the first render.
      applyRoute();
      connectEvents();
      return true;
    } catch (error) {
      document.querySelectorAll(".skeleton").forEach((el) => el.classList.remove("skeleton"));
      $("#statusBox").textContent = String(error.message || error);
      return false;
    }
  })();
  try {
    return await bootPromise;
  } finally {
    bootPromise = null;
  }
}

boot();
