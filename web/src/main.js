// SPDX-License-Identifier: GPL-3.0-or-later
//
// Start-up: where the page begins, the URL hash for settings pages, and
// the DOM event wiring.

// Settings screens reachable through the hash (#lamps, #lamp/<uid>, ...).
var SET = {lamps: 1, lamp: 1, info: 1, logs: 1, mqtt: 1, homekit: 1, fw: 1, add: 1, listen: 1};

V.boot = function () { return wait(t('loading')); };
V.offline = function () {
  return '<div class="hero badc">' + ic('bang', 36) + '</div><h1>' + T('offTitle') + '</h1><p class="lead">' + T('offLead') + '</p>' +
    '<div class="live" style="justify-content:center;margin-top:20px">' + spin(16) + '<span>' + T('retrying') + '</span></div>';
};
POLL.offline = [3000, function () { return boot(); }];

function setInfo(d) {
  S.info = d || {};
  applyLang(S.picked || S.info.lang || detectLang());
  document.title = (S.info.product || document.title.split(' ')[0]) + (S.info.bridge_id ? ' ' + S.info.bridge_id : '');
}

function boot() {
  return api('GET', '/api/info', undefined, {quiet: 1, timeout: 6000}).then(function (r) {
    if (!r.ok) { if (S.scr !== 'offline') go('offline'); return; }
    setInfo(r.data);
    // A restart or a new session: the log numbers may have started over.
    S.logsLoaded = false;
    route();
  });
}

// Where the page starts, from /api/info:
//
//   mode    via      start
//   setup   hotspot  welcome, or connecting/joined when a join is running or done
//   setup   home     protect (no password decided yet), login, then the
//                    first lamp
//   normal  hotspot  create or login, then joined when the bridge is on the
//                    home network, else Wi-Fi to join it again
//   normal  home     create password, login, or the settings page in the hash
function route() {
  var i = S.info;
  if (i.mode === 'setup' && i.via === 'hotspot') { wifiRoute('welcome'); return; }
  if (!signedIn()) { go(adm() === 'set' ? 'login' : i.mode === 'setup' ? 'protect' : 'create'); return; }
  syncLang();
  if (i.mode === 'setup') go('lamp1');
  else if (i.via === 'hotspot') wifiRoute('wifi');
  else hashRoute();
}
// On the hotspot: follow a join that is running or done, else start at
// first.
function wifiRoute(first) {
  api('GET', '/api/wifi/status').then(function (r) {
    var w = r.ok ? r.data || {} : {};
    S.wifi = w;
    if (w.phase === 'joined' && w.ip) { S.ssid = w.ssid || ''; go('joined'); }
    else if (w.phase === 'joining') { S.ssid = w.ssid || ''; S.secure = true; go('connecting', 1); }
    else go(first);
  });
}

// A language picked on the login screen, where saving it wasn't allowed
// yet, is stored once the API is open to this page.
function syncLang() {
  if (S.picked && S.picked !== S.info.lang) {
    S.info.lang = S.picked;
    api('PUT', '/api/lang', {lang: S.picked}, {quiet: 1});
  }
}

