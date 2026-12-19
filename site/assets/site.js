// SPDX-License-Identifier: GPL-3.0-or-later
// The language menu: a language picked here is remembered, so the root page
// stops sending this browser to the page in its own language.
(function () {
  var links = document.querySelectorAll('.lang a[data-lang]');
  for (var i = 0; i < links.length; i++) {
    links[i].addEventListener('click', function () {
      try { localStorage.setItem('lang', this.getAttribute('data-lang')); } catch (e) { /* storage blocked */ }
    });
  }
  // Close the menu on Escape or a click outside it.
  var menu = document.querySelector('details.lang');
  if (menu) {
    document.addEventListener('click', function (e) {
      if (menu.open && !menu.contains(e.target)) menu.open = false;
    });
    document.addEventListener('keydown', function (e) {
      if (e.key === 'Escape' && menu.open) { menu.open = false; menu.querySelector('summary').focus(); }
    });
  }

  // Install page: a link to a closed section (#esptool, #usb) opens it, and
  // the page says so when ESP Web Tools, served from this site, didn't load.
  function openTarget() {
    var el = location.hash.length > 1 && document.getElementById(location.hash.slice(1));
    if (el && el.tagName === 'DETAILS') el.open = true;
  }
  window.addEventListener('hashchange', openTarget);
  openTarget();
  var installer = document.querySelector('[data-installer]');
  if (installer) {
    window.addEventListener('load', function () {
      if (!window.customElements || !customElements.get('esp-web-install-button')) installer.classList.add('ewt-failed');
    });
  }
})();
