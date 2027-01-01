// ---- 4.66 numeric inputs: custom up/down stepper (native spinner removed in CSS) ----
// Every <input type="number"> gets a small shell: the box keeps its own width rules and
// two stacked arrow keys are attached to its right edge, matching the box height. Works
// for static fields as well as rows added later (review panel, link window, settings).
(function () {
  if (typeof document === 'undefined' || !document.body) return;

  function arrowsTitle() {
    try { if (typeof S !== 'undefined' && S.lang === 'en') return ['Increase', 'Decrease']; } catch (e) {}
    return ['增加', '减小'];
  }

  function decimalsOf(num) {
    var s = String(num);
    if (!isFinite(num)) return 0;
    if (s.indexOf('e-') >= 0) {
      var p = s.split('e-');
      return Math.min(8, (+p[1] || 0) + ((p[0].split('.')[1] || '').length));
    }
    var i = s.indexOf('.');
    return i < 0 ? 0 : Math.min(8, s.length - i - 1);
  }

  function stepOnce(inp, dir) {
    if (!inp || inp.disabled || inp.readOnly) return;
    var step = parseFloat(inp.step);
    if (!isFinite(step) || step <= 0) step = 1;
    var hasMin = inp.min !== '' && isFinite(parseFloat(inp.min));
    var hasMax = inp.max !== '' && isFinite(parseFloat(inp.max));
    var min = hasMin ? parseFloat(inp.min) : -Infinity;
    var max = hasMax ? parseFloat(inp.max) : Infinity;
    var cur = parseFloat(inp.value);
    if (!isFinite(cur)) cur = hasMin ? min : (hasMax ? max : 0);
    var dec = Math.max(decimalsOf(step), hasMin ? decimalsOf(min) : 0, hasMax ? decimalsOf(max) : 0);
    var nv = cur + dir * step;
    if (nv < min) nv = min;
    if (nv > max) nv = max;
    var pw = Math.pow(10, dec);
    nv = Math.round(nv * pw) / pw;
    var str = String(nv);
    if (str === inp.value) return;
    inp.value = str;
    try { inp.dispatchEvent(new Event('input', { bubbles: true })); } catch (e1) {}
    // Commit 'change' once the rapid clicks / auto-repeat settle: every click updates the
    // displayed value immediately, but only one save/broadcast fires per burst instead of a
    // cross-window JSON round-trip per 0.1 step (which made the field feel sticky).
    if (inp.__nstepChg) clearTimeout(inp.__nstepChg);
    inp.__nstepChg = setTimeout(function () {
      inp.__nstepChg = 0;
      try { inp.dispatchEvent(new Event('change', { bubbles: true })); } catch (e2) {}
    }, 60);
  }

  function bindHold(btn, fn) {
    var t0 = null, rep = null;
    function stop() {
      if (t0) { clearTimeout(t0); t0 = null; }
      if (rep) { clearInterval(rep); rep = null; }
    }
    btn.addEventListener('mousedown', function (e) {
      if (e.button !== undefined && e.button !== 0) return;
      e.preventDefault();
      stop();
      fn();
      t0 = setTimeout(function () {
        rep = setInterval(fn, 70);
      }, 420);
    });
    btn.addEventListener('mouseleave', stop);
    btn.addEventListener('mouseup', stop);
    btn.addEventListener('mousecancel', stop);
    btn.addEventListener('pointerleave', stop);
    btn.addEventListener('pointercancel', stop);
    btn.addEventListener('contextmenu', function (e) { e.preventDefault(); });
    btn.addEventListener('keydown', function (e) {
      if (e.key === ' ' || e.key === 'Enter') { e.preventDefault(); fn(); }
    });
  }

  function wrapInput(inp) {
    if (!inp || inp.__nstep) return;
    var parent = inp.parentNode;
    if (!parent) return;
    if (parent.classList && parent.classList.contains('nstep')) { inp.__nstep = parent; return; }

    var shell = document.createElement('span');
    shell.className = 'nstep';
    parent.insertBefore(shell, inp);
    shell.appendChild(inp);

    var box = document.createElement('span');
    box.className = 'nstep-btns';
    var ttl = arrowsTitle();
    var up = document.createElement('button');
    up.type = 'button'; up.className = 'up'; up.tabIndex = -1;
    up.setAttribute('aria-label', ttl[0]); up.title = ttl[0];
    var dn = document.createElement('button');
    dn.type = 'button'; dn.className = 'dn'; dn.tabIndex = -1;
    dn.setAttribute('aria-label', ttl[1]); dn.title = ttl[1];
    box.appendChild(up); box.appendChild(dn);
    shell.appendChild(box);

    inp.__nstep = shell;
    inp.__nstepBox = box;
    bindHold(up, function () { stepOnce(inp, 1); });
    bindHold(dn, function () { stepOnce(inp, -1); });

    function syncOff() {
      var off = !!(inp.disabled || inp.readOnly);
      if (off !== box.classList.contains('off')) box.classList.toggle('off', off);
    }
    inp.addEventListener('input', syncOff);
    inp.addEventListener('change', syncOff);
    inp.addEventListener('blur', function () {
      if (inp.__nstepChg) {
        clearTimeout(inp.__nstepChg);
        inp.__nstepChg = 0;
        try { inp.dispatchEvent(new Event('change', { bubbles: true })); } catch (eBF) {}
      }
    });
    syncOff();
  }

  function scan(root) {
    var scope = root && root.querySelectorAll ? root : document;
    var list = scope.querySelectorAll('input[type="number"]');
    for (var i = 0; i < list.length; i++) wrapInput(list[i]);
  }

  scan(document);

  try {
    var mo = new MutationObserver(function (muts) {
      for (var i = 0; i < muts.length; i++) {
        var m = muts[i];
        if (m.type === 'childList') {
          for (var j = 0; j < m.addedNodes.length; j++) {
            var n = m.addedNodes[j];
            if (!n || n.nodeType !== 1) continue;
            if (n.matches && n.matches('input[type="number"]')) wrapInput(n);
            scan(n);
          }
        } else if (m.type === 'attributes' && m.target && m.target.__nstepBox) {
          m.target.__nstepBox.classList.toggle('off', !!(m.target.disabled || m.target.readOnly));
        }
      }
    });
    mo.observe(document.documentElement || document.body, {
      childList: true, subtree: true, attributes: true, attributeFilter: ['disabled', 'readonly']
    });
  } catch (eMO) {}
})();
