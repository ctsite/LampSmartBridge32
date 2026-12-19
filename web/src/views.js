// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared view pieces: icons, rows, buttons, the header, the tab bar, sheets
// and the language menu. Helpers that take text escape it themselves;
// helpers that take html say so.

// [viewBox size, stroke width, inner SVG]
var ICONS = {
  back: [20, 2.4, '<path d="M13 3 6 10l7 7"/>'],
  globe: [20, 1.6, '<circle cx="10" cy="10" r="8"/><path d="M2 10h16M10 2c2.4 2.4 2.4 13.6 0 16M10 2c-2.4 2.4-2.4 13.6 0 16"/>'],
  chev: [14, 2, '<path d="m5 1.5 5 5.5-5 5.5"/>'],
  // A ceiling lamp: the plate, the shade, and the light under it (class
  // "ray", shown while the lamp is on).
  lamp: [24, 2, '<path d="M4 5h16"/><path d="M6 5c0 4.4 2.7 7.5 6 7.5S18 9.4 18 5"/><path class="ray" d="M12 15.5V19M7.4 14.6l-1.7 2.8M16.6 14.6l1.7 2.8"/>'],
  hero: [48, 2.8, '<path d="M8 11h32"/><path d="M12 11c0 8.8 5.4 14.5 12 14.5S36 19.8 36 11"/><path class="ray" d="M24 31.5v6.5M14.4 29.6l-3.4 5.6M33.6 29.6l3.4 5.6"/>'],
  plus: [24, 2.2, '<path d="M12 5v14M5 12h14"/>'],
  power: [24, 2.2, '<path d="M12 3v8M6.9 6.9a8 8 0 1 0 10.2 0"/>'],
  check: [40, 4, '<path d="m10 21 7 7 14-15"/>'],
  tick: [16, 2.2, '<path d="m3 8.5 3.2 3.2L13 4.8"/>'],
  bang: [36, 3.4, '<path d="M18 9v11M18 26.5h.01"/>'],
  lock: [24, 2, '<rect x="4.5" y="10.5" width="15" height="10" rx="2.5"/><path d="M8 10.5V7.5a4 4 0 0 1 8 0v3"/>'],
  logs: [24, 2, '<path d="M8 6h12M8 12h12M8 18h12M4 6h.01M4 12h.01M4 18h.01"/>'],
  mqtt: [24, 2, '<path d="M4 18a14 14 0 0 1 14-14M4 12a8 8 0 0 1 8-8M4 6a2 2 0 0 1 2-2M20 6a14 14 0 0 1-14 14M20 12a8 8 0 0 1-8 8M20 18a2 2 0 0 1-2 2"/>'],
  fw: [24, 2, '<path d="M12 4v11M7.5 10.5 12 15l4.5-4.5M4 16v2.5A1.5 1.5 0 0 0 5.5 20h13a1.5 1.5 0 0 0 1.5-1.5V16"/>'],
  eye: [22, 1.8, '<path d="M1 11s3.6-6.5 10-6.5S21 11 21 11s-3.6 6.5-10 6.5S1 11 1 11Z"/><circle cx="11" cy="11" r="3"/>'],
  eyeOff: [22, 1.8, '<path d="M1 11s3.6-6.5 10-6.5S21 11 21 11s-3.6 6.5-10 6.5S1 11 1 11Z"/><circle cx="11" cy="11" r="3"/><path d="M3 19 19 3"/>'],
  info: [24, 2, '<circle cx="12" cy="12" r="9"/><path d="M12 11v5.5M12 7.5h.01"/>'],
  moon: [24, 2, '<path d="M20 14.5A8.5 8.5 0 0 1 9.5 4 8.5 8.5 0 1 0 20 14.5Z"/>'],
  sun: [24, 2, '<circle cx="12" cy="12" r="4"/><path d="M12 2.5v2M12 19.5v2M2.5 12h2M19.5 12h2M5.3 5.3l1.4 1.4M17.3 17.3l1.4 1.4M5.3 18.7l1.4-1.4M17.3 6.7l1.4-1.4"/>'],
  scene: [24, 2, '<path d="M11 4c.7 4.4 2.6 6.3 7 7-4.4.7-6.3 2.6-7 7-.7-4.4-2.6-6.3-7-7 4.4-.7 6.3-2.6 7-7Z"/><path d="M19 3v3.5M17.25 4.75h3.5"/>'],
  temp: [24, 2, '<path d="M10 14.5V5a2 2 0 0 1 4 0v9.5a4 4 0 1 1-4 0Z"/><path d="M12 17.5V11"/>'],
  blink: [24, 2, '<path d="M12 3v3.5M12 17.5V21M3 12h3.5M17.5 12H21M5.6 5.6l2.5 2.5M15.9 15.9l2.5 2.5M5.6 18.4l2.5-2.5M15.9 8.1l2.5-2.5"/>'],
  wave: [24, 2, '<circle cx="12" cy="12" r="2"/><path d="M8.5 8.5a5 5 0 0 0 0 7M15.5 8.5a5 5 0 0 1 0 7M5.6 5.6a9 9 0 0 0 0 12.8M18.4 5.6a9 9 0 0 1 0 12.8"/>'],
  home: [24, 2, '<path d="M3.5 11 12 3.5l8.5 7.5"/><path d="M5.5 9.5V20h13V9.5"/><path d="M10 20v-5.5h4V20"/>'],
  link: [24, 2, '<path d="M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1"/><path d="M14 10a4 4 0 0 0-5.7 0l-3 3a4 4 0 0 0 5.7 5.7l1-1"/>'],
  phone: [24, 2, '<rect x="7" y="2.5" width="10" height="19" rx="2.5"/><path d="M11 18.5h2"/>'],
  remote: [24, 2, '<rect x="8" y="2.5" width="8" height="19" rx="3"/><circle cx="12" cy="7.5" r="1.4"/><path d="M10.5 12h3M10.5 15.5h3"/>']
};

