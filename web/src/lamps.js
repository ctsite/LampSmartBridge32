// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lamps: the list, a lamp's controls and settings, and adding a lamp,
// either by pairing the bridge as one more remote or by copying the ID the
// app or a remote already uses (docs/http-api.md#lamps). The add flow
// runs in setup (from the first-lamp screen) and from the settings pages;
// its steps live in state only.

// ---- Data --------------------------------------------------------------

function loadLamps() {
  return api('GET', '/api/lamps').then(function (r) {
    if (!r.ok) return;
    var now = Date.now();
    S.lamps = r.data.lamps || [];
    S.lampMax = r.data.max || 16;
    S.lamps.forEach(function (l) { l.rx = now; });
  });
}
function loadBridge() {
  return api('GET', '/api/bridge').then(function (r) {
    if (r.ok) { S.bi = r.data; S.bi.rx = Date.now(); }
  });
}
function lampOf(uid) {
  var l = S.lamps || [];
  for (var i = 0; i < l.length; i++) if (l[i].uid === uid) return l[i];
  return null;
}
// A lamp from a reply replaces the one in the list.
function putLamp(x) {
  if (!x || !x.uid) return;
  x.rx = Date.now();
  var l = S.lamps || (S.lamps = []);
  for (var i = 0; i < l.length; i++) if (l[i].uid === x.uid) { l[i] = x; return; }
  l.push(x);
}

// ---- How a lamp looks --------------------------------------------------

// The light's colour from its colour temperature: warm amber at the
// lamp's warmest, cool white at its coolest. Used behind marks only.
var WARM = [255, 168, 64], COOL = [196, 218, 255];
function ctMix(l, k) {
  var lo = l.ct_min_k || 2700, hi = l.ct_max_k || 6500, f = hi > lo ? (k - lo) / (hi - lo) : 0.5;
  f = Math.max(0, Math.min(1, isNaN(f) ? 0.5 : f));
  return WARM.map(function (w, i) { return Math.round(w + (COOL[i] - w) * f); });
}
function rgba(c, a) { return 'rgba(' + c.join(',') + ',' + a + ')'; }
function known(s) { return !!s && s.source != null; }
function isOn(s) { return known(s) && !!s.on; }
// The glow behind a lit lamp's mark: its colour, stronger when brighter.
function glow(l, s) {
  var c = ctMix(l, s.ct_k), a = s.night ? 0.35 : 0.4 + 0.6 * Math.max(1, Math.min(100, s.brightness || 100)) / 100;
  return 'background:radial-gradient(circle at 50% 70%,' + rgba(c, a) + ',' + rgba(c, Math.round(a * 35) / 100) + ' 75%)';
}
function lampTile(l, s, big) {
  s = s || l.state;
  var on = isOn(s);
  return '<span class="tile lt' + (on ? ' on' : '') + (big ? ' big' : '') + '"' + (on ? ' style="' + glow(l, s) + '"' : '') + '>' + ic('lamp', big ? 30 : 24) + '</span>';
}
// "On · 80% · 4000 K", "Off", "Unknown".
function summary(s) {
  if (!known(s)) return t('stUnknown');
  if (!s.on) return t('stOff');
  var p = [t('stOn')];
  if (s.night) p.push(t('stNight'));
  else {
    if (s.brightness != null) p.push(t('u.pct', {n: s.brightness}));
    if (s.ct_k != null) p.push(t('u.k', {n: s.ct_k}));
  }
  return p.join(' · ');
}
// Where the assumed state came from, and when.
var SRC = {bridge: 'srcBridge', app: 'srcApp', remote: 'srcRemote'};
function srcLine(l) {
  var s = l.state;
  if (!known(s)) return t('srcNone');
  return ago(SRC[s.source] || 'srcAny', (s.age_s || 0) + since(l.rx));
}

// ---- #lamps ----------------------------------------------------------------

ENTER.lamps = function () {
  loadLamps().then(R);
  loadBridge().then(R);
};
POLL.lamps = [2000, function () {
  var p = [loadLamps()];
  if (!S.bi || Date.now() - S.bi.rx > 15000) p.push(loadBridge());
  return Promise.all(p);
}];

function lampRow(l) {
  var s = shownState(l);
  return '<div class="r lr"><button type="button" class="lrb" data-a="nav" data-v="#lamp/' + esc(enc(l.uid)) + '">' + lampTile(l, s) +
    '<span class="tx"><span class="t1 el"' + langAttr(l.name) + '>' + esc(l.name) + '</span><span class="t2">' + esc(summary(s)) + '</span>' +
    '<span class="t3">' + esc(srcLine(l)) + '</span></span>' + CHEV + '</button>' +
    sw(isOn(s), 'power', l.uid, t('powerOf', {name: l.name})) + '</div>';
}