function hashRoute() {
  var p = location.hash.replace(/^#\/?/, '').split('/');
  S.chg = false;
  var s = SET[p[0]] ? p[0] : 'lamps';
  var arg = p[1] ? decodeURIComponent(p[1]) : null;
  if (s === 'lamp' && !arg) s = 'lamps';
  go(s, arg);
}
function nav(h) {
  if (location.hash === h) hashRoute(); else location.hash = h;
}
window.addEventListener('hashchange', function () {
  if (S.info.mode === 'normal' && signedIn() && !S.wait && S.scr !== 'erased' && !LOGIN_SCREENS[S.scr]) hashRoute();
});

// ---- Actions shared by every screen ----------------------------------------

A.back = function () {
  // Set Password opens from Lamps or Bridge information, and the hash
  // still names the page it came from.
  var b = S.chg && S.scr === 'wifi' ? '#info' : S.scr === 'setpw' && location.hash ? location.hash : backOf(S.scr);
  if (!b) return;
  if (b.charAt(0) === '#') nav(b);
  else if (b === 'pw' && !S.secure) go('wifi');
  else go(b);
};
A.nav = function (h) { nav(h); };
A.close = function () { S.sheet = null; };
A.eye = function (id) { S.show[id] = !S.show[id]; };
A.menu = function () {
  S.menu = !S.menu;
  if (S.menu) S.focusId = 'lm-' + S.lang;
};
A.menuClose = function () { S.menu = false; };
// A manual choice is saved on the bridge for every visitor. Before login
// after setup the bridge refuses it; the page still switches.
A.lang = function (code) {
  var sheet = S.sheet && S.sheet.k === 'lang';
  S.menu = false;
  S.picked = code;
  applyLang(code);
  if (!sheet) S.focusId = 'langbtn';
  api('PUT', '/api/lang', {lang: code}, {quiet: 1}).then(function (r) { if (r.ok) S.info.lang = code; });
};

// Generic text input: the value lives in S.v[id]. data-flt="d5" keeps up
// to 5 digits, "hex" up to 8 hex digits (uppercase), "pfx" the characters
// of an MQTT topic level (noting in S.dropped that it took some out),
// "host" lowercases.
I.v = function (v, el) {
  var f = el.getAttribute('data-flt'), x = v;
  if (f && f.charAt(0) === 'd') x = v.replace(/\D/g, '').slice(0, +f.slice(1) || 99);
  else if (f === 'hex') x = v.replace(/^0[xX]/, '').replace(/[^0-9A-Fa-f]/g, '').toUpperCase().slice(0, 8);
  else if (f === 'pfx') { x = v.replace(/[^A-Za-z0-9_-]/g, ''); S.dropped = x !== v; }
  else if (f === 'host') x = v.toLowerCase();
  if (x !== v) el.value = x;
  S.v[el.id] = x;
  S.err = S.mqErr = S.hnErr = S.lerr = S.nerr = null;
  if (S.sheet) S.sheet.err = null;
};

// ---- Wiring ----------------------------------------------------------------

function start() {
  app = document.getElementById('app');
  S.v = {};
  S.show = {};
  S.nets = [];
  S.wifi = {};
  S.logs = [];
  S.logHold = [];
  applyLang(detectLang());

  document.addEventListener('click', function (e) {
    var el = e.target.closest ? e.target.closest('[data-a]') : null;
    if (!el || el.disabled || el.getAttribute('aria-disabled') === 'true') return;
    var a = el.getAttribute('data-a');
    if (a === 'stay' || !A[a]) return;
    if (el.tagName === 'A') e.preventDefault();
    A[a](el.getAttribute('data-v'), el);
    R();
  });
  document.addEventListener('input', function (e) {
    var el = e.target, k = el.getAttribute && el.getAttribute('data-i');
    // Drawn at once, not on the next frame: Enter right after typing (or
    // autofill) must find the submit button already enabled.
    if (k && I[k]) { I[k](el.value, el); draw(); }
  });
  document.addEventListener('submit', function (e) {
    var f = e.target, a = f.getAttribute('data-f'), b = f.querySelector('[type=submit]');
    e.preventDefault();
    if (a && A[a] && !(b && b.disabled)) { A[a](null, f); R(); }
  });
  document.addEventListener('keydown', function (e) {
    if (e.key !== 'Escape' && e.key !== 'Esc') return;
    if (S.menu) { S.menu = false; S.focusId = 'langbtn'; R(); } else if (S.sheet) { S.sheet = null; R(); }
  });
  document.getElementById('f-bin').addEventListener('change', function () {
    var f = this.files && this.files[0];
    this.value = '';
    if (f) fwUpload(f);
  });

  R();
  boot();
  setInterval(tick, 1000);
}
start();
