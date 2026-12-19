// SPDX-License-Identifier: GPL-3.0-or-later
//
// First-time setup: welcome to joined on the hotspot, then the admin
// password, the first lamp and done on the home network. The Wi-Fi
// screens double as Change Network from Bridge information, and the first
// lamp opens the same add-a-lamp flow as the settings pages (lamps.js).

// ---- welcome -------------------------------------------------------------

V.welcome = function () {
  var h = '<div class="hero app">' + ic('hero', 52) + '</div><h1 class="big">' + T('welcomeTitle') + '</h1><p class="lead">' +
    T('welcomeLead') + '</p><div class="card" style="margin-top:28px">';
  for (var i = 1; i <= 6; i++) {
    h += '<div class="r"><span class="num">' + i + '</span><span class="tx"><span class="t1" style="font-size:16px">' + T('intro' + i) +
      '</span><span class="t2">' + T('intro' + i + 'Sub') + '</span></span></div>';
  }
  return h + '</div><div class="grow"></div>' + btn(t('start'), 'start') +
    '<p class="note ctr">' + T('hotspotLine', {id: S.info.bridge_id || ''}) + '</p>';
};
A.start = function () { go('wifi'); };

// ---- wifi ----------------------------------------------------------------

ENTER.wifi = function () { scan(); };
function scan() {
  S.scanning = true;
  api('POST', '/api/wifi/scan').then(function (r) {
    if (!r.ok && r.status) { S.scanning = false; fail(r); }
  });
}
A.scan = scan;
POLL.wifi = [1000, function () {
  if (!S.scanning) return Promise.resolve();
  return api('GET', '/api/wifi/scan').then(function (r) {
    if (r.ok) { S.nets = r.data.networks || []; S.scanning = !!r.data.scanning; }
  });
}];

function bars(level) {
  var o = function (n) { return level >= n ? '1' : '.22'; };
  return '<svg width="20" height="16" viewBox="0 0 20 16" role="img" aria-label="' + T('sig' + level) + '" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">' +
    '<path d="M1.5 5.5a12 12 0 0 1 17 0" opacity="' + o(3) + '"/><path d="M4.5 8.6a7.6 7.6 0 0 1 11 0" opacity="' + o(2) + '"/>' +
    '<path d="M7.5 11.6a3.4 3.4 0 0 1 5 0"/><circle cx="10" cy="14.2" r="1.3" fill="currentColor" stroke="none"/></svg>';
}
var LOCK = '<svg width="13" height="17" viewBox="0 0 13 17" role="img" aria-label="%"><rect x="1" y="7" width="11" height="9" rx="2" fill="var(--sub)"/>' +
  '<path d="M3.5 7V5a3 3 0 0 1 6 0v2" fill="none" stroke="var(--sub)" stroke-width="1.8"/></svg>';

// Change Network (S.chg) says first that the bridge leaves its network.
function chgLead() { return t('chgLead', {net: S.bi && S.bi.wifi && S.bi.wifi.ssid || ''}); }
V.wifi = function () {
  var h = head(t('wifiTitle'), S.chg ? chgLead() : t(S.info.mode === 'setup' ? 'wifiLead' : 'wifiLost')) + '<div class="lh"><span>' + T('nearby') + '</span><button type="button" class="tl" data-a="scan"' +
    dis(S.scanning) + '>' + T('rescan') + '</button></div><div class="card t0">';
  var nets = S.nets || [];
  if (S.scanning && !nets.length) h += skel(t('scanning'), 3);
  else if (S.scanning) h += wait(t('scanning'));
  else if (!nets.length) h += '<div class="wait">' + T('noNets') + '</div>';
  else nets.forEach(function (n, i) {
    var lvl = Math.max(1, Math.min(3, n.level || 1));
    h += '<button type="button" class="r" data-a="pick" data-v="' + i + '" style="min-height:54px"><span class="tx el" style="font-size:17px"' +
      langAttr(n.ssid) + '>' + esc(n.ssid) + '</span>' + (n.secure ? LOCK.replace('%', T('secured')) : '') + bars(lvl) + CHEV + '</button>';
  });
  // A hidden network, or one the scan missed.
  return h + link(t('otherWifi'), 'pick', -1) + '</div><div class="box">' + T('wifiTip') + '</div>';
};
A.pick = function (i) {
  var n = (S.nets || [])[+i] || {secure: 1};
  S.other = i < 0;
  S.ssid = n.ssid;
  S.secure = !!n.secure;
  S.v.pw = '';
  S.show.pw = false;
  if (n.secure) { go('pw'); S.focusId = S.other ? 'ssid' : 'pw'; } else go('connecting');
};

// ---- pw ------------------------------------------------------------------

