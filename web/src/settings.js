// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings pages: the admin password, Bridge information, Logs, MQTT and
// Firmware, with Restart and Erase All Settings.

// ---- admin password ------------------------------------------------------------

// The admin password: created first on the home network during setup
// (protect), after a button hold cleared it (create), or later from Bridge
// information on a bridge that went without one (setpw). Going without one
// is offered only from the home network, before anything was decided;
// Bridge information can remove a password later.
V.create = V.protect = V.setpw = function () {
  return '<div class="hero">' + ic('lock', 34) + '</div><h1>' + T('createTitle') + '</h1><p class="lead">' + T('createLead') + '</p>' +
    '<form class="col" data-f="create">' + userField() + pwField('apw', t('adminPw'), 'new-password') + errLine(S.err) +
    btn(t('createBtn'), null, {type: 'submit', cls: 'm16', off: (S.v.apw || '').length < 8 || S.busy.login}) +
    (adm() === 'unset' && S.info.via === 'home' ? btn(t('skip'), 'skip', {cls: 'b3'}) : '') +
    '<p class="note">' + T('resetNote') + '</p></form>';
};
A.skip = function () { ask(t('noPwTitle'), t('noPwLead'), t('noPwBtn'), 'decline', true); };
A.decline = function () {
  S.busy.ask = true;
  api('POST', '/api/admin/decline', undefined, {quiet: 1}).then(function (r) {
    S.busy.ask = false;
    if (r.ok) { S.sheet = null; boot(); } else fail(r);
    R();
  });
};
A.setPw = function () { S.v.apw = ''; S.show.apw = false; S.err = null; go('setpw'); };
V.login = function () {
  var wait = S.retryAt && S.retryAt > S.now ? Math.ceil((S.retryAt - S.now) / 1000) : 0;
  return '<div class="hero">' + ic('lock', 34) + '</div><h1>' + T('loginTitle') + '</h1><p class="lead">' + T('loginLead', {name: bridgeName()}) + '</p>' +
    '<form class="col" data-f="login">' + userField() + pwField('apw', t('adminPw'), 'current-password', ' ') +
    errLine(wait ? t('e.too_many_attempts', {n: wait}) : S.err) +
    btn(t('loginBtn'), null, {type: 'submit', cls: 'm16', off: !(S.v.apw || '').length || S.busy.login || wait}) +
    '<p class="note">' + T('resetNote') + '</p></form>';
};
// Lets password managers file the password under this bridge.
function userField() {
  return '<input type="text" name="username" autocomplete="username" value="' + esc(S.info.hostname || bridgeName()) + '" hidden>';
}
A.create = function () { signIn('/api/admin/password'); };
A.login = function () { signIn('/api/login'); };
function signIn(path) {
  S.busy.login = true;
  S.err = null;
  api('POST', path, {password: S.v.apw || ''}, {quiet: 1}).then(function (r) {
    S.busy.login = false;
    if (r.ok) {
      S.v.apw = '';
      boot();
    } else if (r.error === 'password_set') go('login');
    else if (r.error === 'too_many_attempts') S.retryAt = Date.now() + (r.data && r.data.retry_s || 60) * 1000;
    else S.err = errText(r);
    R();
  });
}
A.logout = function () {
  api('POST', '/api/logout', undefined, {quiet: 1}).then(function () {
    S.info.session = false;
    go('login');
  });
};

// ---- Bridge information ----------------------------------------------------------

ENTER.info = function () {
  S.hnErr = null;
  S.hnSet = false;
  loadBridge().then(function () {
    if (S.bi && !S.hnSet) { S.v.hn = String(S.bi.wifi && S.bi.wifi.hostname || S.info.hostname || '').replace(/\.local$/, ''); S.hnSet = true; }
    R();
  });
};
POLL.info = [5000, loadBridge];