V.lamps = function () {
  var l = S.lamps, b = S.bi, max = S.lampMax || 16;
  var h = '<div class="hdr"><h1 class="big">' + T('tab.lamps') + '</h1></div>' +
    (adm() === 'set' ? '' : '<div class="alert w wr"><span class="warn">' + ic('lock', 22) + '</span><span class="tx">' + T('noPwAlert') +
      '</span><button type="button" class="pill" data-a="setPw">' + T('setPw') + '</button></div>');
  if (!l) h += hd(t('loading')) + card(skel(t('loading'), 3), 't0');
  else if (!l.length) {
    h += '<div class="card empty m24"><span class="tile lt big">' + ic('lamp', 30) + '</span><h2>' + T('noLamps') + '</h2><p class="lead">' + T('noLampsLead') +
      '</p>' + btn(t('addLamp'), 'nav', {v: '#add', cls: 'mt'}) + '</div>';
  } else {
    h += hd(tn('nLamps', l.length)) + card(l.map(lampRow).join('') +
      (l.length < max ? link(t('addLamp'), 'nav', '#add', '', ic('plus', 22)) : ''), 't0');
    if (l.length >= max) h += '<p class="note">' + T('lampFull', {n: max}) + '</p>';
  }
  h += hd(t('bridgeHd'));
  if (!b) h += card(skel(t('loading'), 1), 't0');
  else {
    var w = b.wifi || {}, m = b.mqtt || {}, k = hkState(b.homekit);
    h += card(row(t('sumWifi'), w.ssid ? w.ssid + ' · ' + rssiText(w.rssi) : null) +
      navRow(t('tab.mqtt'), mqText(m.state, m.error), '#mqtt', mqCls(m.state)) + navRow(t('hkName'), k.txt, '#homekit', k.cls) +
      navRow(t('bk.fw'), b.version, '#fw') + row(t('bk.up'), dur(b.uptime_s + since(b.rx))) +
      link(t('infoLink'), 'nav', '#info'), 't0');
  }
  return h + (adm() === 'set' ? btn(t('signOut'), 'logout', {cls: 'b3 mt'}) : '');
};
function mqText(st, err) { st = st || 'off'; return te('ms.', st) + (st === 'error' && err ? ' · ' + te('mqErr.', err) : ''); }
function mqCls(st) { return st === 'connected' ? 'ok' : st === 'error' ? 'bad' : ''; }

// ---- Commands ----------------------------------------------------------------

// A slider's value is held while it moves and for a moment after the last
// command for it, so a poll can't pull it from under the finger.
S.held = {};
S.lvlQ = {};
function shownState(l) {
  var s = l.state || {}, o = {}, k, h = S.held[l.uid];
  for (k in s) o[k] = s[k];
  if (h) for (k in h) if (h[k].until > Date.now()) o[k] = h[k].v;
  return o;
}
function command(uid, body) {
  S.sending = (S.sending || 0) + 1;
  return api('POST', '/api/lamps/' + enc(uid) + '/command', body).then(function (r) {
    S.sending--;
    if (r.ok) putLamp(r.data);
    else if (r.error === 'unsupported') toast(t('e.unsupported'));
    else fail(r);
    R();
  });
}
A.power = function (uid) {
  var l = lampOf(uid);
  if (l) command(uid, {on: !isOn(shownState(l))});
};
A.night = function () { command(S.arg, {night: true}); };
// A scene replaces whatever a slider still holds or has waiting.
A.scene = function (id) {
  clearTimeout(S.lvlTm);
  S.lvlTm = 0;
  S.lvlQ = {};
  delete S.held[S.arg];
  command(S.arg, {scene: id});
};
A.blink = function () {
  api('POST', '/api/lamps/' + enc(S.arg) + '/blink').then(function (r) { if (r.ok) toast(t('blinkSent')); else fail(r); });
};
// Sliders send at once, then at most every 350 ms while they move, and
// always their last value. The bridge replaces a waiting brightness or
// colour temperature with a newer one, so nothing piles up.
function level(k, v) {
  var uid = S.arg, h = S.held[uid] || (S.held[uid] = {});
  h[k] = {v: v, until: Date.now() + 2500};
  S.lvlQ[k] = v;
  if (!S.lvlTm) lvlFlush(uid);
}
function lvlFlush(uid) {
  var b = S.lvlQ;
  S.lvlQ = {};
  if (!Object.keys(b).length) { S.lvlTm = 0; return; }
  command(uid, b);
  S.lvlTm = setTimeout(function () { lvlFlush(uid); }, 350);
}
I.bri = function (v) { level('brightness', Math.max(1, Math.min(100, +v))); };
I.ct = function (v) { level('ct_k', +v); };

// ---- #lamp/<uid> --------------------------------------------------------------

ENTER.lamp = function (uid) {
  S.lerr = null;
  S.lform = null;
  loadLamps().then(function () {
    if (S.lamps && !lampOf(uid)) nav('#lamps');
    R();
  });
};
POLL.lamp = [2000, loadLamps];

// The settings fields, filled once when the screen opens, so polls never
// touch what is being typed.
function lampForm(l) {
  var v = S.v;
  v['l-name'] = l.name;
  v['l-codec'] = l.codec;
  v['l-id'] = hex(l.id).slice(2);
  v['l-idx'] = String(l.index);
  v['l-ctmin'] = String(l.ct_min_k);
  v['l-ctmax'] = String(l.ct_max_k);
  v['l-tx'] = String(l.tx_ms);
  S.lform = l.uid;
}