// Other Network asks for the name too, 1 to 32 bytes; its password may
// stay empty for an open network.
V.pw = function () {
  var o = S.other, n = encodeURIComponent(S.v.ssid || '').replace(/%../g, '.').length, p = (S.v.pw || '').length;
  return head(o ? t('otherTitle') : t('pwTitle', {net: S.ssid}), t('pwLead')) + '<form class="col" data-f="join">' +
    (o ? '<div class="pw"><label for="ssid">' + T('ssidLbl') + '</label>' + inp('ssid', {max: 32}) + '</div>' : '') +
    pwField('pw', t('pwLabel'), 'current-password', o && t('pwOpen')) + '<div class="grow"></div>' +
    btn(t('connect'), null, {type: 'submit', off: p < 8 && !(o && !p) || o && (!n || n > 32)}) + '</form>';
};
A.join = function () {
  if (S.other) { S.ssid = S.v.ssid; S.secure = !!S.v.pw; }
  go('connecting');
};

// ---- connecting ------------------------------------------------------------

ENTER.connecting = function (resume) {
  S.wifi = {phase: 'joining', ssid: S.ssid};
  S.connFails = 0;
  S.connAt = Date.now();
  clearTimeout(S.connNext);
  S.connNext = 0;
  if (!resume) {
    api('POST', '/api/wifi/connect', {ssid: S.ssid, password: S.secure ? S.v.pw || '' : ''}).then(function (r) {
      if (!r.ok && r.status) { fail(r); go(S.secure ? 'pw' : 'wifi'); }
    });
  }
};
POLL.connecting = [1000, function () {
  return api('GET', '/api/wifi/status', undefined, {timeout: 4000}).then(function (r) {
    if (!r.ok) { S.connFails++; return; }
    S.connFails = 0;
    wifiState(r.data);
  });
}];

// The hotspot may hop channel while the bridge joins, so a failed request
// only means "keep asking". A result counts once the join had time to start.
function wifiState(d) {
  // Before a change of network starts, the bridge still reports the old one.
  if (!d || d.phase === 'idle' || S.connNext || d.ssid && d.ssid !== S.ssid) return;
  var end = d.phase === 'joined' || d.phase === 'failed';
  if (end && Date.now() - S.connAt < 1500) return;
  for (var k in d) if (d[k] != null || k === 'error') S.wifi[k] = d[k];
  if (d.phase === 'joined') S.connNext = setTimeout(function () { S.connNext = 0; go('joined'); }, 900);
  else if (d.phase === 'failed') S.connNext = setTimeout(function () { S.connNext = 0; go('error'); }, 1500);
}

V.connecting = function () {
  var w = S.wifi, ph = w.phase, e = w.error;
  // The bridge reports no separate address phase: a join that failed for
  // want of an address got past the password.
  var r1 = ph === 'failed' ? (e === 'no_ip' ? 'done' : 'fail') : ph === 'joined' ? 'done' : 'active';
  var r2 = ph === 'joined' ? 'done' : ph === 'failed' && e === 'no_ip' ? 'fail' : 'todo';
  var rows = [[r1, t('conn1', {net: S.ssid}), t('conn1Sub')], [r2, t('conn2'), t('conn2Sub')]];
  var h = '<div class="hero" style="background:none">' + spin(64) + '</div><h1>' + T('connTitle') + '</h1><p class="lead">' + esc(S.chg ? chgLead() : t('connLead')) + '</p><div class="card" style="margin-top:28px">';
  rows.forEach(function (r) {
    h += '<div class="r"><span style="width:26px;display:flex;justify-content:center">' + mark(r[0]) + '</span><span class="tx"><span class="t1' +
      (r[0] === 'fail' ? ' bad' : '') + '" style="font-size:16px">' + esc(r[1]) + '</span><span class="t2">' + esc(r[2]) + '</span></span></div>';
  });
  h += '</div>';
  if (S.connFails > 4) h += '<p class="note ctr">' + (S.chg ? T('chgLost', {net: S.ssid, host: localName(S.info.hostname)}) : T('connLost', {id: S.info.bridge_id || ''})) + '</p>';
  return h;
};
// The bridge's .local name, whether it reports the suffix or not.
function localName(h) { return h && h.indexOf('.') < 0 ? h + '.local' : h || ''; }

// ---- error -----------------------------------------------------------------

V.error = function () {
  var e = S.wifi.error;
  if (e !== 'not_found' && e !== 'no_ip') e = 'wrong_password';
  var x = tl('ew.' + e, {net: S.ssid});
  var h = '<div class="hero badc">' + ic('bang', 36) + '</div><h1>' + esc(x[0]) + '</h1><p class="lead">' + esc(x[1]) + '</p>' +
    '<div class="card tips" style="margin-top:26px"><div class="h">' + T('tryThis') + '</div>';
  for (var i = 3; i < x.length; i++) h += '<div>' + esc(x[i]) + '</div>';
  return h + '</div><div class="grow"></div>' + btn(x[2], 'retry', {v: e}) + btn(t('otherNet'), 'otherNet', {cls: 'b3'});
};
A.retry = function (e) {
  if (e === 'no_ip') go('connecting');
  else if (e === 'not_found') go('wifi');
  else { go(S.secure ? 'pw' : 'wifi'); S.focusId = 'pw'; }
};
A.otherNet = function () { go('wifi'); };

