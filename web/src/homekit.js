// SPDX-License-Identifier: GPL-3.0-or-later
// HomeKit: the setup step that offers it, and its settings page. The lamps
// show up in the Home app once a controller pairs with the setup code.

function loadHk() {
  return api('GET', '/api/homekit', undefined, {timeout: 6000}).then(function (r) {
    if (r.ok) { S.hk = r.data; S.hk.rx = Date.now(); }
    return r;
  });
}
function hkPaired(h) { return h.paired != null ? h.paired : (h.controllers || 0) > 0; }
// Off, not running, waiting for pairing or paired: from /api/homekit or
// the homekit object of /api/bridge.
function hkState(h) {
  if (!h || !h.enabled) return {txt: t('hs.off'), cls: ''};
  if (!h.running) return {txt: t('hs.down'), cls: 'bad'};
  if (!hkPaired(h)) return {txt: t('hs.waiting'), cls: 'warn'};
  return {txt: tn('hs.paired', h.controllers || 0), cls: 'ok'};
}
function hkErr(h) { return h && h.enabled && !h.running ? te('hkErr.', h.error || 'failed') : ''; }

// The setup code's QR modules: base64, row by row, one bit per module,
// most significant bit first, each row padded to whole bytes. One path,
// a run of dark modules per subpath, with the 4-module quiet zone.
function qrSvg(q, label) {
  var raw, n = q && q.size, d = '';
  try { raw = atob(q.modules); } catch (e) { return ''; }
  if (!n || raw.length < n * Math.ceil(n / 8)) return '';
  var per = Math.ceil(n / 8);
  for (var y = 0; y < n; y++) {
    for (var x = 0; x < n;) {
      var on = function (i) { return raw.charCodeAt(y * per + (i >> 3)) & (0x80 >> (i & 7)); };
      if (!on(x)) { x++; continue; }
      var x0 = x;
      while (x < n && on(x)) x++;
      d += 'M' + (x0 + 4) + ' ' + (y + 4) + 'h' + (x - x0) + 'v1h-' + (x - x0) + 'z';
    }
  }
  var s = n + 8;
  return '<svg class="qr" viewBox="0 0 ' + s + ' ' + s + '" role="img" aria-label="' + esc(label) + '" shape-rendering="crispEdges">' +
    '<rect width="' + s + '" height="' + s + '" fill="#fff"/><path fill="#000" d="' + d + '"/></svg>';
}
// The code to scan or type into the Home app.
function hkCode(h, scan) {
  var code = h.code || '';
  return '<div class="hkc">' + (h.qr ? qrSvg(h.qr, t('hkQr', {code: code})) : '') +
    '<div class="code mono" translate="no">' + esc(code) + '</div>' +
    (scan ? '<p class="lead">' + T('hkScan') + '</p>' : '') + '</div>';
}
function hkErrLine(h) {
  var e = hkErr(h);
  return e ? '<div class="alert w" role="alert"><span class="warn">' + ic('bang', 22) + '</span><span class="tx">' + esc(e) + '</span></div>' : '';
}

// ---- hk: the setup step -----------------------------------------------------