// An icon. With a label it is announced; without, hidden from readers.
function ic(name, size, label) {
  var d = ICONS[name];
  return '<svg width="' + size + '" height="' + size + '" viewBox="0 0 ' + d[0] + ' ' + d[0] +
    '" fill="none" stroke="currentColor" stroke-width="' + d[1] + '" stroke-linecap="round" stroke-linejoin="round"' +
    (label ? ' role="img" aria-label="' + esc(label) + '"' : ' aria-hidden="true"') + '>' + d[2] + '</svg>';
}
function spin(n) {
  return '<svg class="spin" width="' + n + '" height="' + n + '" viewBox="0 0 26 26" aria-hidden="true">' +
    '<circle cx="13" cy="13" r="10" fill="none" stroke="var(--fill)" stroke-width="3"/>' +
    '<path d="M13 3a10 10 0 0 1 10 10" fill="none" stroke="var(--accent)" stroke-width="3" stroke-linecap="round"/></svg>';
}
// Progress row marks: done, failed, in progress, not started.
function mark(kind) {
  var lbl = ' role="img" aria-label="' + T('mk.' + kind) + '"';
  if (kind === 'active') return spin(22).replace('aria-hidden="true"', lbl.slice(1));
  if (kind === 'todo') return '<svg width="22" height="22" viewBox="0 0 22 22"' + lbl + '><circle cx="11" cy="11" r="9" fill="none" stroke="var(--sep)" stroke-width="2"/></svg>';
  var ok = kind === 'done';
  return '<svg width="26" height="26" viewBox="0 0 26 26"' + lbl + '><circle cx="13" cy="13" r="12" fill="var(--' + (ok ? 'ok' : 'bad') + ')"/>' +
    '<path d="' + (ok ? 'm8 13.5 3.4 3.4L18.5 9.5' : 'm9 9 8 8M17 9l-8 8') + '" fill="none" stroke="#fff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/></svg>';
}
var CHEV = '<span class="chev">' + ic('chev', 14) + '</span>';