function controls(l) {
  var s = shownState(l), on = isOn(s), lo = l.ct_min_k || 2700, hi = l.ct_max_k || 6500;
  var bri = Math.max(1, Math.min(100, s.brightness || 100)), ct = Math.max(lo, Math.min(hi, s.ct_k || Math.round((lo + hi) / 2)));
  var pct = Math.round((bri - 1) / 99 * 1000) / 10;
  var h = '<div class="cs now">' + lampTile(l, s, 1) + '<span class="tx"><span class="t1">' + esc(summary(s)) + '</span>' +
    '<span class="t2" aria-live="polite">' + (S.sending ? spin(14) + T('sending') : esc(srcLine(l))) + '</span></span>' +
    '<button type="button" class="pwr" role="switch" data-a="power" data-v="' + esc(l.uid) + '" aria-label="' + T('power') + '" aria-checked="' + on + '"' +
    (on ? ' style="background:' + rgba(ctMix(l, ct), 1) + '"' : '') + '>' + ic('power', 24) + '</button></div>';
  h += '<div class="cs"><div class="fh"><span class="fi">' + ic('sun', 18) + '</span><label class="cap" for="bri">' + T('brightness') + '</label><b>' + T('u.pct', {n: bri}) + '</b></div>' +
    '<input type="range" class="rng" id="bri" data-i="bri" min="1" max="100" step="1" value="' + bri + '" aria-valuetext="' + T('u.pct', {n: bri}) + '"' +
    ' style="--trk:linear-gradient(to right,var(--accent) ' + pct + '%,var(--fill) ' + pct + '%)"></div>';
  h += '<div class="cs"><div class="fh"><span class="fi">' + ic('temp', 18) + '</span><label class="cap" for="ctk">' + T('colourTemp') + '</label><b>' + T('u.k', {n: ct}) + '</b></div>' +
    '<input type="range" class="rng" id="ctk" data-i="ct" min="' + lo + '" max="' + hi + '" step="50" value="' + ct + '" aria-valuetext="' + T('u.k', {n: ct}) + '"' +
    ' style="--trk:linear-gradient(to right,' + rgba(WARM, 1) + ',' + rgba(COOL, 1) + ')">' +
    '<div class="ends" aria-hidden="true"><span>' + T('warm') + '</span><span>' + T('cool') + '</span></div></div>';
  // The scenes, each with a dot of its light's colour on this lamp.
  var sc = S.info.scenes || [];
  if (sc.length) {
    h += '<div class="cs"><div class="fh"><span class="fi">' + ic('scene', 18) + '</span><span class="cap">' + T('scenes') + '</span></div>' +
      '<div class="acts">' + sc.map(function (x) {
        var c = ctMix(l, lo + (hi - lo) * x.ct_pct / 100);
        return '<button type="button" class="pill scn" data-a="scene" data-v="' + esc(x.id) + '" aria-pressed="' + !!(on && !s.night && s.scene === x.id) + '">' +
          '<i class="dot" style="background:' + rgba(c, 1) + '"></i>' + esc(te('scene.', x.id)) + '</button>';
      }).join('') + '</div></div>';
  }
  h += '<div class="cs acts"><button type="button" class="pill" data-a="night" aria-pressed="' + !!(on && s.night) + '">' + ic('moon', 18) + T('night') + '</button>' +
    '<button type="button" class="pill" data-a="blink">' + ic('blink', 18) + T('identify') + '</button></div>';
  return card(h, 'ctl');
}

V.lamp = function () {
  var l = lampOf(S.arg);
  if (!l) return head(t('loading')) + card(skel(t('loading'), 3), 'm24');
  if (S.lform !== l.uid) lampForm(l);
  var h = '<h1' + langAttr(l.name) + '>' + esc(l.name) + '</h1>' + controls(l) + '<p class="note">' + T('assumedNote') + '</p>';
  return h + lampSettings(l) + followCard(l) +
    card(link(t('pairAgain'), 'pairAsk', 'pair', '', ic('link', 22)) + link(t('unpair'), 'pairAsk', 'unpair', 'bd') +
      link(t('deleteLamp'), 'delAsk', null, 'bd'), 'm24');
};

// ---- lamp settings -------------------------------------------------------------

