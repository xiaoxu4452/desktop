#!/usr/bin/env node
/**
 * ui-obfuse.js - Front-end UI "strong obfuscation + character garbled + buffer decryption" packaging module (Meter Gomoku).
 *
 * Interface compatible with uipolish.js (polish/polishCss/polishHtml/polishJs),
 * But upgrade "Decomment + Compress" to:
 *
 *  1) terser strong compression + full mangle (including top level; use custom name generator to output _0xXXXXXXXX form,
 *     Top-level names are also obscured; global names for external interop dependencies are protected by reserved).
 *  2) Characters are deliberately garbled and interfered with: all string literals are rewritten into \xHH / \uHHHH escape forms
 *     (directive prologue such as 'use strict' remains as is, otherwise the directive has no effect).
 *  3) Inject garbled noise: random garbage function + constant false conditional dead block (inserted after terser, it will not be deleted).
 *  4) Buffer decryption: The entire obfuscated JS is reused with "random 32-character key + double-layer XOR + displacement + base64"
 *     Encrypted into a ciphertext blob, the outer layer is a small loader: the plaintext is restored in the memory buffer at runtime.
 *     Then use <script> to inject execution (global scope, consistent with the original <script src> semantics).
 *     So after ui.pak is decrypted, the ciphertext is still obtained; the plaintext only appears in the WebView runtime memory.
 *
 * Boundary (must know): This is client-side JS obfuscation, the key must end up in runtime memory,
 * The goal is "statically unreadable + increased reverse cost", not "absolutely unbreakable".
 */
'use strict';
const crypto = require('crypto');
const O = require('./obfuscator.js');

function loadMod(name, envVar) {
  const cands = [name, envVar ? (process.env[envVar] || '') : ''];
  for (const c of cands) {
    if (!c) continue;
    try { return require(c); } catch (e) { /* try next candidate */ }
  }
  throw new Error('Cannot find module ' + name + '; install it in node_modules (set NODE_PATH)' + (envVar ? ' or set ' + envVar : ''));
}

/* ---------------- acorn gadget ---------------- */
function parseScript(code) {
  const acorn = loadMod('acorn');
  return acorn.parse(code, { ecmaVersion: 'latest', sourceType: 'script', allowHashBang: true });
}

function collectIdentifiers(code) {
  const set = new Set();
  let ast;
  try { ast = parseScript(code); } catch (e) { return set; }
  (function walk(n) {
    if (!n || typeof n !== 'object') return;
    if (Array.isArray(n)) { n.forEach(walk); return; }
    if (n.type === 'Identifier') set.add(n.name);
    for (const k in n) { if (k === 'type' || k === 'start' || k === 'end') continue; walk(n[k]); }
  })(ast);
  return set;
}

/** The name of the top-level (script scope) declaration: the identifier of function/class/var/let/const. */
function topLevelDeclared(code) {
  const set = new Set();
  let ast;
  try { ast = parseScript(code); } catch (e) { return set; }
  for (const st of ast.body) {
    if ((st.type === 'FunctionDeclaration' || st.type === 'ClassDeclaration') && st.id) set.add(st.id.name);
    else if (st.type === 'VariableDeclaration') {
      for (const d of st.declarations) if (d.id && d.id.type === 'Identifier') set.add(d.id.name);
    }
  }
  return set;
}

/** Collects the free identifiers of a script (referenced but not declared internally). */
function freeIdentifiers(code) {
  let ast;
  try { ast = parseScript(code); } catch (e) { return new Set(); }
  const declared = new Set(), used = new Set();
  (function walk(n, parent, key) {
    if (!n || typeof n !== 'object') return;
    if (Array.isArray(n)) { n.forEach((c) => walk(c, parent, key)); return; }
    if (n.type === 'Identifier') {
      let isRef = true;
      if (parent) {
        if (parent.type === 'MemberExpression' && key === 'property' && !parent.computed) isRef = false;
        if (parent.type === 'Property' && key === 'key' && !parent.computed) isRef = false;
        if ((parent.type === 'FunctionDeclaration' || parent.type === 'FunctionExpression' || parent.type === 'ClassDeclaration' || parent.type === 'ClassExpression') && (key === 'id' || key === 'params')) isRef = false;
        if (parent.type === 'VariableDeclarator' && key === 'id') isRef = false;
        if (parent.type === 'LabeledStatement' || parent.type === 'BreakStatement' || parent.type === 'ContinueStatement') isRef = false;
        if (parent.type === 'CatchClause' && key === 'param') isRef = false;
        if (parent.type === 'ImportSpecifier' || parent.type === 'ImportDefaultSpecifier' || parent.type === 'ImportNamespaceSpecifier') isRef = false;
      }
      if (isRef) used.add(n.name);
    }
    if (n.type === 'VariableDeclarator' && n.id && n.id.type === 'Identifier') declared.add(n.id.name);
    if ((n.type === 'FunctionDeclaration' || n.type === 'ClassDeclaration') && n.id) declared.add(n.id.name);
    if ((n.type === 'FunctionDeclaration' || n.type === 'FunctionExpression' || n.type === 'ArrowFunctionExpression') && n.params) {
      for (const p of n.params) if (p.type === 'Identifier') declared.add(p.name);
    }
    if (n.type === 'CatchClause' && n.param && n.param.type === 'Identifier') declared.add(n.param.name);
    for (const k in n) { if (k === 'type' || k === 'start' || k === 'end') continue; walk(n[k], n, k); }
  })(ast, null, null);
  const free = new Set();
  for (const u of used) if (!declared.has(u)) free.add(u);
  return free;
}