function dis(off) { return off ? ' disabled' : ''; }
function attrs(o) {
  var h = '';
  for (var k in o) if (o[k] != null && o[k] !== false) h += ' ' + k + '="' + esc(o[k]) + '"';
  return h;
}
// A button. o: {cls, v (data-v), off (disabled), type, html (label is html)}
function btn(label, act, o) {
  o = o || {};
  return '<button' + attrs({type: o.type || 'button', 'class': 'b' + (o.cls ? ' ' + o.cls : ''), 'data-a': act, 'data-v': o.v}) +
    dis(o.off) + '>' + (o.html ? label : esc(label)) + '</button>';
}
function head(title, lead) {
  return '<h1>' + esc(title) + '</h1>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : '');
}
function hd(text) { return '<div class="hd">' + esc(text) + '</div>'; }
// html: the card's rows
function card(html, cls) { return '<div class="card' + (cls ? ' ' + cls : '') + '">' + html + '</div>'; }
// A key/value row. cls colours the value.
function row(k, v, cls) {
  return '<div class="r"><span class="k">' + esc(k) + '</span><span class="v' + (cls ? ' ' + cls : '') + '">' + esc(v == null || v === '' ? '—' : v) + '</span></div>';
}
// A key/value row that opens a page (hash).
function navRow(k, v, hash, cls) {
  return '<button type="button" class="r" data-a="nav" data-v="' + esc(hash) + '"><span class="k">' + esc(k) + '</span>' +
    '<span class="v' + (cls ? ' ' + cls : '') + '">' + esc(v == null || v === '' ? '—' : v) + '</span>' + CHEV + '</button>';
}
// A tappable row that opens something. icon: html
function link(label, act, v, cls, icon) {
  return '<button' + attrs({type: 'button', 'class': 'r lnk' + (cls ? ' ' + cls : ''), 'data-a': act, 'data-v': v}) + '>' +
    (icon || '') + '<span class="tx">' + esc(label) + '</span></button>';
}
function sw(on, act, v, label, id, off) {
  return '<button' + attrs({type: 'button', 'class': 'sw', role: 'switch', 'aria-checked': on ? 'true' : 'false',
    'data-a': act, 'data-v': v, 'aria-label': label, id: id}) + dis(off) + '><i></i></button>';
}
function wait(text) { return '<div class="wait">' + spin(26) + '<span>' + esc(text) + '</span></div>'; }
// A numbered list. list: texts; cur: the step to highlight (0-based), if any.
function steps(list, cur) {
  var h = '<ol class="steps">';
  list.forEach(function (s, i) {
    h += '<li' + (cur === i ? ' class="cur"' : cur > i ? ' class="past"' : '') + '><span class="num">' + (i + 1) + '</span><span>' + esc(s) + '</span></li>';
  });
  return h + '</ol>';
}
// A list string table entry with placeholders filled.
function tl(k, v) {
  var a = t(k);
  return (Array.isArray(a) ? a : [a]).map(function (s) {
    return s.replace(/\{(\w+)\}/g, function (m, n) { return v && v[n] != null ? v[n] : m; });
  });
}
// Skeleton rows in a list's own shape, while it loads.
function skel(label, n) {
  var r = '<div class="r sk" aria-hidden="true"><span class="tile"></span><span class="tx"><i></i><i></i></span></div>', h = '';
  for (var i = 0; i < (n || 2); i++) h += r;
  return '<div role="status" aria-label="' + esc(label) + '">' + h + '</div>';
}
// An app family's or a sender's mark: its first letter on a tinted tile,
// never a vendor logo.
function mono(name) {
  return '<span class="mg" aria-hidden="true">' + esc(String(name || '?').charAt(0).toUpperCase()) + '</span>';
}