function lf(id, label, o, sfx) {
  // A field to fix shows it in its label too: an empty input has no text to colour.
  return '<div class="f' + (o && o.bad ? ' bad' : '') + '"><label for="' + id + '">' + esc(label) + '</label>' + inp(id, o || {}) +
    (sfx ? '<span class="sfx">' + esc(sfx) + '</span>' : '') + '</div>';
}
// Which field is wrong, if any, by the bridge's rules.
function lampCheck() {
  var v = S.v, lo = +v['l-ctmin'], hi = +v['l-ctmax'], tx = +v['l-tx'], idx = v['l-idx'];
  if (!(v['l-name'] || '').trim()) return 'name';
  if (!/^[0-9A-F]{1,8}$/.test(v['l-id'] || '')) return 'id';
  if (!/^\d{1,3}$/.test(idx || '') || +idx > 255) return 'idx';
  if (!(lo >= 1500 && lo <= 9000 && hi > lo && hi <= 9000)) return 'ct';
  if (!(tx >= 200 && tx <= 3000)) return 'tx';
  return '';
}
function lampSettings(l) {
  var e = S.lerr, v = S.v, codecs = (S.info.codecs || []).slice();
  if (codecs.indexOf(l.codec) < 0) codecs.unshift(l.codec);
  var sel = '<div class="f' + (e === 'codec' ? ' bad' : '') + '"><label for="l-codec">' + T('codec') + '</label><select id="l-codec" data-i="v" class="mono">' + codecs.map(function (c) {
    return '<option value="' + esc(c) + '"' + (c === v['l-codec'] ? ' selected' : '') + '>' + esc(c) + '</option>';
  }).join('') + '</select></div>';
  var h = hd(t('settingsHd')) + card(lf('l-name', t('nameLabel'), {max: 32, bad: e === 'name'}) + sel +
    lf('l-id', t('lampId'), {flt: 'hex', max: 8, cls: 'mono', bad: e === 'id', ph: '0'}) +
    lf('l-idx', t('lampIdx'), {flt: 'd3', mode: 'numeric', bad: e === 'idx'}) +
    lf('l-ctmin', t('ctMin'), {flt: 'd4', mode: 'numeric', bad: e === 'ct'}, t('u.kShort')) +
    lf('l-ctmax', t('ctMax'), {flt: 'd4', mode: 'numeric', bad: e === 'ct'}, t('u.kShort')) +
    lf('l-tx', t('txTime'), {flt: 'd4', mode: 'numeric', bad: e === 'tx'}, t('u.msShort')), 't0');
  if (e) h += errLine(t('lbad.' + e));
  h += '<p class="note">' + T('lampSetNote') + '</p>';
  var n = Object.keys(lampBody(l)).length;
  return h + '<div class="row2">' + btn(t('revert'), 'lampRevert', {cls: 'b2 sm', off: !n || S.busy.lamp}) +
    btn(S.busy.lamp ? t('saving') : t('save'), 'lampSave', {cls: 'sm', off: !n || S.busy.lamp}) + '</div>';
}
// What the form changes, as the bridge takes it.
function lampBody(l) {
  var v = S.v, b = {}, id = parseInt(v['l-id'] || '', 16);
  if ((v['l-name'] || '').trim() !== l.name) b.name = (v['l-name'] || '').trim();
  if (v['l-codec'] !== l.codec) b.codec = v['l-codec'];
  if (id !== l.id) b.id = id;
  if (+v['l-idx'] !== l.index) b.index = +v['l-idx'];
  if (+v['l-ctmin'] !== l.ct_min_k) b.ct_min_k = +v['l-ctmin'];
  if (+v['l-ctmax'] !== l.ct_max_k) b.ct_max_k = +v['l-ctmax'];
  if (+v['l-tx'] !== l.tx_ms) b.tx_ms = +v['l-tx'];
  return b;
}
A.lampRevert = function () { var l = lampOf(S.arg); if (l) lampForm(l); S.lerr = null; };
A.lampSave = function () {
  var l = lampOf(S.arg);
  if (!l) return;
  S.lerr = lampCheck();
  if (S.lerr) { toast(t('lbad.' + S.lerr)); return; }
  S.busy.lamp = true;
  api('PUT', '/api/lamps/' + enc(l.uid), lampBody(l)).then(function (r) {
    S.busy.lamp = false;
    if (r.ok) { putLamp(r.data); lampForm(r.data); toast(t('saved')); }
    else if (r.error === 'bad_codec') S.lerr = 'codec';
    else fail(r);
    R();
  });
};

// ---- following the app and the remote ------------------------------------------

// Other senders whose commands also move this lamp's assumed state.
function followCard(l) {
  var f = l.follow || [], h = '';
  f.forEach(function (x, i) {
    h += '<div class="r">' + famMono(famOf(x.codec)) + '<span class="tx"><span class="t1 mono" style="font-size:15px">' + esc(hex(x.id)) + '</span>' +
      '<span class="t2">' + esc(x.codec) + ' · ' + T('groupV', {n: x.index}) + '</span></span>' +
      '<button type="button" class="tl bd" data-a="unfollow" data-v="' + i + '">' + T('remove') + '</button></div>';
  });
  if (!f.length) h += '<div class="r"><span class="tx t2" style="margin:0">' + T('followNone') + '</span></div>';
  if (f.length < 4) h += link(t('followFind'), 'nav', '#listen', '', ic('wave', 22));
  return hd(t('followHd')) + card(h, 't0') + '<p class="note">' + T('followNote') + '</p>';
}
A.unfollow = function (i) {
  var l = lampOf(S.arg);
  if (!l) return;
  var f = (l.follow || []).filter(function (x, j) { return j !== +i; });
  api('PUT', '/api/lamps/' + enc(l.uid), {follow: f}).then(function (r) {
    if (r.ok) putLamp(r.data); else fail(r);
    R();
  });
};

// ---- pair again, unpair, delete ----------------------------------------------------