// ---- joined ----------------------------------------------------------------

ENTER.joined = function () {
  api('GET', '/api/wifi/status').then(function (r) { if (r.ok) S.wifi = r.data; });
};
function joinedAt() {
  var w = S.wifi || {};
  return {ip: w.ip, host: localName(w.hostname || S.info.hostname), net: w.ssid || S.ssid || ''};
}
// The page moves to the bridge's home address once the bridge says this
// phone reaches it from the home network, not through the hotspot.
POLL.joined = [2000, function () {
  var a = joinedAt();
  if (!a.ip) return Promise.resolve();
  return reach('http://' + a.ip).then(function (d) { if (d && d.via === 'home') location.href = 'http://' + a.ip + '/'; });
}];

V.joined = function () {
  var a = joinedAt(), set = S.info.mode !== 'setup' && !S.chg;
  var h = '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + (set ? T('joinedSetTitle') : T('joinedTitle', {net: a.net})) + '</h1>' +
    '<p class="lead">' + T('joinedLead') + '</p>';
  if (a.ip) {
    h += '<a class="addr" href="http://' + esc(a.ip) + '/">http://' + esc(a.ip) + (a.host ? '<small>' + T('joinedAlt', {host: a.host}) + '</small>' : '') + '</a>';
  }
  h += steps([t('joinedStep1', {net: a.net}), t('joinedStep2')]) +
    '<div class="live" style="margin:18px 0 0 4px">' + spin(16) + '<span>' + T('joinedWait', {net: a.net}) + '</span></div>' +
    (S.chg ? '' : '<p class="note">' + T('joinedKeep') + '</p>') + '<div class="grow"></div>';
  if (!set) h += btn(t('otherNet'), 'otherNet', {cls: 'b3'});
  return h;
};

// ---- lamp1: the first lamp ----------------------------------------------------

ENTER.lamp1 = function () { loadLamps().then(R); };
V.lamp1 = function () {
  var l = S.lamps;
  if (!l) return head(t('lamp1Title')) + card(skel(t('loading')), 'm24');
  if (!l.length) {
    return '<div class="hero app">' + ic('hero', 52) + '</div><h1>' + T('lamp1Title') + '</h1><p class="lead">' + T('lamp1Lead') + '</p>' +
      '<div class="box">' + T('lamp1Note') + '</div><div class="grow"></div>' + btn(t('addLamp'), 'addLamp') + btn(t('later'), 'later', {cls: 'b3'});
  }
  var h = head(tn('lamp1Added', l.length)) + card(l.map(function (x) {
    return '<div class="r">' + lampTile(x) + '<span class="tx"><span class="t1 el"' + langAttr(x.name) + '>' + esc(x.name) + '</span>' +
      '<span class="t2">' + esc(x.codec) + ' · ' + esc(hex(x.id)) + '</span></span></div>';
  }).join('') + link(t('addAnother'), 'addLamp', null, '', ic('plus', 22)), 'm24');
  return h + '<div class="grow"></div>' + btn(t('cont'), 'later');
};
A.addLamp = function () { go('add'); };
A.later = function () { go('hk'); };

// ---- done ------------------------------------------------------------------

// Reaching done ends setup: the settings pages take over, and the hotspot
// turns off five minutes later.
ENTER.done = function () {
  finishSetup();
  loadLamps().then(R);
  api('GET', '/api/bridge').then(function (r) { if (r.ok) { S.bi = r.data; S.bi.rx = Date.now(); } R(); });
};
V.done = function () {
  var l = S.lamps || [], w = S.bi && S.bi.wifi || {}, host = localName(w.hostname || S.info.hostname);
  var h = '<div class="hero okc">' + ic('check', 40) + '</div><h1 class="big">' + T('doneTitle') + '</h1><p class="lead">' +
    Tn('doneLead', l.length) + '</p>';
  h += card(row(t('sumWifi'), w.ssid) + row(t('tab.lamps'), l.map(function (x) { return x.name; }).join(t('listSep')) || t('none')) +
    '<div class="r"><span class="k">' + T('sumPage') + '</span><span class="v">' + esc(host) + '<br>' + esc(w.ip || '') + '</span></div>' +
    row(t('hkName'), S.bi ? hkState(S.bi.homekit).txt : null) + row(t('sumHotspot'), t('hotspotOff')), 'm24');
  h += '<p class="note">' + T('mgmtNote', {host: host}) + '</p><div class="grow"></div>';
  return h + btn(t('openSettings'), 'openSettings', {cls: 'mt', off: S.busy.fin});
};
function finishSetup() {
  if (S.info.mode !== 'setup') return Promise.resolve(true);
  S.busy.fin = true;
  return api('POST', '/api/setup/finish').then(function (r) {
    S.busy.fin = false;
    R();
    if (r.ok) { S.info.mode = 'normal'; return true; }
    fail(r);
    return false;
  });
}
A.openSettings = function () {
  finishSetup().then(function (ok) { if (ok) { location.hash = '#lamps'; boot(); } });
};
