// ---- engine bridge: one host engine, one in-flight ask, latest request wins ----
// Reply: {cands:[{x,y,score,nodes,winrate,line}], best, timeout, elapsed, nodeCount, superseded, error}.
var LocalAI = (function () {
  var seq = 0, liveSeq = 0;
  var pend = {};
  var capWait = {};
  var hashWait = {};   // pending manual "clear hash table" acknowledgements
          var cur = null, curEv = null, wait = null;
          var ttDirty = false;
  var cfgT = 0, cfgKB = 0;
  var capsCache = null;
  function markTtDirty() { ttDirty = true; }

  function post(o) {
    if (!HOST) return false;
    try { tellHost(o); return true; } catch (e) { return false; }
  }
  function emptyRes(sup, err) {
    return { candidates: [], best: null, timeout: false, elapsed: 0, nodeCount: 0,
             superseded: !!sup, error: err || '' };
  }
  function mapRes(r) {
    r = r || {};
    var cands = (r.candidates || []).map(function (c) {
      var wrKnown = (typeof c.winrateBp === 'number' && c.winrateBp >= 0 && c.winrateBp <= 10000);
      var wr = wrKnown ? c.winrateBp / 10000 : 0.5;
      // Learn the loaded model's value->winrate scale from the engine's own INFO WINRATE
      // (ScalingFactor is model-specific: 200 for the reference 0.43.01 model210901,
      // ~116.37 for the shipped model260809); never assume 200 when converting EVAL.
      var evn = evalNum(c.eval);
      if (wrKnown && isFinite(evn) && Math.abs(evn) < RAPFI_EVAL_MAX && wr > 0.02 && wr < 0.98)
        learnEvalScale(evn, wr);
      return { x: c.x, y: c.y, winrate: wr, wrKnown: wrKnown, eval: c.eval || '', depth: c.depth || 0,
               speed: r.speed || 0, nodes: r.nodes || 0,
               line: (c.pv || []).map(function (p) { return [p[0], p[1]]; }) };
    });
    var best = (r.bestX >= 0 && r.bestY >= 0) ? [r.bestX, r.bestY]
                                              : (cands.length ? [cands[0].x, cands[0].y] : null);
    return { candidates: cands, best: best, timeout: !r.finished && !r.bestEval,
                          side: (r.side === 1 || r.side === 2) ? r.side : 0,
             vct: r.vct | 0, vctAborted: !!r.vctAborted,
             elapsed: r.timeMs || 0, nodeCount: r.nodes || 0, nodes: r.nodes || 0,
             depth: r.depth || 0, superseded: !!r.superseded, error: r.err || '',
             balance: (r.balance && typeof r.balance === 'object') ? r.balance : null };
  }
  function liveOf(job, r) {
    r = r || {};
    var pvs = (r.candidates || []).map(function (c) {
      return { x: c.x, y: c.y, eval: c.eval || '', depth: c.depth || 0,
               speed: r.speed || 0, nodes: r.nodes || 0,
               line: (c.pv || []).map(function (p) { return [p[0], p[1]]; }) };
    });
    return { searching: true, t0: job.t0, cid: job.cid,
                                       lane: (job.lane === 'eval') ? 'eval' : 'main', tag: job.tag,
                                       side: (r.side === 1 || r.side === 2) ? r.side :
                   ((job.q && (job.q.side === 1 || job.q.side === 2)) ? job.q.side : 0),
             speed: r.speed || 0, nodes: r.nodes || 0, depth: r.depth || 0,
             eval: (pvs[0] && pvs[0].eval) || '', best: (pvs[0] ? [pvs[0].x, pvs[0].y] : null),
             pvs: pvs };
  }
  function emitLive(job, r) {
    if (job.liveId == null) return;
                if (job.lane === 'eval') return;
    try { onEngineLive(liveOf(job, r)); } catch (e) {}
  }
  function slotSet(job) {
    if (job.lane === 'eval') curEv = job; else cur = job;
  }
  function slotClear(job) {
    if (job.lane === 'eval') { if (curEv === job) curEv = null; }
    else if (cur === job) cur = null;
  }
  function startJob(job) {
    slotSet(job);
    job.t0 = Date.now();
    job.started = true;
    // A cleared board / new game marks the table dirty: both the AI move and live analysis
    // consume the flag so the engine wipes its transposition table before searching.
    if ((job.op === 'ask' || job.op === 'live') && ttDirty) { job.q.clearHash = true; ttDirty = false; }
    pend[job.id] = job;
    if (!job.noTimer) {
      job.timer = setTimeout(function () {
        slotClear(job);
        delete pend[job.id];
        if (job.op === 'balance') { markTtDirty(); var tr = { moves: [], eval: null, swap: false, error: 'timeout' }; if (job.onEnd) { try { job.onEnd(tr); } catch (e) {} } else job.res(tr); }
        else job.rej(new Error('timeout'));
        pump();
      }, job.timeoutMs);
    }
    if (!post({ engine: 1, op: job.op || 'ask', id: job.id, q: job.q })) {
      clearTimeout(job.timer); delete pend[job.id]; slotClear(job);
      if (job.op === 'balance') { markTtDirty(); var tr2 = { moves: [], eval: null, swap: false, error: 'engine unavailable' }; if (job.onEnd) { try { job.onEnd(tr2); } catch (e) {} } else job.res(tr2); }
      else if (job.onEnd) { try { job.onEnd({ error: 'engine unavailable', stopped: true }); } catch (e) {} }
      else job.rej(new Error('engine unavailable'));
      pump();
    }
  }
  function endJob(job, res) {
    if (!job) return;
                if (job.started && job.op === 'balance') markTtDirty();
    if (job.onEnd) { try { job.onEnd(res || {}); } catch (e) {} return; }
    try { job.res(res); } catch (e) {}
  }
  function stopLiveJob(job) {
    if (!job) return;
    var isEv = (job.lane === 'eval');
    if (wait === job) { wait = null; endJob(job, { stopped: true }); return; }
    var running = isEv ? (curEv === job) : (cur === job);
    if (job.id != null && pend[job.id]) { delete pend[job.id]; clearTimeout(job.timer); running = true; }
    slotClear(job);
                    if (running) { try { post({ engine: 1, op: 'stop', id: ++seq, q: { lane: isEv ? 'eval' : 'main', live: 1 } }); } catch (e) {} }
    endJob(job, { stopped: true });
    pump();
  }
  function pump() {
    if (cur || !wait) return;
    // the AI move has the engine while it thinks - a queued live job must not jump ahead
    if (G.busy && wait.op === 'live') return;
    var j = wait; wait = null; startJob(j);
  }
  function makeJob(body, timeoutMs, res, rej, op) {
    var b = body || {};
        var lane = (b.lane === 'eval') ? 'eval' : 'main';
    var q = { board: b.board,
              side: (b.side === 1 || b.side === 2) ? b.side : 0,
              rule: b.rule | 0,
              budgetMs: Math.max(200, b.turnMs | 0),
                                                                      dyn: (b.dyn === 0) ? 0 : 1,
              matchMs: (b.matchMs > 0) ? (b.matchMs | 0) : 600000,
              key: b.key || 0,
              lane: lane };
    if (op === 'balance') {
      q.topN = 1; q.pondering = false;
      q.mode = (b.mode === 'two') ? 'two' : 'one';
      q.bias = b.bias | 0;
    } else {
                  q.topN = Math.max(1, Math.min(MAX_AN_POINTS, b.topN | 0));
      q.pondering = !b.noPonder;
      if (b.scan) q.mode = 3;
      // VCT (4) / VCF-only (5) reconnaissance: depth = attacker moves, nodes = threat-node cap.
      if (b.mode === 4 || b.mode === 5) {
        q.mode = b.mode;
        q.depth = Math.max(2, Math.min(32, b.depth | 0 || 12));
        q.nodes = Math.max(200000, b.nodes | 0 || 1200000);
        // Explicit attacker perspective (0 = engine side to move) and a wall-clock cap
        // so a deep no-win proof cannot hold the analysis lane forever.
        q.attacker = (b.side === 1 || b.side === 2) ? b.side : 0;
        q.vctTime = Math.max(0, Math.min(60000, b.vctTime | 0 || 0));
        q.noTick = true;
      }
    }
    if (op === 'live' || b.live) { q.live = true; q.pondering = false; }
        if (b.clearHash) q.clearHash = true;
        if (b.noTick) q.noTick = true;
        if (b.deep) q.deep = true;
    if (b.precise) q.precise=true;
    if (b.focusPV) q.focusPV=b.focusPV;
    return { id: ++seq, timer: null, res: res, rej: rej, op: op || 'ask', lane: lane,
             liveId: (b.liveId == null ? null : b.liveId), tag: b.tag || '', cid: b.cid || '',
             exclusive: !!b.exclusive, timeoutMs: timeoutMs || 20000, t0: Date.now(), q: q,
             // streaming jobs (live / live balance / defend scan) have no JS deadline: the
             // host keeps the engine searching until the user stops it or the board changes.
             noTimer: (op === 'live') || !!b.live };
  }
  function submit(job) {
            if (job.lane === 'eval') {
      if (curEv) {
        var oldEv = curEv; curEv = null;
        delete pend[oldEv.id]; clearTimeout(oldEv.timer);
        endJob(oldEv, emptyRes(true));
      }
      startJob(job);
      return;
    }
    if (job.op === 'live') {
                        if (G.busy) {
                                if (wait) endJob(wait, wait.op === 'live' ? { busy: true, stopped: true } : emptyRes(true));
        wait = job; return;
      }
      if (cur) { endJob(job, { busy: true, stopped: true }); return; }
      startJob(job);
      return;
    }
    if (wait) { endJob(wait, emptyRes(true)); wait = null; }
    if (cur && cur.op === 'live') {
      var oldL = cur; cur = null; delete pend[oldL.id]; clearTimeout(oldL.timer);
      try { post({ engine: 1, op: 'stop', id: ++seq, q: {} }); } catch (e) {}
      endJob(oldL, emptyRes(true));
      startJob(job);
      return;
    }
    if (!cur) { startJob(job); return; }
    if (job.exclusive && !cur.exclusive) {
      var old = cur; cur = null; delete pend[old.id];
      clearTimeout(old.timer);
      try { post({ engine: 1, op: 'stop', id: ++seq, q: {} }); } catch (e) {}
      endJob(old, emptyRes(true));
      startJob(job);
      return;
    }
    wait = job;
  }
  function ask(body, timeoutMs) {
    return new Promise(function (res, rej) { submit(makeJob(body, timeoutMs, res, rej, 'ask')); });
  }
  function balance(body, timeoutMs) {
    return new Promise(function (res, rej) { submit(makeJob(body, timeoutMs, res, rej, 'balance')); });
  }
  function caps() {
    return new Promise(function (resolve) {
      var id = ++seq;
      capWait[id] = resolve;
      if (!post({ engine: 1, op: 'caps', id: id, q: {} })) { delete capWait[id]; resolve(null); return; }
      setTimeout(function () {
        if (capWait[id]) { delete capWait[id]; resolve(capsCache); }
      }, 8000);
    });
  }
  function balanceResOf(r) {
    r = r || {};
    var pts = (r.pts || []).map(function (p) { return [p[0], p[1]]; });
    var ev = r.bestEval, num = null;
    if (typeof ev === 'string' && ev) {
      if (/^[+-]?M/.test(ev)) num = (ev.charAt(0) === '-') ? -1000 : 1000;
      else { var n = parseInt(ev, 10); num = isNaN(n) ? null : n; }
    }
    return { moves: pts, eval: num, swap: !!r.swap, error: r.err || '', depth: r.depth || 0,
             balance: (r.balance && typeof r.balance === 'object') ? r.balance : null };
  }
  function onAck(m) {
    if (!m || !m.id) return;
    if (m.op === 'hashclear') {
      var hcb = hashWait[m.id];
      if (hcb) { delete hashWait[m.id]; try { hcb(m.ok !== false); } catch (eHcb) {} }
      try { tellHost({ type: 'hashCleared', ok: m.ok !== false }); } catch (eHc2) {}
      pump();
      return;
    }
    if (m.op === 'caps') {
      var cw = capWait[m.id];
      if (cw) { delete capWait[m.id]; capsCache = m.res || null; cw(capsCache); }
      return;
    }
    var job = pend[m.id];
    if (!job) return;
    delete pend[m.id];
    clearTimeout(job.timer);
    slotClear(job);
    if (job.op === 'balance') {
      var br = balanceResOf(m.res);
      if (m.ok === false && m.err) br.error = String(m.err);
      markTtDirty();
      if (job.onEnd) { try { job.onEnd(br); } catch (e) {} }
      else job.res(br);
      pump();
      return;
    }
    if (job.liveId != null && job.lane !== 'eval') {
                  try { onEngineLive({ lane: 'main', tag: job.tag, searching: false }); } catch (e) {}
    }
    if (m.ok === false) {
      var er = String(m.err || 'engine error');
      if (job.op === 'live' || job.onEnd) {
        endJob(job, { superseded: (er === 'superseded'), stopped: true, error: er });
      } else if (er === 'superseded') job.res(emptyRes(true));
      else if (er === 'search timeout') {
        var tr = (m.res && (m.res.candidates || []).length) ? mapRes(m.res)
                                                            : emptyRes(false, 'search timeout');
        tr.timeout = true;
        job.res(tr);
      }
      else job.rej(new Error(er));
    } else if (job.op === 'live' || job.onEnd) {
      endJob(job, mapRes(m.res));
    } else {
      job.res(mapRes(m.res));
    }
    pump();
  }
  function onTickMsg(m) {
    if (!m || m.phase !== 'tick' || !m.id) return;
    var job = pend[m.id];
    if (!job) return;
    if (m.res) {
      job.last = m.res;
      if (job.onTick) { try { job.onTick(mapRes(m.res)); } catch (e) {} }
    }
    emitLive(job, m.res);
  }
  function failAll(err) {
    var dying = [cur, curEv];
    cur = null; curEv = null;
    for (var i = 0; i < dying.length; i++) {
      var d = dying[i];
      if (!d) continue;
      clearTimeout(d.timer); delete pend[d.id];
      if (d.onEnd) { try { d.onEnd({ stopped: true, error: String(err) }); } catch (e) {} }
      else { try { d.rej(err); } catch (e) {} }
    }
    for (var k in pend) {
      clearTimeout(pend[k].timer);
      if (pend[k].onEnd) { try { pend[k].onEnd({ stopped: true, error: String(err) }); } catch (e) {} }
      else { try { pend[k].rej(err); } catch (e) {} }
    }
    pend = {};
    if (wait) {
      var w = wait; wait = null;
      if (w.onEnd) { try { w.onEnd({ stopped: true, error: String(err) }); } catch (e) {} }
      else { try { w.rej(err); } catch (e) {} }
    }
  }
  return {
    boot: function () { caps(); return HOST; },
    isReady: function () { return !!(capsCache && capsCache.available) || HOST; },
    nextLiveId: function () { return ++liveSeq; },
    analyze: function (body, ms) {
      if (window.__GB_TEST__) return Promise.reject(new Error('stub: no engine in test'));
      if (!HOST) return Promise.reject(new Error('engine unavailable'));
      return ask(body, Math.max(9000, ms || 20000));
    },
    // VCT / VCF reconnaissance (mode 4 = VCT, 5 = VCF-only). Returns the usual mapped result;
    // candidates[0].line is the forced-win line (attacker/defender alternating).
    vct: function (body, ms) {
      if (window.__GB_TEST__ || !HOST) return Promise.reject(new Error('engine unavailable'));
      return ask(body, Math.max(9000, ms || 12000));
    },
    live: function (body, onTick, onEnd) {
      if (window.__GB_TEST__ || !HOST) {
        if (onEnd) { try { onEnd({ error: 'engine unavailable', stopped: true }); } catch (e) {} }
        return { stop: function () {} };
      }
      var job = makeJob(body, 0, function () {}, function () {}, 'live');
      job.onTick = onTick || null; job.onEnd = onEnd || null;
      submit(job);
      return { stop: function () { stopLiveJob(job); } };
    },
    // Balance search that keeps running: op=balance with q.live so the host drops the budget cap,
    // plus tick callbacks - the picks are re-read from every streamed PV block.
    balanceLive: function (body, onTick, onEnd) {
      if (window.__GB_TEST__ || !HOST) {
        if (onEnd) { try { onEnd({ error: 'engine unavailable', stopped: true }); } catch (e) {} }
        return { stop: function () {} };
      }
      var body2 = { live: true };
      if (body) for (var k in body) body2[k] = body[k];
      body2.live = true;
      var job = makeJob(body2, 3700000, function () {}, function () {}, 'balance');
      job.onTick = onTick || null; job.onEnd = onEnd || null;
      submit(job);
      return { stop: function () { stopLiveJob(job); } };
    },
    balance: function (body, ms) {
      if (window.__GB_TEST__) return Promise.reject(new Error('stub: no engine in test'));
      if (!HOST) return Promise.reject(new Error('engine unavailable'));
      return balance(body, Math.max(9000, ms || 20000));
    },
    config: function (threads, hashMB, weights, extra) {
      cfgT = threads || 0; cfgKB = (hashMB || 0) * 1024;
      extra = extra || {};
      post({ engine: 1, op: 'config', id: ++seq,
             q: { threads: cfgT, hashMB: Math.round(cfgKB / 1024), weights: weights || '',
                  caution: extra.caution, maxDepth: extra.maxDepth, maxNodes: extra.maxNodes,
                  variant: extra.variant || '',
                  // Playing style / threat check: 0 = off / 1 = VCF / 2 = VCT. The host turns this into the engine's
                  // own `INFO VCT_RECON` switch, so it takes effect on the next ask without a restart.
                  style: (typeof extra.style === 'number') ? extra.style : 0 } });
    },
    restart: function () {
      post({ engine: 1, op: 'stop', id: ++seq, q: { lane: 'main' } });
            markTtDirty();
      failAll(new Error('engine reconnecting'));
    },
        markDirty: function () { markTtDirty(); },
    // Manual "clear hash table" (engine settings): stop what this page is running, ask the
    // host to STOP -> YXHASHCLEAR -> ack, and report success to cb(ok).
    clearHash: function (cb) {
      ttDirty = false;
      var running = cur || curEv;
      if (running) {
        var rid = running.id, lop = running.op === 'live';
        if (curEv === running) curEv = null;
        if (cur === running) cur = null;
        if (rid != null && pend[rid]) { delete pend[rid]; clearTimeout(running.timer); }
        if (running.started) { try { post({ engine: 1, op: 'stop', id: ++seq, q: {} }); } catch (eCH1) {} }
        endJob(running, { stopped: true, superseded: true });
      }
      if (wait) { var wj = wait; wait = null; endJob(wj, emptyRes(true)); }
      var cid = ++seq;
      if (cb) hashWait[cid] = cb;
      if (!post({ engine: 1, op: 'hashclear', id: cid, q: {} })) {
        delete hashWait[cid];
        if (cb) { try { cb(false); } catch (eCH2) {} }
        return false;
      }
      setTimeout(function () {
        if (hashWait[cid]) { delete hashWait[cid]; if (cb) { try { cb(false); } catch (eCH3) {} } }
      }, 6000);
      return true;
    },
    kick: function () { try { pump(); } catch (e) {} },
    stopBackground: function(cid) {
      if(wait && wait.cid===cid){var job=wait;wait=null;endJob(job,emptyRes(true));}
      if(cur && cur.cid===cid) post({engine:1,op:'stop',id:++seq,q:{lane:'main'}});
    },
    stopLane: function (lane) {
            post({ engine: 1, op: 'stop', id: ++seq, q: { lane: (lane === 'eval') ? 'eval' : 'main' } });
    },
    relay: function (m) {
      if (!m) return;
      if (m.type === 'engineAck') onAck(m);
      else if (m.type === 'engineAsk') onTickMsg(m);
    },
  };
})();