// Both need the lamp just switched on, as when it was first paired.
A.pairAsk = function (what) { S.sheet = {k: 'pairLamp', what: what}; };
SHEETS.pairLamp = function (sh) {
  var un = sh.what === 'unpair';
  return sheetHead(t(un ? 'unpairTitle' : 'pairAgainTitle'), t(un ? 'unpairLead' : 'pairAgainLead')) + steps(tl('cycleSteps', {btn: t(un ? 'unpair' : 'pairBtn')})) +
    sheetBtns(t(un ? 'unpair' : 'pairBtn'), 'pairLamp', {cls: un ? 'bred' : '', off: sh.busy});
};
A.pairLamp = function () {
  var sh = S.sheet, un = sh.what === 'unpair';
  sh.busy = true;
  api('POST', '/api/lamps/' + enc(S.arg) + '/' + (un ? 'unpair' : 'pair')).then(function (r) {
    sh.busy = false;
    if (r.ok) { S.sheet = null; toast(t(un ? 'unpairSent' : 'pairSent')); } else fail(r);
    R();
  });
};
A.delAsk = function () {
  var l = lampOf(S.arg);
  if (l) ask(t('deleteTitle', {name: l.name}), t('deleteLead'), t('deleteLamp'), 'delGo', true);
};
A.delGo = function () {
  var uid = S.arg;
  S.busy.ask = true;
  api('DELETE', '/api/lamps/' + enc(uid)).then(function (r) {
    S.busy.ask = false;
    if (r.ok) {
      S.sheet = null;
      S.lamps = (S.lamps || []).filter(function (x) { return x.uid !== uid; });
      nav('#lamps');
      toast(t('deleted'));
    } else fail(r);
    R();
  });
};

// ---- App families and codecs --------------------------------------------------------

function families() { return S.info.families || []; }
// The family a codec belongs to: the bridge's list for the codecs it can
// send, else the codec name's first part (a remote's decode-only codec).
function famOf(codec) {
  var f = families();
  for (var i = 0; i < f.length; i++) if ((f[i].codecs || []).indexOf(codec) >= 0) return f[i].id;
  return String(codec || '').split('_')[0];
}
function famName(id) { return te('fam.', id); }
// The families' names share their first letter in every language, so each
// has a mark of its own; an unknown one shows its name's first letter.
function famMono(id) { var k = 'famMk.' + id; return mono(k in BASE ? t(k) : famName(id)); }

// ---- #add ---------------------------------------------------------------------

// A pairing left running (another tab, a reload) is offered to continue.
ENTER.add = function () {
  S.pairing = null;
  api('GET', '/api/pairing').then(function (r) {
    if (r.ok && r.data && r.data.phase && r.data.phase !== 'idle') S.pairing = r.data;
    R();
  });
};
V.add = function () {
  var p = S.pairing, h = head(t('addTitle'), t('addLead'));
  if (p) {
    h += '<div class="alert w wr"><span class="warn">' + ic('link', 22) + '</span><span class="tx">' + T('pairRunning') + '</span>' +
      '<span class="pills"><button type="button" class="pill" data-a="pairDrop">' + T('abandon') + '</button>' +
      '<button type="button" class="pill pri" data-a="pairResume">' + T('resume') + '</button></span></div>';
  }
  h += '<div class="radio">' + way('pfam', 'link', 'wayPair') + way('copy', 'phone', 'wayCopy') + '</div>';
  return h + '<p class="note">' + T('wayHint') + '</p>';
};
function way(to, icon, k) {
  var x = t(k);
  return '<button type="button" class="opt" data-a="go" data-v="' + to + '"><span class="tile">' + ic(icon, 22) + '</span><span class="tx">' +
    '<span class="t1" style="display:block">' + esc(x[0]) + '</span><span class="t2" style="display:block">' + esc(x[1]) + '</span></span>' + CHEV + '</button>';
}
A.go = function (scr) { go(scr); };
A.pairResume = function () {
  var p = S.pairing;
  S.fam = p.family;
  S.pairSecs = p.remaining_s || 0;
  go(p.phase === 'sending' ? 'psend' : 'ptest');
};
A.pairDrop = function () { dropPairing(); };
function dropPairing() {
  S.pairing = null;
  return api('DELETE', '/api/pairing', undefined, {quiet: 1});
}

// ---- pfam: which app ------------------------------------------------------------

V.pfam = function () {
  var h = head(t('famTitle'), t('famLead')) + '<div class="card m24">';
  families().forEach(function (f) {
    var n = famName(f.id);
    h += '<button type="button" class="r" data-a="fam" data-v="' + esc(f.id) + '">' + famMono(f.id) + '<span class="tx"><span class="t1">' + esc(n) + '</span>' +
      '<span class="t2">' + Tn('nKinds', (f.codecs || []).length) + '</span></span>' + CHEV + '</button>';
  });
  h += '<button type="button" class="r" data-a="fam" data-v="all"><span class="mg" aria-hidden="true">?</span><span class="tx"><span class="t1">' + T('famAll') + '</span>' +
    '<span class="t2">' + T('famAllSub') + '</span></span>' + CHEV + '</button></div>';
  return h + '<p class="note">' + T('famNote') + '</p>';
};
A.fam = function (id) { S.fam = id; go('pready'); };

// ---- pready: what to do ---------------------------------------------------------