/* ---------------- Custom mangle name generator ---------------- */
function makeNamer(avoid) {
  const used = new Set(avoid || []);
  const map = new Map();
  let seq = 0;
  function gen() {
    for (;;) {
      seq++;
      const h = ((seq * 0x9e3779b1) >>> 0).toString(16).padStart(8, '0').toUpperCase();
      const s = '_0x' + h;
      if (!used.has(s)) { used.add(s); return s; }
    }
  }
  return {
    get(n) { if (!map.has(n)) map.set(n, gen()); return map.get(n); },
    consider() {}, reset() {}, sort() {},
  };
}

/* ---------------- 1) terser strong compression + full mangle ---------------- */
async function minifyJs(code, opts) {
  opts = opts || {};
  const terser = loadMod('terser', 'GB_TERSER_PATH');
  const avoid = collectIdentifiers(code);
  const namer = makeNamer(avoid);
  const res = await terser.minify(code, {
    ecma: 2020,
    compress: Object.assign({ passes: 2 }, opts.compress || {}),
    mangle: {
      toplevel: opts.toplevel !== false,
      reserved: opts.reserved || [],
      nth_identifier: namer,
    },
    format: { comments: false, ascii_only: false, semicolons: true },
  });
  if (!res || res.error) throw new Error('terser: ' + (res && res.error && res.error.message || res && res.error || 'unknown'));
  return res.code;
}

/* ---------------- 2) String literal → \xHH / \uHHHH garbled escape ---------------- */
function encodeLiteral(s) {
  let out = '"';
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    out += c <= 0xff
      ? '\\x' + c.toString(16).padStart(2, '0')
      : '\\u' + c.toString(16).padStart(4, '0');
  }
  return out + '"';
}

function escapeStrings(code) {
  let ast;
  try { ast = parseScript(code); } catch (e) { throw new Error('escapeStrings parse: ' + e.message); }
  const edits = [];
  (function walk(n, parent) {
    if (!n || typeof n !== 'object') return;
    if (Array.isArray(n)) { n.forEach((x) => walk(x, parent)); return; }
    if (n.type === 'Literal' && typeof n.value === 'string') {
      // The directive prologue (e.g. 'use strict') must be left as is, otherwise the directive semantics will be invalid.
      const isDirective = parent && parent.type === 'ExpressionStatement' &&
        typeof parent.directive === 'string' && parent.expression === n;
      if (!isDirective) edits.push([n.start, n.end, encodeLiteral(n.value)]);
    }
    for (const k in n) { if (k === 'type' || k === 'start' || k === 'end') continue; walk(n[k], n); }
  })(ast, null);
  edits.sort((a, b) => b[0] - a[0]);
  let out = code;
  for (let i = 0; i < edits.length; i++) {
    const e = edits[i];
    out = out.slice(0, e[0]) + e[2] + out.slice(e[1]);
  }
  return out;
}

/* ---------------- 3) Garbled noise injection ---------------- */
function makeNoise(count) {
  const AL = 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789';
  const out = [];
  for (let i = 0; i < (count == null ? 24 : count); i++) {
    const nm = '_zn' + crypto.randomBytes(4).toString('hex');
    let s = '';
    const L = 24 + (crypto.randomBytes(1)[0] % 56);
    for (let j = 0; j < L; j++) {
      const r = crypto.randomBytes(1)[0];
      if (r < 0x50) s += AL[crypto.randomBytes(1)[0] % AL.length];
      else if (r < 0xa0) s += String.fromCharCode(0x4e00 + (crypto.randomBytes(2).readUInt16BE(0) % 0x600));
      else s += String.fromCharCode(0x21 + (crypto.randomBytes(1)[0] % 0x5c));
    }
    out.push('function ' + nm + '(){var s=' + JSON.stringify(s) + ';return s;}');
  }
  // Constant false conditional dead block (inserted after terser, will not be folded)
  out.push(';if((0x' + crypto.randomBytes(4).toString('hex') + '^0x0)===0x' +
    crypto.randomBytes(4).toString('hex') + '){var _znd=' + JSON.stringify('?'.repeat(32)) + ';}');
  return out.join('\n');
}