try { setInterval(function () { LocalAI.kick(); }, 600); } catch (e) {}

function apiBalance(body, ms) {
  if (window.__GB_TEST__) return Promise.reject(new Error('stub: no engine in test'));
  return LocalAI.balance(body, ms);
}
var RAPFI_MATE = 30000;
var RAPFI_MATE_MAX_PLY = 500;
var RAPFI_EVAL_MAX = 6000;

// Value -> win-rate scale of the loaded evaluation model. Rapfi writes
// winrate = 1/(1+exp(-eval/ScalingFactor)) with the factor stored in the model file
// (reference 0.43.01 model210901 = 200; shipped model260809 = 116.3715). The engine's own
// INFO WINRATE is authoritative; this is only the fallback before the first sample arrives.
var EVAL_WR_SCALE = 200;
function learnEvalScale(ev, wr) {
  if (!(typeof ev === 'number' && isFinite(ev) && wr > 0.02 && wr < 0.98)) return;
  if (Math.abs(wr - 0.5) < 0.03) return;
  var logit = Math.log(wr / (1 - wr));
  if (!isFinite(logit) || Math.abs(logit) < 0.03) return;
  var sc = ev / logit;
  if (isFinite(sc) && sc >= 20 && sc <= 2000) EVAL_WR_SCALE = sc;
}
function wrFromEval(ev) {
  if (ev == null || !isFinite(ev)) return null;
  if (Math.abs(ev) > RAPFI_EVAL_MAX) return ev > 0 ? 1 : 0;
  return 1 / (1 + Math.exp(-ev / EVAL_WR_SCALE));
}
var RAPFI_MATE_FMT_MAX = 225;
function fmtMatePly(sign, ply) {
  var p = Math.round(+ply);
  if (!isFinite(p) || p < 0) p = 0;
  if (p > RAPFI_MATE_FMT_MAX) return sign + 'M';
  return sign + 'M' + p;
}