V.pready = function () {
  var lead = S.fam === 'all' ? t('readyLeadAll') : t('readyLead', {app: famName(S.fam)});
  // How long the bridge sends: from the last pairing's reply, else its usual window.
  return head(t('readyTitle'), lead) + steps(tl('readySteps', {n: S.pairSecs || 12})) +
    '<div class="box">' + T('readyNote') + '</div><div class="grow"></div>' + btn(S.busy.pair ? t('starting') : t('pairBtn'), 'pairGo', {off: S.busy.pair, cls: 'mt'});
};
A.pairGo = function () {
  S.busy.pair = true;
  // A pairing still waiting to be tested is replaced by the new one.
  dropPairing().then(function () {
    return api('POST', '/api/pairing', {family: S.fam});
  }).then(function (r) {
    S.busy.pair = false;
    if (r.ok) {
      var d = r.data || {};
      S.pairing = {phase: 'sending', family: S.fam, id: d.id, index: d.index, codecs: d.codecs || [], remaining_s: d.seconds, rounds: 0};
      S.pairSecs = d.seconds || 0;
      go('psend');
    } else fail(r);
    R();
  });
};
function loadPairing() {
  return api('GET', '/api/pairing').then(function (r) {
    if (!r.ok) return;
    S.pairing = r.data;
    if (r.data.phase === 'sent' && S.scr === 'psend') go('ptest');
    else if (r.data.phase === 'idle' && (S.scr === 'psend' || S.scr === 'ptest')) { S.pairing = null; toast(t('pairGone')); go('pready'); }
  });
}

// ---- psend: sending Pair ---------------------------------------------------------

POLL.psend = [1000, loadPairing];
V.psend = function () {
  var p = S.pairing || {}, left = Math.max(0, p.remaining_s || 0), all = Math.max(S.pairSecs || 0, left, 1);
  var pct = Math.round(100 - left * 100 / all);
  var h = '<div class="hero app pulse">' + ic('hero', 52) + '</div><h1>' + T('sendTitle') + '</h1><p class="lead" aria-live="polite">' +
    T('sendLeft', {n: left}) + '</p>';
  h += '<div class="pc"><div class="prog" role="progressbar" aria-valuemin="0" aria-valuemax="100" aria-valuenow="' + pct + '" aria-label="' + T('sendTitle') + '"><i style="width:' + pct + '%"></i></div>' +
    steps(tl('sendSteps')) + '<p class="note" style="margin:12px 0 0">' + Tn('rounds', p.rounds || 0) + '</p></div>';
  return h + '<div class="grow"></div>' + btn(t('cancel'), 'pairCancel', {cls: 'b3'});
};
A.pairCancel = function () { go('pready'); };

// ---- ptest: which kind did the lamp take ------------------------------------------

ENTER.ptest = function (arg, from) { if (from !== 'name') S.tested = {}; };
POLL.ptest = [5000, loadPairing];
V.ptest = function () {
  var p = S.pairing || {}, list = p.codecs || [], h = head(t('testTitle'), t('testLead'));
  h += '<div class="card m24">';
  list.forEach(function (c, i) {
    var st = (S.tested || {})[c];
    h += '<div class="r tr"><span class="num">' + (i + 1) + '</span><span class="tx"><span class="t1">' + T('kindN', {n: i + 1}) + '</span>' +
      '<span class="t2 mono">' + esc(c) + '</span><span class="acts">' +
      '<button type="button" class="pill" data-a="test" data-v="' + esc(c) + '"' + dis(st === 'busy') + '>' + (st === 'busy' ? spin(16) : ic('blink', 16)) + T('blinkBtn') + '</button>' +
      '<button type="button" class="pill pri" data-a="picked" data-v="' + esc(c) + '"' + dis(!st || st === 'busy') + '>' + T('blinked') + '</button></span></span></div>';
  });
  h += '</div><p class="note">' + T('testNote') + '</p>';
  return h + '<div class="grow"></div><div class="ac">' + btn(S.busy.pair ? t('starting') : t('tryAgain'), 'pairGo', {cls: 'b2', off: S.busy.pair}) +
    btn(t('noneWorked'), 'noneAsk', {cls: 'b3'}) + '</div>';
};
A.test = function (c) {
  S.tested[c] = 'busy';
  api('POST', '/api/pairing/test', {codec: c}).then(function (r) {
    S.tested[c] = r.ok ? 'sent' : null;
    if (!r.ok) { if (r.error === 'no_pairing') { toast(t('pairGone')); go('pready'); } else fail(r); }
    R();
  });
};
A.picked = function (c) {
  S.newLamp = {pair: true, codec: c};
  go('name');
};
A.noneAsk = function () { S.sheet = {k: 'none'}; };
SHEETS.none = function () {
  return sheetHead(t('noneTitle'), t('noneLead')) + '<div class="tips">' + tl('noneTips').map(function (x) { return '<div>' + esc(x) + '</div>'; }).join('') + '</div>' +
    '<div class="ac">' + btn(t('wayCopy')[0], 'go', {v: 'copy'}) + btn(t('closeBtn'), 'close', {cls: 'b2 mt'}) + '</div>';
};