// The bridge's name is its hostname: a-z, digits and hyphens, without one at
// either end.
function hostOk(v) { return /^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$/.test(v || ''); }
function hostField() {
  var v = S.v.hn || '', bad = /[^a-z0-9-]/.test(v) || S.hnErr;
  return '<div class="pw" style="margin-top:0"><label for="hn" class="vh">' + T('nameLabel') + '</label>' +
    inp('hn', {flt: 'host', max: 32, bad: bad, desc: 'hn-e'}) + '<span class="sfx">.local</span></div>' +
    (bad ? '<p class="fe" id="hn-e" role="alert">' + T('hostBad') + '</p>' : '');
}
function curHost() { return String(S.bi && S.bi.wifi && S.bi.wifi.hostname || S.info.hostname || '').replace(/\.local$/, ''); }
// Saves the name, or the default one (null). A page open at the old .local
// name follows it there, where a bridge with a password asks to sign in
// again.
function saveHost(v) {
  var old = localName(curHost());
  S.busy.hn = true;
  api('PUT', '/api/network', {hostname: v}).then(function (r) {
    S.busy.hn = false;
    if (r.ok) {
      if (v && location.hostname === old) waitRestart(t('waitMove'), '#info', 'http://' + v + '.local');
      else {
        toast(t('saved'));
        loadBridge().then(refreshInfo).then(function () { S.v.hn = curHost(); R(); });
      }
    } else if (r.error === 'bad_hostname') S.hnErr = 1;
    else fail(r);
    R();
  });
}
function refreshInfo() {
  return api('GET', '/api/info', undefined, {quiet: 1}).then(function (r) { if (r.ok) setInfo(r.data); });
}
A.hnDef = function () { saveHost(null); };
A.hnSave = function () { saveHost(S.v.hn); };
A.chgNet = function () { S.chg = true; go('wifi'); };

// Removing the admin password asks for it once more; the bridge then goes
// without one, as when it was skipped in setup.
A.pwRmAsk = function () { S.v.rmpw = ''; S.show.rmpw = false; S.sheet = {k: 'pwRm'}; S.focusId = 'rmpw'; };
SHEETS.pwRm = function (sh) {
  return sheetHead(t('pwRmTitle'), t('noPwLead')) + '<form data-f="pwRm" class="col">' + userField() + '<label class="lbl" for="rmpw">' + T('adminPw') + '</label>' +
    inp('rmpw', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) + errLine(sh.err) +
    sheetBtns(t('remove'), null, {type: 'submit', cls: 'bred', off: !S.v.rmpw || sh.busy}) + '</form>';
};
A.pwRm = function () {
  var sh = S.sheet;
  sh.busy = true;
  sh.err = null;
  api('DELETE', '/api/admin/password', {password: S.v.rmpw || ''}, {quiet: 1}).then(function (r) {
    sh.busy = false;
    if (r.ok) { S.sheet = null; S.v.rmpw = ''; toast(t('pwRmDone')); boot(); } else if (r.status === 401) needLogin();
    else if (S.sheet === sh) sh.err = errText(r);
    R();
  });
};