var RIF_OPENINGS = [

  { w: [8, 7], b: [6, 7] }, { w: [8, 7], b: [7, 9] }, { w: [8, 7], b: [6, 6] },
  { w: [8, 7], b: [6, 8] }, { w: [8, 7], b: [9, 5] }, { w: [8, 7], b: [7, 6] },
  { w: [8, 7], b: [8, 6] }, { w: [8, 7], b: [6, 9] }, { w: [8, 7], b: [5, 8] },
  { w: [8, 7], b: [9, 8] }, { w: [8, 7], b: [5, 7] }, { w: [8, 7], b: [8, 9] },
  { w: [8, 7], b: [5, 5] },

  { w: [8, 8], b: [6, 7] }, { w: [8, 8], b: [6, 8] }, { w: [8, 8], b: [9, 6] },
  { w: [8, 8], b: [6, 6] }, { w: [8, 8], b: [9, 9] }, { w: [8, 8], b: [10, 7] },
  { w: [8, 8], b: [7, 6] }, { w: [8, 8], b: [8, 5] }, { w: [8, 8], b: [10, 10] },
  { w: [8, 8], b: [5, 8] }, { w: [8, 8], b: [6, 9] }, { w: [8, 8], b: [8, 9] },
  { w: [8, 8], b: [5, 6] }
];
function evalNum(ev) {
  if (ev === null || ev === undefined) return NaN;
  var s = String(ev).trim();
  if (!s || /^(VAL_NONE|VAL_INF|-VAL_INF)$/i.test(s)) return NaN;
  var m = /^([+-]?)M(\d+|\*)$/i.exec(s);
  if (m) {
    var ply = (m[2] === '*') ? RAPFI_MATE_MAX_PLY
                             : Math.max(1, Math.min(RAPFI_MATE_MAX_PLY, parseInt(m[2], 10)));
    var mv = RAPFI_MATE - ply;
    return (m[1] === '-') ? -mv : mv;
  }
  var v = parseFloat(s.replace('+', ''));
  if (isNaN(v)) return NaN;
  return Math.max(-RAPFI_EVAL_MAX, Math.min(RAPFI_EVAL_MAX, v));
}