// A pairing ends when its screens are left any other way than on to
// testing and naming: the bridge then stops waiting for it.
var PAIR_FLOW = {psend: 1, ptest: 1, name: 1};
LEAVE.psend = LEAVE.ptest = function (to) { if (!PAIR_FLOW[to] && S.pairing) dropPairing(); };

// ---- name -------------------------------------------------------------------

ENTER.name = function () {
  S.v.nl = '';
  S.nerr = null;
  S.focusId = 'nl';
};
LEAVE.name = function (to) {
  var n = S.newLamp || {};
  if (n.pair && to !== 'ptest' && !n.done) dropPairing();
  // Copying kept the bridge listening for the way back; anywhere else, stop.
  if (!n.pair && to !== n.from && S.lis && S.lis.running) api('DELETE', '/api/listen', undefined, {quiet: 1});
};
V.name = function () {
  var n = S.newLamp || {}, v = (S.v.nl || '').trim();
  var lead = n.pair ? t('nameLeadPair', {codec: n.codec}) : t('nameLeadCopy', {codec: n.codec, id: hex(n.id)});
  return head(t('nameTitle'), lead) + '<form class="col" data-f="nameGo"><div class="pw"><label for="nl">' + T('nameLabel') + '</label>' +
    inp('nl', {max: 32, ph: t('namePh'), ac: 'off'}) + '</div>' + errLine(S.nerr) + '<p class="note">' + T('nameNote') + '</p><div class="grow"></div>' +
    btn(S.busy.name ? t('adding') : t('addLampBtn'), null, {type: 'submit', cls: 'mt', off: !v || S.busy.name}) + '</form>';
};
A.nameGo = function () {
  var n = S.newLamp || {}, name = (S.v.nl || '').trim();
  S.busy.name = true;
  S.nerr = null;
  var req = n.pair ? api('POST', '/api/pairing/finish', {codec: n.codec, name: name}) :
    api('POST', '/api/lamps', {name: name, codec: n.codec, id: n.id, index: n.index});
  req.then(function (r) {
    S.busy.name = false;
    if (r.ok) {
      n.done = true;
      if (n.pair) S.pairing = null;
      putLamp(r.data);
      toast(t('addedToast', {name: name}));
      if (S.info.mode === 'setup') go('lamp1'); else nav('#lamp/' + enc(r.data.uid));
    } else if (r.error === 'no_pairing') { toast(t('pairGone')); go('pready'); }
    else S.nerr = errText(r);
    R();
  });
};

// ---- copy and #listen: what the bridge hears -----------------------------------------

// The same screen twice: copying the app's ID in the add flow, and a
// diagnostic tool from Bridge information.
ENTER.copy = ENTER.listen = function (arg, from) {
  // Back from naming a lamp keeps what was heard.
  if (from === 'name' && S.lis) return;
  S.lis = null;
  S.rawOpen = S.scr === 'listen';
  loadLamps().then(R);
  startListen();
};
LEAVE.copy = LEAVE.listen = function (to) {
  if (to !== 'name' && S.lis && S.lis.running) api('DELETE', '/api/listen', undefined, {quiet: 1});
};
function startListen() {
  S.lis = {running: true, remaining_s: 60, heard: [], raw: []};
  S.lastPoll = Date.now();
  api('POST', '/api/listen', {seconds: 60}).then(function (r) {
    if (!r.ok) { S.lis.running = false; fail(r); }
    R();
  });
}
function loadListen() {
  return api('GET', '/api/listen').then(function (r) {
    if (r.ok) { S.lis = r.data; S.lis.rx = Date.now(); }
  });
}
POLL.copy = POLL.listen = [function () { return S.lis && S.lis.running ? 1000 : 0; }, loadListen];
// The name screen keeps listening in the background, so going back finds
// the list up to date.
POLL.name = [function () { return S.newLamp && !S.newLamp.pair && S.lis && S.lis.running ? 3000 : 0; }, loadListen];
A.lisStop = function () {
  api('DELETE', '/api/listen').then(function () { return loadListen(); }).then(R);
};
A.lisAgain = function () { startListen(); };
A.rawTog = function () { S.rawOpen = !S.rawOpen; };

function listenView(diag) {
  var x = S.lis || {}, heard = x.heard || [], raw = x.raw || [], run = !!x.running;
  var h = head(t(diag ? 'lisTitle' : 'copyTitle'), t(diag ? 'lisLead' : 'copyLead'));
  if (!diag) h += '<div class="box">' + T('copyNote') + '</div>';
  h += '<div class="st' + (run ? ' ok' : '') + '" role="status"><span class="dot' + (run ? ' on' : '') + '"></span><span class="tx">' +
    (run ? T('lisLeft', {n: Math.max(0, x.remaining_s || 0)}) : T('lisStopped')) + '</span>' +
    '<button type="button" class="pill" data-a="' + (run ? 'lisStop' : 'lisAgain') + '">' + T(run ? 'stop' : 'lisAgain') + '</button></div>';
  h += hd(t('heardHd'));
  if (!heard.length) {
    h += card(run ? skel(t('lisWaiting'), 2) : '<div class="r"><span class="tx t2" style="margin:0">' + T('heardNone') + '</span></div>', 't0');
  } else h += card(heard.map(heardRow).join(''), 't0');
  h += '<button type="button" class="disc' + (S.rawOpen ? ' open' : '') + '" data-a="rawTog" aria-expanded="' + !!S.rawOpen + '" aria-controls="rawl">' +
    '<span>' + Tn('rawHd', raw.length) + '</span>' + CHEV + '</button>';
  if (S.rawOpen) {
    h += '<div id="rawl">' + card(raw.length ? raw.map(rawRow).join('') : '<div class="r"><span class="tx t2" style="margin:0">' + T('rawNone') + '</span></div>', 't0') +
      '<p class="note">' + T('rawNote') + '</p></div>';
  }
  return h;
}
V.copy = function () { return listenView(false); };
V.listen = function () { return listenView(true); };