// The language menu again, as a sheet: Bridge information is a long page,
// and the header's menu would open out of sight.
A.langAsk = function () { S.sheet = {k: 'lang'}; };
SHEETS.lang = function () {
  return sheetHead(t('langTitle'), t('langLead')) + card('<div role="radiogroup" aria-label="' + T('langTitle') + '">' + Object.keys(LANGS).map(function (c) {
    return '<button type="button" class="r" role="radio" aria-checked="' + (S.lang === c) + '" lang="' + LANGS[c].html + '" data-a="lang" data-v="' + c + '">' +
      '<span class="tx">' + esc(LANGS[c].name) + '</span><span class="ring"></span></button>';
  }).join('') + '</div>', 'm16') + '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};

V.info = function () {
  var b = S.bi, h = head(t('infoTitle'));
  if (!b) return h + hd(t('loading')) + card(skel(t('loading'), 4), 't0');
  var w = b.wifi || {}, m = b.mqtt || {}, ble = b.ble || {}, v = S.v.hn, pw = adm() === 'set';
  var grp = function (title, rows) { return hd(title) + card(rows, 't0'); };
  h += hd(t('nameLabel')) + hostField() + '<p class="note">' + T('hostNote', {name: hostOk(v) ? v + '.local' : localName(curHost())}) + '</p>' +
    '<div class="row2">' + btn(t('hostDef'), 'hnDef', {cls: 'b2 sm', off: S.busy.hn}) +
    btn(t('save'), 'hnSave', {cls: 'sm', off: !hostOk(v) || v === curHost() || S.busy.hn}) + '</div>';
  h += grp(t('sumWifi'), row(w.ssid, rssiText(w.rssi)) + link(t('chgNet'), 'chgNet'));
  h += grp(t('pwHd'), row(t('adminPw'), t(pw ? 'onV' : 'offV')) + (pw ? link(t('pwRm'), 'pwRmAsk', null, 'bd') : link(t('setPw'), 'setPw')));
  h += grp(t('langTitle'), '<button type="button" class="r" data-a="langAsk"><span class="k">' + T('langTitle') + '</span><span class="v" lang="' +
    LANGS[S.lang].html + '">' + esc(LANGS[S.lang].name) + '</span>' + CHEV + '</button>');
  h += grp(t('ig.fw'), row(t('bi.ver'), b.version) + row('ESP-IDF', b.idf) + row(t('bi.built'), b.build_time));
  h += grp(t('ig.run'), row(t('bk.up'), dur(b.uptime_s + since(b.rx))) + row(t('bi.reason'), te('rr.', b.reset_reason || 'unknown')));
  h += grp(t('ig.hw'), row(t('bi.chip'), tn('chipV', b.cores || 1, {chip: b.chip || ''})) + row(t('bi.flash'), b.flash_mb != null ? t('u.mb', {n: b.flash_mb}) : null) +
    row('PSRAM', t(b.psram ? 'yesV' : 'none')) + row(t('bi.mac'), w.mac) + row(t('bi.id'), S.info.bridge_id));
  h += grp(t('ig.mem'), row(t('bi.heap'), kb(b.heap_free)) + row(t('bi.low'), kb(b.heap_min)));
  h += grp(t('ig.net'), row(t('sumWifi'), w.ssid) + row(t('bk.rssi'), rssiText(w.rssi)) + row(t('bi.chan'), w.channel) +
    row(t('bi.ip'), w.ip) + row(t('bi.host'), localName(w.hostname)));
  var k = hkState(b.homekit);
  h += grp(t('ig.svc'), row(t('tab.mqtt'), mqText(m.state, m.error), mqCls(m.state)) + row(t('hkName'), k.txt, k.cls) + row(t('tab.lamps'), String(b.lamps != null ? b.lamps : '—')) +
    row(t('ble.sent'), ble.sent) + row(t('ble.heard'), ble.heard) + row(t('ble.decoded'), ble.decoded) + link(t('lisTitle'), 'nav', '#listen', '', ic('wave', 22)));
  return h + '<div class="ac">' + btn(copyLabel('info', T('copyInfo')), 'copyInfo', {cls: 'b2 sm', html: 1}) +
    btn(t('restart'), 'restartAsk', {cls: 'b3 bd'}) + '</div>' + card(link(t('erBtn'), 'erAsk', null, 'bd'), 'm16');
};
// Bridge information as text, for a bug report.
A.copyInfo = function () {
  var b = S.bi || {}, x = {};
  for (var k in b) if (k !== 'rx') x[k] = b[k];
  x.bridge_id = S.info.bridge_id;
  x.mode = S.info.mode;
  copyText(JSON.stringify(x, null, 2), 'info');
};
A.restartAsk = function () { ask(t('restartTitle'), t('restartLead'), t('restart'), 'restartGo', true); };
A.restartGo = function () {
  S.busy.ask = true;
  api('POST', '/api/restart').then(function (r) {
    S.busy.ask = false;
    if (r.ok) waitRestart(t('waitRestart'), '#info'); else fail(r);
    R();
  });
};

// Erase all settings, asked three times: what goes, the bridge ID (and the
// password) typed, then 5 s to cancel before the request leaves. Closing
// the sheet stops the count.
A.erAsk = function () { S.v.erid = S.v.erpw = ''; S.show.erpw = false; S.sheet = {k: 'erase', n: 0}; };
A.erNext = function () { S.sheet.n = 1; S.focusId = 'erid'; };
SHEETS.erase = function (sh) {
  var id = S.info.bridge_id || '', pw = adm() === 'set';
  if (sh.n === 2) {
    return sheetHead(t('erTitle')) + '<div class="hero badc">' + (sh.left > 0 ? '<b style="font-size:34px">' + sh.left + '</b>' : spin(40)) +
      '</div><p class="lead ctr" role="status">' + (sh.left > 0 ? T('erCount', {n: sh.left}) : T('waitTitle')) + '</p>' + (sh.left > 0 ? btn(t('cancel'), 'close', {cls: 'b2 mt'}) : '');
  }
  if (!sh.n) {
    return sheetHead(t('erTitle'), t('erLead')) + '<div class="tips">' + tl('erList').map(function (x) { return '<div>' + esc(x) + '</div>'; }).join('') +
      '</div><p class="note">' + T('erAfter', {id: id}) + '</p>' + sheetBtns(t('cont'), 'erNext', {cls: 'bred'});
  }
  return sheetHead(t('erTitle'), t('erType', {id: id})) + '<form data-f="erGo" class="col">' + userField() +
    '<label class="lbl" for="erid">' + T('bi.id') + '</label>' + inp('erid', {cls: 'in mono', max: 8}) +
    (pw ? '<label class="lbl" for="erpw">' + T('adminPw') + '</label>' + inp('erpw', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) : '') + errLine(sh.err) +
    sheetBtns(t('erGo'), null, {type: 'submit', cls: 'bred', off: (S.v.erid || '').toUpperCase() !== id.toUpperCase() || pw && !S.v.erpw}) + '</form>';
};
A.erGo = function () {
  var sh = S.sheet;
  sh.n = 2;
  sh.left = 5;
  sh.err = null;
  var tm = setInterval(function () {
    if (S.sheet !== sh) return clearInterval(tm);
    if (--sh.left > 0) return R();
    clearInterval(tm);
    R();
    api('POST', '/api/factory-reset', {bridge_id: S.v.erid, password: S.v.erpw || ''}, {quiet: 1}).then(function (r) {
      if (r.ok) go('erased'); else if (S.sheet === sh) { sh.n = 1; sh.err = errText(r); }
      R();
    });
  }, 1000);
};
// Nothing more to do here: the bridge has left the network.
V.erased = function () {
  return '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + T('erDone') + '</h1><p class="lead">' + T('erDoneLead', {id: S.info.bridge_id || ''}) + '</p>';
};

// ---- Logs ------------------------------------------------------------------

var LOG_MAX = 500;
// New lines since the last one seen, oldest first. Shown newest first.
function loadLogs() {
  return api('GET', '/api/logs?since=' + (S.logsLoaded ? S.logSeq : 0)).then(function (r) {
    if (!r.ok) return;
    var lines = r.data.lines || [];
    if (!S.logsLoaded) {
      S.logHold = [];
      S.logs = lines.slice().reverse().slice(0, LOG_MAX);
      S.logSeq = lines.length ? lines[lines.length - 1].seq : 0;
      S.logsLoaded = true;
    } else lines.forEach(addLog);
  });
}
// New lines go on top, or into the held list while paused.
function addLog(l) {
  if (l.seq != null && l.seq <= S.logSeq) return;
  S.logSeq = l.seq;
  var into = S.paused ? S.logHold : S.logs;
  into.unshift(l);
  if (into.length > LOG_MAX) into.length = LOG_MAX;
}
ENTER.logs = function () { loadLogs().then(R); };
POLL.logs = [2000, loadLogs];

function logShown(l) {
  var f = S.logF || 'all';
  return f === 'warn' ? l.lv !== 'I' : f === 'err' ? l.lv === 'E' : true;
}
V.logs = function () {
  var f = S.logF || 'all', hold = S.logHold.length;
  var h = '<div class="hdr"><h1 class="big">' + T('logsTitle') + '</h1><span class="pills"><button type="button" class="pill" data-a="copyLogs">' + copyLabel('logs', T('copy')) + '</button>' +
    '<button type="button" class="pill" data-a="pause" aria-pressed="' + !!S.paused + '">' +
    (S.paused ? T('resume') + (hold ? ' · ' + Tn('newLines', hold) : '') : T('pause')) + '</button></span></div><div class="seg" role="group" aria-label="' + T('logFilter') + '">';
  ['all', 'warn', 'err'].forEach(function (k) {
    h += '<button type="button" data-a="logF" data-v="' + k + '" aria-pressed="' + (f === k) + '">' + T('lf.' + k) + '</button>';
  });
  h += '</div><div class="logs" lang="en" translate="no">';
  if (!S.logsLoaded) h += wait(t('loading'));
  S.logs.forEach(function (l) {
    if (!logShown(l)) return;
    h += '<div class="ll"><span class="q">' + esc(l.t) + '</span> <b class="lv-' + esc(l.lv) + '">' + esc(l.lv) + '</b> <span class="g">' + esc(l.tag) +
      '</span> <span>' + esc(l.msg) + '</span></div>';
  });
  return h + '</div><p class="note">' + T('logsNote') + '</p>';
};
A.pause = function () {
  S.paused = !S.paused;
  if (!S.paused) { S.logs = S.logHold.concat(S.logs).slice(0, LOG_MAX); S.logHold = []; }
};
A.logF = function (v) { S.logF = v; };
// The lines shown, oldest first, as they would read on a serial console.
A.copyLogs = function () {
  copyText(S.logs.filter(logShown).slice().reverse().map(function (l) { return l.t + ' ' + l.lv + ' ' + l.tag + ' ' + l.msg; }).join('\n'), 'logs');
};

// ---- MQTT ------------------------------------------------------------------

function mqForm(d) {
  S.v['mq-host'] = d.host || '';
  S.v['mq-port'] = String(d.port || 1883);
  S.v['mq-user'] = d.user || '';
  S.v['mq-pass'] = '';
  S.v['mq-topic'] = d.topic || '';
  S.v['mq-tele'] = String(d.telemetry_s || 60);
  S.mqOn = {en: !!d.enabled, ha: d.ha_discovery !== false};
  S.mqClear = false;
  S.mqErr = null;
  S.dropped = false;
}
ENTER.mqtt = function () {
  S.mq = null;
  api('GET', '/api/mqtt').then(function (r) {
    if (r.ok) { S.mq = r.data; mqForm(r.data); }
    R();
  });
  if (!S.lamps) loadLamps().then(R);
};
// While a save connects, the state is read often; otherwise now and then.
POLL.mqtt = [function () { return S.mqSaving ? 1500 : 10000; }, function () {
  if (S.mqSaving && Date.now() > S.mqSaveUntil) S.mqSaving = false;
  return api('GET', '/api/mqtt').then(function (r) {
    if (!r.ok || !S.mq) return;
    S.mq.state = r.data.state;
    S.mq.error = r.data.error;
    if (r.data.state !== 'connecting') S.mqSaving = false;
  });
}];

function mqField(id, label, o) {
  // A field to fix shows it in its label too: an empty input has no text to colour.
  return '<div class="f' + (o && o.bad ? ' bad' : '') + '"><label for="' + id + '">' + esc(label) + '</label>' + inp(id, o || {}) + '</div>';
}
function mqSw(k, label) {
  return '<div class="f"><label for="mq-' + k + '">' + esc(label) + '</label>' + sw(S.mqOn[k], 'mqSw', k, null, 'mq-' + k) + '</div>';
}

V.mqtt = function () {
  var m = S.mq;
  var h = head(t('tab.mqtt'), t('mqLead'));
  if (!m) return h + hd(t('loading')) + card(skel(t('loading'), 3), 't0');
  var st = m.state || 'off';
  var cls = st === 'connected' ? 'ok' : st === 'connecting' ? 'warn' : st === 'error' ? 'bad' : '';
  h += '<div class="st ' + cls + '" role="status"><span class="dot"></span><span>' + esc(te('ms.', st)) + (st === 'connected' || st === 'connecting' ? ' · ' + esc((m.host || '') + ':' + (m.port || '')) : '') +
    (st === 'error' && m.error ? ' · ' + esc(te('mqErr.', m.error)) : '') + '</span></div>';
  // An empty topic means the default.
  var tp = S.v['mq-topic'] || '', badTp = !/^[A-Za-z0-9_-]{0,32}$/.test(tp), e = S.mqErr;
  var pwSet = m.password && m.password.set && !S.mqClear;
  h += '<div class="card" style="margin-top:10px">' + mqSw('en', t('mf.en')) +
    mqField('mq-host', t('mf.host'), {bad: e === 'host', max: 63}) + mqField('mq-port', t('mf.port'), {mode: 'numeric', flt: 'd5', bad: e === 'port'}) +
    mqField('mq-user', t('mf.user'), {ac: 'off', max: 63}) +
    mqField('mq-pass', t('mf.pass'), {pw: 1, ac: 'new-password', max: 63, ph: pwSet ? t('mqPwSaved') : S.mqClear ? t('mqPwCleared') : ''}) +
    mqField('mq-topic', t('mf.topic'), {flt: 'pfx', max: 32, ac: 'off', ph: m.topic_default || '', bad: badTp || e === 'topic'}) +
    mqField('mq-tele', t('mf.tele'), {mode: 'numeric', flt: 'd4'}) + mqSw('ha', t('mf.ha')) + '</div>';
  // Characters the field took out say why, though what is left is valid.
  var bad = badTp || (S.dropped && !e) ? 'topic' : e;
  if (bad) h += errLine(t(mqWhy(bad)));
  if (pwSet) h += '<button type="button" class="tl" data-a="mqClear" style="align-self:flex-start">' + T('mqPwClear') + '</button>';
  h += btn(S.mqSaving ? t('saving') : t('save'), 'mqSave', {off: S.mqSaving || badTp, cls: 'mt'});
  // Each lamp's own topic part, under the bridge's topic as typed.
  var bt = tp || m.topic_default || m.topic || '', l = S.lamps || [];
  if (bt && l.length) {
    h += hd(t('mqLamps')) + '<div class="topics" translate="no">' + l.map(function (x) {
      return '<div><span' + langAttr(x.name) + '>' + esc(x.name) + '</span><span class="el tp" lang="en">' + esc(bt + '/' + x.topic) + '</span></div>';
    }).join('') + '</div><p class="note">' + T('mqLampsNote') + '</p>';
    h += mqExamples(bt, l[0].topic);
  }
  return h;
};
// Every command, published to the first lamp's own topic, then the
// bridge's query for all its lamps, then what to subscribe to.
function mqExamples(bt, lamp) {
  var dt = bt + '/' + lamp;
  var names = (S.info.scenes || []).map(function (x) { return x.name; }).join(', ');
  var ex = [
    ['ex.power', 'Power', 'ON'], ['ex.dimmer', 'Dimmer', '60'], ['ex.kelvin', 'Kelvin', '3000'], ['ex.ct', 'CT', '250'],
    ['ex.scene', 'Scene', 'Reading'], ['ex.night', 'Night', 'ON'], ['ex.backlog', 'Backlog', 'Power ON; Dimmer 40; Kelvin 2700'],
    ['ex.state', 'State', '']
  ];
  var rows = ex.map(function (e) {
    return mqExRow(t(e[0], {list: names}), 'cmnd/' + dt + '/' + e[1], e[2]);
  });
  rows.push(mqExRow(t('ex.stateAll'), 'cmnd/' + bt + '/State', ''),
    mqExRow(t('ex.result'), 'stat/' + dt + '/RESULT', ''), mqExRow(t('ex.tele'), 'tele/' + dt + '/STATE', ''));
  return hd(t('mqEx')) + '<div class="topics mqx">' + rows.join('') + '</div><p class="note">' + T('mqExNote') + '</p>';
}
function mqExRow(what, topic, payload) {
  return '<div><span class="xd">' + esc(what) + '</span><span class="xc" translate="no" lang="en"><code>' + esc(topic) + '</code>' +
    (payload ? '<code class="pl">' + esc(payload) + '</code>' : '') + '</span></div>';
}
A.mqSw = function (k) { S.mqOn[k] = !S.mqOn[k]; };
function mqWhy(e) { return e === 'topic' ? 'mqBadTopic' : e === 'host' ? 'mqNeedHost' : 'mqBadPort'; }
// A save that fails says so where it is seen, whatever the scroll, and
// puts the cursor in the field to fix; the line under the form stays.
function mqFail() {
  toast(t('mqNotSaved', {why: t(mqWhy(S.mqErr))}));
  S.focusId = 'mq-' + S.mqErr;
}
A.mqClear = function () { S.mqClear = true; S.v['mq-pass'] = ''; };
A.mqSave = function () {
  var v = S.v, o = S.mqOn, port = +v['mq-port'];
  S.mqErr = o.en && !v['mq-host'].trim() ? 'host' : !(port >= 1 && port <= 65535) ? 'port' : null;
  if (S.mqErr) { mqFail(); return; }
  var tele = Math.min(3600, Math.max(10, +v['mq-tele'] || 60));
  v['mq-tele'] = String(tele);
  var body = {enabled: o.en, host: v['mq-host'].trim(), port: port, user: v['mq-user'], topic: v['mq-topic'] || null,
    telemetry_s: tele, ha_discovery: o.ha};
  if (v['mq-pass']) body.password = v['mq-pass']; else if (S.mqClear) body.password = null;
  S.mqSaving = true;
  S.mqSaveUntil = Date.now() + 15000;
  api('PUT', '/api/mqtt', body).then(function (r) {
    if (r.ok) {
      for (var k in body) if (k !== 'password') S.mq[k] = body[k];
      S.mq.password = {set: body.password === undefined ? !!(S.mq.password && S.mq.password.set) : body.password !== null};
      S.mq.state = o.en ? 'connecting' : 'off';
      if (!o.en) S.mqSaving = false;
      v['mq-pass'] = '';
      v['mq-topic'] = S.mq.topic = body.topic || S.mq.topic_default;
      S.mqClear = false;
      S.lastPoll = Date.now() - 500;
    } else {
      S.mqSaving = false;
      S.mqErr = {bad_topic: 'topic', bad_host: 'host', bad_port: 'port'}[r.error] || null;
      if (S.mqErr) mqFail(); else fail(r);
    }
    R();
  });
};

// ---- Firmware --------------------------------------------------------------

function loadFw() {
  var inst = S.fwInst;
  return api('GET', '/api/firmware', undefined, {timeout: 5000, quiet: inst ? 1 : 0}).then(function (r) {
    if (r.ok) S.fw = r.data;
    if (!inst || inst !== S.fwInst) return;
    // A download the page started: once the bridge restarts into it, or
    // stops answering, wait for it as after an upload.
    var ph = r.ok ? r.data.ota && r.data.ota.phase : null;
    if (ph === 'restart' || (!r.ok && !r.status)) {
      S.fwInst = null;
      S.fwAfter = {from: inst.from};
      waitRestart(t('waitUpdate'), '#fw');
    } else if (r.status === 401) {
      // Already back from the restart, which ended the session.
      S.fwInst = null;
      S.fwAfter = {from: inst.from};
      needLogin();
    } else if (ph !== 'download' && ph !== 'verify') S.fwInst = null;
  });
}
// Back from an update: the old version must not show as a rollback while
// the new state loads.
ENTER.fw = function () { if (S.fwAfter) S.fw = null; loadFw().then(R); };
// Phases in which the bridge is taking an image: no second one then.
var FW_BUSY = {download: 1, upload: 1, verify: 1, restart: 1};
POLL.fw = [function () { return S.fwInst || S.fw && S.fw.ota && FW_BUSY[S.fw.ota.phase] ? 2000 : 15000; }, loadFw];

function rejText(e) { return ('rej.' + e) in BASE ? t('rej.' + e) : errText({status: 400, error: e}); }

// An address breaks only after a "/", never inside a word.
function urlRow(k, v) {
  return v ? '<div class="r"><span class="k">' + esc(k) + '</span><span class="v url">' + esc(v).replace(/\//g, '/<wbr>') + '</span></div>' : '';
}
function progress(label, pct, note) {
  var ind = pct == null;
  return '<div class="pc"><div class="hdr"><span class="el">' + esc(label) + '</span><span>' + (ind ? '' : T('u.pct', {n: pct})) + '</span></div>' +
    '<div class="prog' + (ind ? ' ind' : '') + '" role="progressbar" aria-valuemin="0" aria-valuemax="100"' + (ind ? '' : ' aria-valuenow="' + pct + '"') + ' aria-label="' + esc(label) + '">' +
    '<i' + (ind ? '' : ' style="width:' + pct + '%"') + '></i></div><p class="note" style="margin:12px 0 0">' + note + '</p></div>';
}

V.fw = function () {
  var f = S.fw, h = head(t('fwTitle'));
  if (!f) return h + hd(t('loading')) + card(skel(t('loading'), 2), 't0');
  var o = f.ota || {}, up = S.up, chk = S.fwChk;
  h += card(row(t('fk.run'), f.version) + row(t('fk.build'), f.build) + row(t('fk.slot'), f.slot) + urlRow(t('fk.src'), f.source), 'm16');
  var keep = T('fwKeepPower', {v: f.version});
  if (up) return h + progress(up.phase === 'verify' ? t('ph.verify') : t('ph.upload', {f: up.file}), up.phase === 'verify' ? 100 : up.pct, keep);
  // A download, from this page or another one.
  if (o.phase === 'download') return h + progress(t('ph.download', {v: o.version || ''}), o.pct == null ? null : o.pct, keep);
  if (o.phase === 'verify' || o.phase === 'restart') return h + progress(t('ph.verify'), 100, keep);
  // What the last update came to: rejected here, or after the restart.
  if (S.fwAfter && S.fwAfter.from) {
    if (o.phase === 'rejected' || S.fwAfter.from === f.version) h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span><b>' + T('fwBackTitle') + '</b>' + T('fwBack', {v: f.version}) + '</span></div>';
    else h += '<div class="alert g">' + ic('tick', 20) + '<span>' + T('fwDone', {v: f.version}) + '</span></div>';
  }
  var rej = S.fwRej || (o.phase === 'rejected' && o.error && !S.fwAfter ? o.error : null);
  if (rej) {
    h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span><b>' + T('fwRejTitle') + '</b>' + esc(rejText(rej)) +
      '<br><span style="color:var(--sub)">' + T('fwStill', {v: f.version}) + '</span></span></div>';
  }
  if (chk && chk.available) {
    h += '<div class="pc"><div style="font-size:17px;font-weight:600">' + T('fwAvail', {v: chk.latest}) + '</div>' +
      (chk.notes && chk.notes.length ? '<div class="tips" style="padding:4px 0 0">' + chk.notes.map(function (n) { return '<div>' + esc(n) + '</div>'; }).join('') + '</div>' : '') +
      btn(S.busy.inst ? t('fwStarting') : t('fwInstall', {v: chk.latest}), 'fwInstall', {cls: 'sm mt', off: S.busy.inst}) + '</div>';
  }
  var busy = !!FW_BUSY[o.phase];
  h += '<div class="ac">' + btn(S.busy.chk ? t('fwChecking') : t('fwCheck'), 'fwCheck', {cls: 'sm' + (chk && chk.available ? ' b2' : ''), off: S.busy.chk || busy}) +
    btn(t('fwUpload'), 'fwPick', {cls: 'sm b2', off: busy}) + '</div>';
  if (chk && !chk.available) h += '<p class="note">' + (chk.err ? esc(chk.err) : T('fwLatest', {v: chk.latest || f.version})) + '</p>';
  if (busy) h += '<p class="note">' + T('fwBusy') + '</p>';
  return h + '<p class="note">' + T('fwNote', {file: 'lampsmartbridge32-' + f.version + '-' + (f.build || '') + '.bin'}) + '</p><p class="note">' + T('fwSigned') + '</p>';
};
A.fwCheck = function () {
  S.busy.chk = true;
  S.fwRej = null;
  S.fwAfter = null;
  api('POST', '/api/firmware/check', undefined, {timeout: 30000}).then(function (r) {
    S.busy.chk = false;
    S.fwChk = r.ok ? r.data : r.status === 401 ? null : {available: false, err: errText(r)};
    R();
  });
  R();
};
A.fwInstall = function () {
  var v = S.fwChk && S.fwChk.latest, from = S.fw && S.fw.version;
  S.busy.inst = true;
  S.fwRej = null;
  api('POST', '/api/firmware/install', undefined, {timeout: 30000}).then(function (r) {
    S.busy.inst = false;
    if (r.ok) {
      S.fwChk = null;
      S.fwInst = {from: from};
      if (S.fw) S.fw.ota = {phase: 'download', pct: 0, error: null, version: v};
    } else fail(r);
    R();
  });
  R();
};
A.fwPick = function () { document.getElementById('f-bin').click(); };
// Streams the file to the bridge. XMLHttpRequest, because fetch can't
// report upload progress.
function fwUpload(file) {
  S.fwChk = null;
  S.fwAfter = null;
  // A factory image (-factory.bin) is for a first install over USB: it
  // holds the bootloader and partition table too.
  if (/-factory\.bin$/i.test(file.name)) { S.fwRej = 'factory'; R(); return; }
  S.fwRej = null;
  S.up = {phase: 'upload', pct: 0, file: file.name};
  var from = S.fw && S.fw.version;
  var x = new XMLHttpRequest();
  x.open('POST', '/api/firmware/upload');
  x.setRequestHeader('X-LampSmart', '1');
  x.setRequestHeader('Content-Type', 'application/octet-stream');
  x.upload.onprogress = function (e) {
    if (e.lengthComputable && S.up) { S.up.pct = Math.min(100, Math.floor(e.loaded * 100 / e.total)); R(); }
  };
  x.upload.onload = function () { if (S.up) { S.up.phase = 'verify'; S.up.pct = 100; R(); } };
  x.onload = function () {
    var d = null;
    try { d = JSON.parse(x.responseText); } catch (e) { d = null; }
    S.up = null;
    if (x.status >= 200 && x.status < 300) { S.fwAfter = {from: from}; waitRestart(t('waitUpdate'), '#fw'); }
    else if (x.status === 401) needLogin();
    else S.fwRej = d && d.error || 'http_' + x.status;
    R();
  };
  // No answer after the whole file went up: most likely the bridge is
  // already restarting into it. The firmware page will tell.
  x.onerror = function () {
    var sent = S.up && S.up.phase === 'verify';
    S.up = null;
    if (sent) { S.fwAfter = {from: from}; waitRestart(t('waitUpdate'), '#fw'); } else toast(t('e.network'));
    R();
  };
  x.send(file);
  R();
}
// The outcome of an upload stays until the page is left; signing in again
// after the restart doesn't count.
LEAVE.fw = function (to) { if (!LOGIN_SCREENS[to]) S.fwAfter = S.fwRej = S.fwChk = null; };