ENTER.hk = function () {
  S.hkPick = false;
  loadHk().then(function (r) {
    // Back on this step with HomeKit already on: straight to its code.
    if (r.ok && S.hk.enabled) S.hkPick = true;
    R();
  });
};
// While the code is shown: asking again keeps pairing open, and shows
// when the Home app has added the bridge.
POLL.hk = [function () { return S.hkPick && S.hk && S.hk.running && !hkPaired(S.hk) ? 3000 : 0; }, loadHk];
V.hk = function () {
  var h = S.hk;
  if (!h) return head(t('hkTitle')) + card(skel(t('loading')), 'm24');
  var top = '<div class="hero app">' + ic('home', 44) + '</div><h1>' + T('hkTitle') + '</h1>';
  if (!S.hkPick) {
    return top + '<p class="lead">' + T('hkLead') + '</p><div class="grow"></div>' +
      btn(S.busy.hk ? t('starting') : t('hkUse'), 'hkUse', {off: S.busy.hk}) + btn(t('hkNot'), 'hkNot', {cls: 'b3', off: S.busy.hk});
  }
  if (!h.running) return top + hkErrLine(h) + '<p class="note">' + T('hkLater') + '</p><div class="grow"></div>' + btn(t('cont'), 'hkDone');
  var paired = hkPaired(h);
  return top + (paired ? '<div class="alert g">' + ic('tick', 20) + '<span>' + T('hkAdded') + '</span></div>' : hkCode(h, true) +
    '<p class="note">' + T('hkOpenNote') + '</p>') + '<div class="grow"></div>' + btn(t('hkDoneBtn'), 'hkDone', {cls: 'mt'});
};
A.hkUse = function () {
  S.busy.hk = true;
  api('PUT', '/api/homekit', {enabled: true}).then(function (r) {
    S.busy.hk = false;
    if (r.ok && r.data) { S.hk = r.data; S.hk.rx = Date.now(); S.hkPick = true; } else fail(r);
    R();
  });
};
A.hkNot = function () {
  S.busy.hk = true;
  api('PUT', '/api/homekit', {enabled: false}).then(function (r) {
    S.busy.hk = false;
    if (!r.ok) fail(r);
    // On before (Back from its code): turning it off restarts the bridge.
    else if (r.data && r.data.restart) waitRestart(t('waitHk'), '');
    else go('done');
    R();
  });
};
A.hkDone = function () { go('done'); };

// ---- #homekit: the settings page ---------------------------------------------

ENTER.homekit = function () { S.hk = null; S.hkShow = false; loadHk().then(R); };
POLL.homekit = [function () { return S.hk && S.hk.running && !hkPaired(S.hk) ? 3000 : 15000; }, loadHk];
V.homekit = function () {
  var h = S.hk, out = head(t('hkTitle'), t('hkPageLead'));
  if (!h) return out + card(skel(t('loading'), 2), 'm24');
  var st = hkState(h), paired = h.running && hkPaired(h);
  out += card('<div class="r"><span class="tx">' + T('hkName') + '</span>' + sw(h.enabled, 'hkToggle', null, t('hkName'), null, S.busy.hk) + '</div>' +
    row(t('hkStatus'), st.txt, st.cls) + (paired ? row(t('hkCtl'), String(h.controllers || 0)) : ''), 'm24');
  out += hkErrLine(h);
  if (h.running && !paired) out += hkCode(h, true) + '<p class="note">' + T('hkOpenNote') + '</p>';
  if (paired) {
    out += S.hkShow ? hkCode(h, false) + btn(t('hkHideCode'), 'hkShow', {cls: 'b3'}) : btn(t('hkShowCode'), 'hkShow', {cls: 'b2 sm mt'});
    out += '<p class="note">' + T('hkPairedNote') + '</p>';
  }
  if (h.running) out += card(link(t('hkRm'), 'hkRmAsk', null, 'bd'), 'm24');
  return out;
};
A.hkShow = function () { S.hkShow = !S.hkShow; };
A.hkToggle = function () {
  var h = S.hk;
  if (!h) return;
  // HomeKit only stops with a restart.
  if (h.enabled && h.running) return ask(t('hkOffTitle'), t('hkOffLead'), t('hkOffBtn'), 'hkOffGo', true);
  hkPut(!h.enabled);
};
A.hkOffGo = function () { hkPut(false); };
function hkPut(on) {
  S.busy.hk = S.busy.ask = true;
  api('PUT', '/api/homekit', {enabled: on}).then(function (r) {
    S.busy.hk = S.busy.ask = false;
    S.sheet = null;
    if (!r.ok) fail(r);
    else if (r.data && r.data.restart) waitRestart(t('waitHk'), '#homekit');
    else { S.hk = r.data; S.hk.rx = Date.now(); }
    R();
  });
}
A.hkRmAsk = function () { ask(t('hkRmTitle'), t('hkRmLead'), t('hkRmBtn'), 'hkRmGo', true); };
A.hkRmGo = function () {
  S.busy.ask = true;
  api('DELETE', '/api/homekit/pairings').then(function (r) {
    S.busy.ask = false;
    S.sheet = null;
    if (r.ok) waitRestart(t('waitHk'), '#homekit'); else fail(r);
    R();
  });
};