function boardFp() {
  var n = G.moves.length, l = n ? G.moves[n - 1] : null;
  return n + ':' + (l ? l.x + ',' + l.y : '-');
}

function fmtEval(ev) {
  var s = String(ev == null ? '' : ev).trim();
  if (!s) return '';
  var m = /^([+-]?)M(\d+|\*)$/i.exec(s);
  if (m) {
    var sg = (m[1] === '-') ? '-' : '+';
    return (m[2] === '*') ? (sg + 'M') : fmtMatePly(sg, parseInt(m[2], 10));
  }
  var n = parseFloat(s.replace('+', ''));
  if (isNaN(n)) return s.slice(0, 5);
  if (n > RAPFI_EVAL_MAX) n = RAPFI_EVAL_MAX;
  else if (n < -RAPFI_EVAL_MAX) n = -RAPFI_EVAL_MAX;
  return (n > 0 ? '+' : '') + Math.round(n);
}

function flipEvalText(ev) {
  var s = String(ev == null ? '' : ev).trim();
  if (!s) return '';
  var m = /^([+-]?)M(\d+|\*)$/i.exec(s);
  if (m) return fmtEval((m[1] === '-') ? ('M' + m[2]) : ('-M' + m[2]));
  var n = parseFloat(s.replace('+', ''));
  if (isNaN(n)) return s;
  return fmtEval(-n);
}
