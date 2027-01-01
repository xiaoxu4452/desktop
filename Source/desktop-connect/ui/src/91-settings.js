// ---- settings window (its own WebView, ?set=1) ------------------------------------------------
// Preferences live in a second WebView window that the host creates (width = 0.4 of the main
// window, same height, fixed ratio). The page runs this same file in SET_MODE: it shows the key
// here only decide whether a card is visible there.
//
// State sharing: the settings page must never write the big gbcalc.settings.v1 snapshot (it would
// clobber engine fields it never touched), so it writes a narrow patch that the main page applies
// on the storage event. Writes are memoised, so an apply never echoes back.
var SETKEY = 'gbcalc.setwin.v1';
// Monotonic stamp of the newest authoritative turnMs edit. Patches from follower windows
// (link / review) may carry a stale copy; only a strictly newer stamp may change S.turnMs.
var __turnStamp = 0;
function turnStampNext() {
  __turnStamp = Math.max(Date.now(), (+__turnStamp || 0) + 1);
  return __turnStamp;
}
var __patchLast = '';
var __mainPatchLast = '';   // memo for the mainSync broadcast (main -> settings window)
var __linkPatchLast = '';   // memo for the link window's settingsPatch (link -> main)

function setPatchNow() {
  var cv = cardVis();
  return {
    lang: S.lang,
    theme: S.theme,
    customBase: S.customBase || '',
    cssVars: S.cssVars || null,
    boardColor: S.boardColor || '',
    pageBgColor: S.pageBgColor || '',
    customColors: S.customColors || null,
    cards: { engine: cv.engine ? 1 : 0, analysis: cv.analysis ? 1 : 0, setup: cv.setup ? 1 : 0,
             hist: cv.hist ? 1 : 0 },
    mode: S.mode, rule: +S.rule, turnMs: +S.turnMs, turnStamp: +__turnStamp || 0,
    aiB: !!S.aiB, aiW: !!S.aiW, bgThink: !!S.bgThink, searchProfile: S.searchProfile, dynTime: S.dynTime !== false,
    cores: +S.cores || 0, hashMB: +S.hashMB || 0,
    variant: S.variant || '', weights: S.weights || '',
    candRange: (S.candRange === undefined || S.candRange === null) ? null : +S.candRange,
    style: styleNow(),
    nbest: +S.nbest || 1, maxDepth: +S.maxDepth || 0, maxNodes: +S.maxNodes || 0,
    showNum: !!S.showNum, previewOn: S.previewOn !== false, undoMark: S.undoMark !== false,
    logOn: S.logOn !== false, codeOn: S.codeOn !== false, coordOn: S.coordOn !== false,
    stoneSound: (S.stoneSound === 'off') ? 'off' : 'place',
    uiFont: fontCfg()
  };
}
// fields the settings window is allowed to write back into the stored snapshot
function setSyncFields() {
  return ['lang', 'theme', 'customBase', 'cssVars', 'boardColor', 'pageBgColor', 'customColors',
          'cards',
          'mode', 'rule', 'turnMs', 'aiB', 'aiW', 'bgThink', 'searchProfile', 'dynTime', 'cores', 'hashMB',
          'variant', 'weights', 'candRange', 'style', 'nbest', 'maxDepth', 'maxNodes', 'showNum', 'previewOn', 'undoMark',
          'logOn', 'codeOn', 'coordOn', 'stoneSound',
          'uiFont'];
}
function setPatchWrite() {
  if (!SET_MODE) return;   // patch key: settings window writes, main pages only read
  try {
    var p = setPatchNow();
    var j = JSON.stringify(p);
    if (j !== __patchLast) {
      __patchLast = j;
      p.seq = Date.now();
      var pj = JSON.stringify(p);
      localStorage.setItem(SETKEY, pj);
      // deterministic channel: the host relays the patch to the other pages (the
      // cross-window storage event proved unreliable between WebView2 controllers)
      if (SET_MODE && HOST) { try { tellHost({ type: 'settingsPatch', patch: pj }); } catch (eP) {} }
    }
    // persistence: merge only the fields this window owns into the stored snapshot,
    // so the main window's play state can never be clobbered from here
    var st = null;
    try { st = JSON.parse(localStorage.getItem(settingsKey()) || 'null'); } catch (e2) { st = null; }
    if (!st || typeof st !== 'object') st = {};
    var ch = false;
    setSyncFields().forEach(function (k) {
      if (S[k] === undefined) return;
      if (JSON.stringify(st[k]) !== JSON.stringify(S[k])) { st[k] = S[k]; ch = true; }
    });
    if (ch) localStorage.setItem(settingsKey(), JSON.stringify(st));
  } catch (e) {}
}
// fromMain: this page is FOLLOWING the main window (mainSync / boot snapshot). Never let a
// followed patch force a mode switch: doing so made the prewarmed settings page rewrite the
// main window's "place" mode back to "pve" whenever it booted a moment late.
function setPatchApply(p, fromMain, skipLook, fromBoot) {
  if (!p) return;
  var langCh = false, lookCh = false, cardCh = false, setupCh = false, engCh = false;
  var fontCh = false;
  var lg = (p.lang === 'en') ? 'en' : (p.lang === 'zh' ? 'zh' : '');
  if (lg && lg !== S.lang) { S.lang = lg; langCh = true; }
  // A SETKEY patch left over from an older session must not repaint the freshly loaded
  // snapshot: the settings window also merges these fields into gbcalc.settings.v1, so at
  // boot the stored snapshot is the newer authority for everything look-related.
  if (!skipLook) {
    if (p.theme && p.theme !== S.theme) { S.theme = p.theme; lookCh = true; }
    if (p.customBase && p.customBase !== S.customBase) { S.customBase = p.customBase; lookCh = true; }
    if (p.cssVars !== undefined &&
        JSON.stringify(p.cssVars || null) !== JSON.stringify(S.cssVars || null)) { S.cssVars = p.cssVars; lookCh = true; }
    if (typeof p.boardColor === 'string' && p.boardColor !== S.boardColor) { S.boardColor = p.boardColor; lookCh = true; }
    if (typeof p.pageBgColor === 'string' && p.pageBgColor !== S.pageBgColor) { S.pageBgColor = p.pageBgColor; lookCh = true; }
    if (p.customColors && JSON.stringify(p.customColors) !== JSON.stringify(S.customColors || null)) {
      S.customColors = p.customColors; lookCh = true;
    }
  }
  if (p.cards) {
    var cv = cardVis();
    ['engine', 'analysis', 'setup', 'hist'].forEach(function (id) {
      var want = p.cards[id] ? 1 : 0;
      if ((cv[id] ? 1 : 0) !== want) { cv[id] = want; cardCh = true; }
    });
  }
  // ---- setup fields (embedded setup card in the settings window) ----
  if (p.mode === 'pve' || p.mode === 'place' || p.mode === 'endgame') {
    if (S.mode !== p.mode) {
      S.mode = p.mode; setupCh = true;
      try { if (S.mode !== 'pve') { G.heat = []; G.nums = []; } } catch (eM) {}
    }
  }
  if (p.rule !== undefined && p.rule !== null && +p.rule >= 0 && +p.rule <= 2 && +p.rule !== +S.rule) {
    S.rule = +p.rule; setupCh = true;
    try { saveRuleGlobal(S.rule); applyRuleHint(); forbiddenMarksInvalidate(); recomputeOver(); } catch (eR) {}
  }
  if (p.turnMs !== undefined && p.turnMs !== null && +p.turnMs >= 200 && +p.turnMs <= 300000) {
    const pt = Math.round(+p.turnMs);
    const ts = +p.turnStamp || 0;
    if (ts > __turnStamp) {
      __turnStamp = ts;
      if (pt !== +S.turnMs) { S.turnMs = pt; setupCh = true; }
    }
  }
  if (typeof p.aiB === 'boolean' || typeof p.aiW === 'boolean') {
    var nb = (typeof p.aiB === 'boolean') ? p.aiB : !!S.aiB;
    var nw = (typeof p.aiW === 'boolean') ? p.aiW : !!S.aiW;
    if (nb !== !!S.aiB || nw !== !!S.aiW) {
      setAiSides(nb, nw); setupCh = true;
      // same semantics as the main window's own aiSideToggle: back to pve, unpause a
      // both-AI game, so the change actually DRIVES the engine, not just the labels
      if (!fromMain) {
        try { if (S.mode !== 'pve') S.mode = 'pve'; } catch (eA1) {}
        try { if (aiVsAi()) S.paused = false; } catch (eA2) {}
        try { coachPauseByAiVsAi(); } catch (eA3) {}
      }
    }
  }
  if (p.bgThink !== undefined && p.bgThink !== null && !!p.bgThink !== !!S.bgThink) {
    S.bgThink = !!p.bgThink; setupCh = true;
    try { if (!S.bgThink) { bgThinkStop(); bgThinkHaltEngine(); } else { BG_AN.done="";bgThinkKick(150); } } catch (eB1) {}
  }
  if (['fast','standard','exact'].includes(p.searchProfile) && S.searchProfile !== p.searchProfile) {
    S.searchProfile=p.searchProfile; setupCh=true;
  }
  if (p.dynTime !== undefined && p.dynTime !== null && !!p.dynTime !== (S.dynTime !== false)) {
    S.dynTime = !!p.dynTime; setupCh = true;
  }
  if (p.cores !== undefined && +p.cores >= 1 && +p.cores !== +S.cores) { S.cores = +p.cores | 0; setupCh = true; engCh = true; }
  if (p.hashMB !== undefined && +p.hashMB >= 16 && +p.hashMB !== +S.hashMB) { S.hashMB = +p.hashMB; setupCh = true; engCh = true; }
  if (typeof p.variant === 'string' && p.variant && p.variant !== S.variant) {
    S.variant = p.variant; setupCh = true; engCh = true;
    try { variantPrefSet(S.variant); } catch (eV1) {}
  }
  if ((p.weights === 'nnue' || p.weights === 'classic') && p.weights !== S.weights) {
    S.weights = p.weights; setupCh = true; engCh = true;
    try { weightsPrefSet(S.weights); } catch (eW1) {}
  }
  if (p.candRange !== undefined && p.candRange !== null && isFinite(+p.candRange) && +p.candRange !== +S.candRange) {
    S.candRange = +p.candRange; setupCh = true; engCh = true;
  }
  if (p.style !== undefined && p.style !== null) {
    var ns = (+p.style === 1 || +p.style === 2) ? +p.style : 0;
    if (ns !== styleNow()) { S.style = ns; setupCh = true; engCh = true; }
  }
  if (p.nbest !== undefined && +p.nbest >= 1 && +p.nbest <= MAX_AN_POINTS && Math.round(+p.nbest) !== +S.nbest) {
    S.nbest = Math.round(+p.nbest); setupCh = true;
  }
  if (p.maxDepth !== undefined && isFinite(+p.maxDepth) && (+p.maxDepth | 0) !== +(S.maxDepth || 0)) {
    S.maxDepth = +p.maxDepth | 0; setupCh = true; engCh = true;
  }
  // maxNodes can exceed 2^31 (node presets go up to 9999999M), so it
  // must never pass through a 32-bit bitwise cast (| 0) — that used to corrupt the value on
  // every patch round-trip and made the settings window show a garbage number.
  if (p.maxNodes !== undefined && isFinite(+p.maxNodes)) {
    var pmn = Math.round(+p.maxNodes) || 0;
    if (pmn !== Math.round(+(S.maxNodes || 0))) { S.maxNodes = pmn; setupCh = true; engCh = true; }
  }
  if (p.showNum !== undefined && p.showNum !== null && !!p.showNum !== !!S.showNum) { S.showNum = !!p.showNum; setupCh = true; }
  if (p.previewOn !== undefined && p.previewOn !== null && !!p.previewOn !== (S.previewOn !== false)) { S.previewOn = !!p.previewOn; setupCh = true; }
  if (p.undoMark !== undefined && p.undoMark !== null && !!p.undoMark !== (S.undoMark !== false)) { S.undoMark = !!p.undoMark; setupCh = true; }
  // The settings window is a separate WebView: without this the stone-sound checkbox only
  // changed the settings page's own S and the main window kept playing placement sounds.
  if (p.stoneSound === 'off' || p.stoneSound === 'place') {
    if (S.stoneSound !== p.stoneSound) {
      S.stoneSound = p.stoneSound; setupCh = true;
      try { sfxApplySelect(); } catch (eSS3) {}
    }
  }
  if (p.logOn !== undefined && p.logOn !== null && !!p.logOn !== (S.logOn !== false)) { S.logOn = !!p.logOn; setupCh = true; }
  if (p.codeOn !== undefined && p.codeOn !== null && !!p.codeOn !== (S.codeOn !== false)) { S.codeOn = !!p.codeOn; setupCh = true; }
  if (p.coordOn !== undefined && p.coordOn !== null && !!p.coordOn !== (S.coordOn !== false)) { S.coordOn = !!p.coordOn; setupCh = true; }
  if (p.uiFont && typeof p.uiFont === 'object') {
    var nf = normalizeFontCfg(p.uiFont);
    if (JSON.stringify(nf) !== JSON.stringify(fontCfg())) { S.uiFont = nf; fontCh = true; }
  }

  if (!langCh && !lookCh && !cardCh && !setupCh && !fontCh) return;
  if (SET_MODE) {   // settings page: light path (no board / engine on this side)
    try { if (lookCh) applyTheme(); } catch (eS1) {}
    try { syncSetSetup(); syncSetKeys(); } catch (eS2) {}
    try { if (fontCh) applyFontPrefs(); } catch (eS3) {}
    // following the main window must not write a patch back: the settings page may still
    // hold a boot-time snapshot and would echo stale play state over the main window.
    if (!fromMain) { try { save(); } catch (eS4) {} }
    return;
  }
  try { if (fontCh) applyFontPrefs(); } catch (eF0) {}
  try { if (lookCh) applyTheme(); } catch (e1) {}
  try { if (cardCh) applyCardVis(); } catch (e2) {}
  try { if (engCh) applyEngineConfig(); } catch (e5) {}
      try { if (!RVA_MODE && !VIS_MODE && (setupCh || langCh)) { refreshUI(); syncSideUI(); } } catch (e3) {}
  try { if (setupCh) applyShowOptions(); } catch (eSO2) {}
  try { if (setupCh) { syncSetSetup(); paint(); } } catch (e6) {}
  // a settings-driven change can hand the move to an engine side: make it move NOW
  try { if (setupCh && !G.busy) maybeAi(); } catch (e8) {}
  try { if (langCh) applyLang(); } catch (e7) {}
  // Follower windows (link / review / vision / chart) only FOLLOW the main window: they must
  // never save on an applied patch, or a lagging copy would echo stale play state (turnMs
  // flickering back on every click). Only the main window re-broadcasts after applying.
  if (!LINK_MODE && !RV_MODE && !VIS_MODE && !RVA_MODE && !RVC_MODE) { try { save(); } catch (e4) {} }
}

// main window: ask the host to raise the settings window (it owns that WebView)
function openSettingsWindow() {
  if (HOST) { tellHost({ type: 'openSettings' }); return; }
  try { window.open('calc.html?set=1', '_blank', 'width=512,height=900'); } catch (e) {}
}

