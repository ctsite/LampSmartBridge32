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
  if (!menu) return;
  document.addEventListener('click', function (e) {
    if (menu.open && !menu.contains(e.target)) menu.open = false;
  });
  document.addEventListener('keydown', function (e) {
    if (e.key === 'Escape' && menu.open) { menu.open = false; menu.querySelector('summary').focus(); }
  });
})();