function heardRow(e, i) {
  var fid = famOf(e.codec), f = famName(fid), l = e.lamp_uid && lampOf(e.lamp_uid), el = (e.age_s || 0) + since(S.lis && S.lis.rx);
  var meta = [te('op.', e.last_op, {cmd: hex(e.cmd, 2)}), tn('times', e.count || 0), rssiShort(e.rssi), ago('agoAt', el)].filter(function (x) { return x; }).join(' · ');
  var h = '<div class="r tr">' + famMono(fid) + '<span class="tx"><span class="t1">' + esc(f) +
    (e.encodable ? '' : ' <span class="bdg bn">' + T('remoteBdg') + '</span>') + '</span>' +
    '<span class="t2"><span class="mono">' + esc(hex(e.id)) + '</span> · ' + T('groupV', {n: e.index}) + ' · <span class="mono">' + esc(e.codec) + '</span></span>' +
    '<span class="t2">' + esc(meta) + '</span>';
  if (e.lamp_uid) {
    h += '<span class="bdg bo"' + langAttr(l && l.name) + '>' + T('controlsLamp', {name: l ? l.name : e.lamp_uid}) + '</span>';
  } else {
    h += '<span class="acts">' + (e.encodable ? '<button type="button" class="pill pri" data-a="copyAdd" data-v="' + i + '">' + T('addAsLamp') + '</button>' : '') +
      '<button type="button" class="pill" data-a="followAsk" data-v="' + i + '">' + T('controls') + '</button></span>';
  }
  return h + '</span></div>';
}
function rssiShort(r) { return r == null ? '' : t('u.dbm', {n: r}); }
function rawRow(x) {
  return '<div class="r tr"><span class="tx"><span class="t1 mono" style="font-size:14px">' + esc(x.addr) + '</span>' +
    '<span class="t2">' + esc([rssiShort(x.rssi), tn('times', x.count || 0), ago('agoAt', (x.age_s || 0) + since(S.lis && S.lis.rx))].join(' · ')) + '</span>' +
    '<span class="hex">' + esc(String(x.data || '').toUpperCase().replace(/(..)(?!$)/g, '$1 ')) + '</span></span></div>';
}
function heardAt(i) { return ((S.lis || {}).heard || [])[+i]; }
function copyAs(e) {
  S.newLamp = {pair: false, codec: e.codec, id: e.id, index: e.index, from: S.scr};
  go('name');
}
A.copyAdd = function (i) { var e = heardAt(i); if (e) copyAs(e); };
// Pick the lamp this sender controls: its commands then move that lamp's
// state too.
A.followAsk = function (i) {
  var e = heardAt(i);
  if (e) S.sheet = {k: 'follow', e: e};
};
SHEETS.follow = function (sh) {
  var l = S.lamps || [], e = sh.e, h = sheetHead(t('followTitle'), t('followLead', {id: hex(e.id)}));
  if (!l.length) {
    return h + '<p class="note">' + T('followNoLamps') + '</p><div class="ac">' +
      (e.encodable ? btn(t('addAsLamp'), 'followAdd') : '') + btn(t('closeBtn'), 'close', {cls: 'b2 mt'}) + '</div>';
  }
  h += card(l.map(function (x) {
    var full = (x.follow || []).length >= 4;
    return '<button type="button" class="r" data-a="followGo" data-v="' + esc(x.uid) + '"' + dis(full || sh.busy) + '>' + lampTile(x) +
      '<span class="tx"><span class="t1 el"' + langAttr(x.name) + '>' + esc(x.name) + '</span>' + (full ? '<span class="t2">' + T('followFull') + '</span>' : '') + '</span>' + CHEV + '</button>';
  }).join(''), 'm16');
  return h + errLine(sh.err) + '<div class="row2">' + btn(t('cancel'), 'close', {cls: 'b2'}) + '</div>';
};
A.followAdd = function () { copyAs(S.sheet.e); };
A.followGo = function (uid) {
  var sh = S.sheet, e = sh.e;
  sh.busy = true;
  api('POST', '/api/lamps/' + enc(uid) + '/follow', {codec: e.codec, id: e.id, index: e.index}).then(function (r) {
    sh.busy = false;
    if (r.ok) {
      putLamp(r.data);
      S.sheet = null;
      e.lamp_uid = uid;
      toast(t('followed', {name: r.data.name}));
    } else if (r.error === 'follow_limit') sh.err = t('followFull');
    else sh.err = errText(r);
    R();
  });
};