/* ---------------- 4) Buffer decryption loader ---------------- */
async function wrapBuffer(code, mode) {
  const enc = O.obfuscate(code);                 // { b64, seed2, shift, key, keyPack }
  const kp = enc.keyPack;
  const KT = JSON.stringify([kp.a, kp.b, kp.posA, kp.posB, kp.order]);
  // Base64 is stored in chunks and joined at runtime - you cannot see a whole large string when fetching statically
  const chunks = [];
  const CH = 4096;
  for (let i = 0; i < enc.b64.length; i += CH) chunks.push(enc.b64.slice(i, i + CH));
  // mode === 'eval': synchronous eval (scenarios such as bridge.js with IIFE, no declaration at the top level, and onload timing required)
  // Default (script): Put plain text into <script> for injection execution, and the top-level var/function becomes a global declaration as usual.
  const tail = (mode === 'eval')
    ? '(0,eval)(code);'
    : 'var el=document.createElement("script");el.textContent=code;' +
      '(document.head||document.documentElement).appendChild(el);' +
      'if(el.parentNode)el.parentNode.removeChild(el);';
  const loader =
    "(function(){'use strict';" +
    'var KT=' + KT + ',S2=' + (enc.seed2 >>> 0) + ',SH=' + (enc.shift >>> 0) + ';' +
    'var CH=' + JSON.stringify(chunks) + ';' +
    'var B64=CH.join("");' +
    'var a=KT[0],b=KT[1],pA=KT[2],pB=KT[3],order=KT[4],O=new Array(order.length),ia=0,ib=0,i;' +
    'for(i=0;i<order.length;i++){if(order[i]===0){O[pA[ia]]=a.charAt(ia);ia++;}else{O[pB[ib]]=b.charAt(ib);ib++;}}' +
    'var K=O.join("");' +
    'var BN=atob(B64),B=new Uint8Array(BN.length);' +
    'for(i=0;i<BN.length;i++)B[i]=BN.charCodeAt(i);' +
    'var sh=((SH%8)+8)%8;' +
    'if(sh!==0){var amt=8-sh;for(i=0;i<B.length;i++)B[i]=((B[i]<<amt)|(B[i]>>(8-amt)))&255;}' +
    'var s1=0x811c9dc5>>>0;' +
    'for(var kk=0;kk<K.length;kk++){s1^=K.charCodeAt(kk);s1=Math.imul(s1,0x01000193)>>>0;}' +
    'var s2=S2>>>0,ki=K.length;' +
    'for(i=0;i<B.length;i++){var mix;' +
    'if(i%2===0){s1=(Math.imul(s1,1103515245)+12345)>>>0;mix=(s1>>>24)&255;}' +
    'else{s2=(Math.imul(s2,1103515245)+12345)>>>0;mix=(s2>>>24)&255;}' +
    'B[i]=(B[i]^K.charCodeAt(i%ki)^mix)&255;}' +
    'var code=new TextDecoder().decode(B);' +
    tail +
    '})();';
  // The loader itself is tersered again (mangle local name); escapeStrings is not reused (cannot expand large base64 by 4 times)
  return await minifyJs(loader, { toplevel: false });
}

/* ---------------- External: JS strong obfuscation entrance ---------------- */
async function obfuseJs(code, opts) {
  opts = opts || {};
  let out = await minifyJs(code, { reserved: opts.reserved || [], toplevel: opts.toplevel });
  out = escapeStrings(out);
  out += '\n' + makeNoise(opts.noise);
  if (opts.buffer !== false) out = await wrapBuffer(out, opts.mode);
  return out;
}

/* ---------------- HTML / CSS ---------------- */
function polishCss(s) {
  return s.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\n\s*\n+/g, '\n').trim() + '\n';
}

async function polishHtml(s, opts) {
  const parts = s.split(/(<script\b[^>]*>)([\s\S]*?)(<\/script>)/gi);
  for (let i = 0; i < parts.length; i += 4) {
    const open = parts[i + 1], body = parts[i + 2];
    if (open && body && !/\bsrc\s*=/i.test(open)) {
      const mt = /\btype\s*=\s*["']?([^"'\s>]+)/i.exec(open);
      const ty = mt ? mt[1].toLowerCase() : '';
      const isJs = !ty || /javascript|ecmascript|^module$/.test(ty);
      if (isJs && body.trim()) {
        let ob = await minifyJs(body, { toplevel: false });
        ob = escapeStrings(ob);
        parts[i + 2] = ob;
      }
    }
    parts[i] = parts[i].replace(/<!--[\s\S]*?-->/g, '').replace(/\n\s*\n+/g, '\n');
  }
  return parts.join('').trim() + '\n';
}

async function polish(plain, ext, opts) {
  const e = String(ext).toLowerCase().replace(/^\./, '');
  if (e === 'js') return obfuseJs(plain, opts);
  if (e === 'css') return polishCss(plain);
  return polishHtml(plain, opts);
}

module.exports = { polish, polishCss, polishHtml, polishJs: obfuseJs, obfuseJs, minifyJs, escapeStrings, makeNoise, wrapBuffer, topLevelDeclared, freeIdentifiers };