// A text input bound to S.v[id]. o: {type, ac (autocomplete), flt (filter),
// mode (inputmode), ph (placeholder), max, cls, bad, pw, desc}. pw: a
// password, with a button that shows it.
function inp(id, o) {
  o = o || {};
  if (o.pw) {
    var shown = !!S.show[id];
    var c = {};
    for (var k in o) c[k] = o[k];
    c.pw = 0;
    c.type = shown ? 'text' : 'password';
    return '<span class="pwi">' + inp(id, c) + eyeBtn(id, shown) + '</span>';
  }
  return '<input' + attrs({id: id, 'data-i': 'v', type: o.type || 'text', value: S.v[id] || '', autocomplete: o.ac || 'off',
    autocapitalize: 'off', autocorrect: 'off', spellcheck: 'false', 'data-flt': o.flt, inputmode: o.mode,
    placeholder: o.ph, maxlength: o.max, 'class': (o.cls || '') + (o.bad ? ' badb' : '') || null,
    'aria-invalid': o.bad ? 'true' : null, 'aria-describedby': o.desc}) + '>';
}
function eyeBtn(id, shown) {
  return '<button type="button" class="ib" data-a="eye" data-v="' + id + '" aria-pressed="' + shown + '" aria-label="' +
    T(shown ? 'hidePw' : 'showPw') + '">' + ic(shown ? 'eyeOff' : 'eye', 22) + '</button>';
}
// A password field with a show/hide button, in a card.
function pwField(id, label, ac, ph) {
  var shown = !!S.show[id];
  return '<div class="pw"><label for="' + id + '">' + esc(label) + '</label>' +
    inp(id, {type: shown ? 'text' : 'password', ac: ac, ph: ph || t('pwPh'), max: 64}) + eyeBtn(id, shown) + '</div>';
}
function errLine(msg) { return msg ? '<p class="fe" role="alert">' + esc(msg) + '</p>' : ''; }

// ---- Page frame ----------------------------------------------------------

// Setup's five steps (Wi-Fi, Password, Lamp, Connect, Name), shown as a
// bar captioned with the step's name. Only in setup mode.
var STEP = {wifi: 1, pw: 1, connecting: 1, error: 1, joined: 1, protect: 2, login: 2,
  lamp1: 3, add: 3, pfam: 3, pready: 4, psend: 4, ptest: 4, copy: 4, name: 5, hk: 6};
// Where Back goes: a screen, a hash, or a function giving one.
var BACK = {wifi: 'welcome', pw: 'wifi', error: 'pw',
  add: function () { return S.info.mode === 'setup' ? 'lamp1' : '#lamps'; },
  pfam: 'add', pready: 'pfam', psend: 'pready', ptest: 'pready', copy: 'add',
  name: function () { var n = S.newLamp || {}; return n.from || (n.pair ? 'ptest' : 'copy'); },
  lamp: '#lamps', info: '#lamps', listen: '#info', setpw: '#info', hk: 'lamp1', homekit: '#lamps'};
var TABS = [['lamps', 'lamp'], ['logs', 'logs'], ['mqtt', 'mqtt'], ['fw', 'fw']];
var TAB_OF = {lamps: 'lamps', lamp: 'lamps', info: 'lamps', add: 'lamps', pfam: 'lamps', pready: 'lamps', psend: 'lamps',
  ptest: 'lamps', copy: 'lamps', name: 'lamps', listen: 'lamps', homekit: 'lamps', logs: 'logs', mqtt: 'mqtt', fw: 'fw'};
var SHEETS = {};

function backOf(s) { var b = BACK[s]; return typeof b === 'function' ? b() : b; }

function view() {
  var s = S.wait ? 'wait' : S.scr, tab = !S.wait && S.info.mode === 'normal' && signedIn() && TAB_OF[s];
  var body = S.wait ? waitView() : V[s] ? V[s]() : '';
  return header(s) + '<main class="main' + (tab ? ' tabbed' : '') + '"><div class="scr" data-k="' + esc(s + (S.arg || '')) + '">' +
    body + '</div></main>' + (tab ? tabs(tab) : '') + sheetView() + menuView() +
    '<div class="toast" role="status" aria-live="polite">' + esc(S.toast) + '</div>';
}

