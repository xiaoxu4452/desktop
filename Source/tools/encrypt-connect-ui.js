// MGPK0003 packaging and signature verification.
'use strict';
const fs = require('fs');
const path = require('path');
const O = require('./obfuscator.js');

const ROOT = path.join(__dirname, '..');
const UI_DIR = path.join(ROOT, 'desktop-connect', 'ui');
const PUB_DIR = path.join(ROOT, 'Meter Gomoku', 'calc');

// Single source of truth: UI_KEY or tools/ui-key.json. The packager and scripts/build_host.py read this key,
// matching GB_CALC_UI_KEY injected into desktop-connect/src/ui_crypto.h during the build (32 characters).
let CALC_UI_KEY = String(process.env.UI_KEY || '').trim();
if (!CALC_UI_KEY) {
  const keyFile = path.join(__dirname, 'ui-key.json');
  if (fs.existsSync(keyFile)) CALC_UI_KEY = String(JSON.parse(fs.readFileSync(keyFile, 'utf8')).key || '').trim();
}
if (CALC_UI_KEY.length !== 32) {
  console.error('[enc-calc] UI_KEY (32 characters) is required: set the UI_KEY environment variable or create tools/ui-key.json');
  process.exit(1);
}

const argOut = process.argv.indexOf('--out');
const OUT_DIR = argOut > 0 ? process.argv[argOut + 1] : PUB_DIR;

/* calc.js is a generated bundle: ui/src/*.js are concatenated in filename order (see
   split-ui-js.js). Rebuilding it here means editing a module can never ship a stale bundle,
   no matter which build path (trainer, review, manual pack) is used. */
{
  const srcDir = path.join(UI_DIR, 'src');
  if (fs.existsSync(srcDir)) {
    const names = fs.readdirSync(srcDir).filter(n => n.endsWith('.js')).sort();
    const joined = names.map(n => fs.readFileSync(path.join(srcDir, n), 'utf8')).join('');
    const target = path.join(UI_DIR, 'calc.js');
    const cur = fs.existsSync(target) ? fs.readFileSync(target, 'utf8') : '';
    if (joined !== cur) {
      fs.writeFileSync(target, joined);
      console.log('[enc-calc] calc.js rebuilt from ui/src (' + names.length + ' modules)');
    }
  }
}

const FILES = ['calc.html', 'calc.css', 'calc.js', 'bridge.js'];


// Cross-check with C++: the build script will inject this key into ui_crypto.h before compilation (the placeholder must still be there).
{
  const h = path.join(ROOT, 'desktop-connect', 'src', 'ui_crypto.h');
  const src = fs.readFileSync(h, 'utf8');
  if (!/GB_CALC_UI_KEY\s*=\s*""/.test(src) && !src.includes(CALC_UI_KEY)) {
    console.error('[enc-calc] ui_crypto.h contains neither the empty placeholder nor this key; refusing to encrypt');
    process.exit(1);
  }
}

// Polishing (removing comments + strong obfuscation + garbled characters + buffer decryption): interoperable with C++ side decryption.
// It was previously a lightweight "decommentation + local mangle" of uipolish.js, and is now upgraded to a strong obfuscation of ui-obfuse.js.
// It also fails directly when terser cannot be found - it would rather not be published.
const P = require('./ui-obfuse.js');
const UIPAK = require('./uipak.js');

// Top-level declarations that are externally referenced by "name" must retain their original names (all other top-level names are mangle).
// Collection sources: free identifiers of bridge.js, free identifiers of calc.html inline scripts,
// And the name exposed by calc.js itself through window.XXX = (if it is also a top-level declaration).
function computeReserved(plain) {
  const top = P.topLevelDeclared(plain);
  const reserved = new Set();
  for (const m of plain.matchAll(/window\.([A-Za-z_$][\w$]*)\s*=/g)) if (top.has(m[1])) reserved.add(m[1]);
  try {
    const br = fs.readFileSync(path.join(UI_DIR, 'bridge.js'), 'utf8');
    for (const n of P.freeIdentifiers(br)) if (top.has(n)) reserved.add(n);
  } catch (e) {}
  try {
    const html = fs.readFileSync(path.join(UI_DIR, 'calc.html'), 'utf8');
    const re = /<script\b([^>]*)>([\s\S]*?)<\/script>/gi; let m;
    while ((m = re.exec(html))) {
      if (/\bsrc\s*=/i.test(m[1])) continue;
      for (const n of P.freeIdentifiers(m[2])) if (top.has(n)) reserved.add(n);
    }
  } catch (e) {}
  return [...reserved];
}

fs.mkdirSync(OUT_DIR, { recursive: true });
(async () => {
  const entries = [];
  for (const f of FILES) {
    const fp = path.join(UI_DIR, f);
    if (!fs.existsSync(fp)) { console.error('[enc-calc] missing source file: ' + fp); process.exit(1); }
    const plain = fs.readFileSync(fp, 'utf8');
    let polished;
    try {
      const opts = { reserved: f.endsWith('.js') ? computeReserved(plain) : [] };
      // bridge.js is dynamically loaded by calc.js <script onload>: onload is triggered when the script is executed.
      // Therefore, it must complete decryption "synchronously" and cannot insert plaintext into asynchronously injected script; use eval mode.
      if (f === 'bridge.js') opts.mode = 'eval';
      if (opts.reserved.length) console.log('  [enc-calc] ' + f + ' reserved: ' + opts.reserved.join(','));
      polished = await P.polish(plain, path.extname(f), opts);
    } catch (e) {
      console.error('[enc-calc] polish failed (' + f + '): ' + (e && e.message || e));
      process.exit(1);
    }
    // Grammar self-check: The polished draft must still be legal JS/HTML (for .js, use node --check equivalent method - new Function)
    if (f.endsWith('.js')) {
      try { new Function(polished); } catch (e) {
        console.error('[enc-calc] polished output has syntax errors (' + f + '): ' + (e && e.message || e));
        process.exit(1);
      }
    }
    entries.push({ name: f, text: polished, key: CALC_UI_KEY });
    console.log('  [enc-calc] ' + f + '  plain ' + plain.length + ' -> polished ' + polished.length);
  }

  const pak = UIPAK.buildPak(entries);
  const pakPath = path.join(OUT_DIR, 'ui.pak');


  // Round trip self-check: parse it back according to the same logic in C++, and compare it file by file with the polished draft byte by byte.
  const back = UIPAK.readPak(pak, CALC_UI_KEY);
  for (const e of entries) {
    if (back[e.name] !== e.text) {
      console.error('[enc-calc] round-trip verification failed: ' + e.name);
      process.exit(1);
    }
  }
  fs.writeFileSync(pakPath + ".tmp", pak);
  fs.renameSync(pakPath + ".tmp", pakPath);
  let total = entries.reduce((n, e) => n + Buffer.byteLength(e.text, 'utf8'), 0);
  console.log('[enc-calc] packed ' + entries.length + ' UI files -> ' + pakPath +
    ' (container ' + (pak.length / 1024).toFixed(1) + ' KB, plaintext total ' + (total / 1024).toFixed(1) +
    ' KB); comment stripping, obfuscation, and round-trip checks passed');

  // Clear the old per-file ciphertext (the new package only recognizes ui.pak; keeping it will take up space and continue to provoke anti-virus software)
  for (const f of FILES) {
    const old = path.join(OUT_DIR, f + '.enc');
    try { if (fs.existsSync(old)) { fs.unlinkSync(old); console.log('  [enc-calc] removed legacy encrypted file ' + f + '.enc'); } } catch (e) {}
  }
})();