function header(s) {
  var setup = S.info.mode === 'setup', step = setup && !S.wait ? STEP[s] : null, h = '<header class="top">';
  // Outside setup, Wi-Fi is chosen again after the network was lost, with
  // nothing to go back to, or from Change Network, back to its page.
  var back = backOf(s) && !S.wait && (setup || s !== 'wifi' || S.chg);
  h += back ? '<button type="button" class="ib" data-a="back" aria-label="' + T('back') + '">' + ic('back', 20) + '</button>' : '<div class="sp"></div>';
  h += '<div class="stp">';
  if (step) {
    var names = tl('stepNames');
    h += '<div class="bar" aria-hidden="true">';
    for (var i = 1; i <= names.length; i++) h += '<i' + (i <= step ? ' class="on"' : '') + '></i>';
    h += '</div><span>' + T('stepOf', {n: step, total: names.length, name: names[step - 1]}) + '</span>';
  }
  h += '</div>';
  // A page built with one language has nothing to choose.
  if (Object.keys(LANGS).length < 2) return h + '<div class="sp"></div></header>';
  return h + '<button type="button" class="ib" id="langbtn" data-a="menu" aria-haspopup="true" aria-expanded="' + S.menu +
    '" aria-label="' + T('langTitle') + ': ' + esc(LANGS[S.lang].name) + '">' + ic('globe', 20) + '<span>' + esc(LANGS[S.lang].label) + '</span></button></header>';
}

function tabs(cur) {
  var h = '<nav class="tabs" aria-label="' + T('settingsNav') + '">';
  TABS.forEach(function (b) {
    h += '<button type="button" data-a="nav" data-v="#' + b[0] + '"' + (cur === b[0] ? ' aria-current="page"' : '') + '>' +
      ic(b[1], 24) + '<span>' + T('tab.' + b[0]) + '</span></button>';
  });
  return h + '</nav>';
}

function sheetView() {
  var sh = S.sheet;
  if (!sh || !SHEETS[sh.k]) return '';
  return '<div class="scrim" data-a="close" data-k="sh-' + sh.k + '"><div class="sheet" role="dialog" aria-modal="true" aria-labelledby="sh-t" data-a="stay">' +
    '<div class="grab"></div>' + SHEETS[sh.k](sh) + '</div></div>';
}
// Title and lead of a sheet.
function sheetHead(title, lead) {
  return '<h2 id="sh-t">' + esc(title) + '</h2>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : '');
}
// Cancel plus a primary button. o as in btn().
function sheetBtns(label, act, o) {
  return '<div class="row2" style="margin-top:22px">' + btn(t('cancel'), 'close', {cls: 'b2'}) + btn(label, act, o) + '</div>';
}

// Text that couldn't be copied automatically, to copy by hand.
SHEETS.text = function (sh) {
  return sheetHead(t('cpTitle'), t('cpLead')) + '<textarea class="in" readonly id="cptext">' + esc(sh.text) + '</textarea>' +
    '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};

// A yes/no question: sh = {k: 'ask', title, lead, label, act, red}
SHEETS.ask = function (sh) {
  return sheetHead(sh.title, sh.lead) + sheetBtns(sh.label, sh.act, {cls: sh.red ? 'bred' : '', off: S.busy.ask});
};
function ask(title, lead, label, act, red) {
  S.sheet = {k: 'ask', title: title, lead: lead, label: label, act: act, red: red};
}

function menuView() {
  if (!S.menu) return '';
  var h = '<div class="menu-bg" data-a="menuClose"></div><div class="menu" role="menu" aria-label="' + T('langTitle') + '"><div class="h">' + T('langTitle') + '</div>';
  Object.keys(LANGS).forEach(function (c) {
    var on = S.lang === c;
    h += '<button type="button" role="menuitemradio" id="lm-' + c + '" aria-checked="' + on + '" lang="' + LANGS[c].html + '" data-a="lang" data-v="' + c + '"><span>' +
      esc(LANGS[c].name) + '</span>' + (on ? '<span style="color:var(--accent)">' + ic('tick', 16) + '</span>' : '') + '</button>';
  });
  return h + '</div>';
}

// A restart, or a move to another address (url), named as the title.
function waitView() {
  var w = S.wait;
  return '<div class="hero">' + spin(40) + '</div><h1>' + (w.url ? esc(w.url.replace(/^https?:\/\//, '')) : T('waitTitle')) + '</h1><p class="lead">' + esc(w.msg) + '</p>';
}
