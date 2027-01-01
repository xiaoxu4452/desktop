#!/usr/bin/env node
/**
 * UI Polishing Shared Module (2026-09-25): The same set of "decommentation + obfuscation" shared before encryption and release self-test.
 *
 * Encryption side (encrypt-calc-ui.js): plaintext → polish() → ciphertext;
 * Self-test side (verify-calc-enc.js): Decrypt .enc → **byte-by-byte comparison** with polish (source code).
 * Both sides must use the same implementation + the same terser - otherwise the self-test will be falsely red.
 *
 * Polish the content (users requested "delete various comments and obfuscate code functions when encrypting, even if the other party can crack our
 * The interface js may also be difficult to understand”):
 *   · .js → terser: delete **all** comments + collapse whitespace + mangle **local** function/variable names
 *     (The top-level name is always reserved - calc.html's inline scripts/worker injections/host bridges all rely on global names to interoperate;
 *       ascii_only=false - keep the Chinese copy as it is, the host feeds WebView in UTF-8);
 *   · .css → Delete CSS block comments and suppress blank lines;
 *   · .html→ Delete <!-- --> comments and suppress blank lines; **Inline <script> (JS without src) also passes terser**
 *     —— Otherwise, the // comments in <script> will remain in the shipping pak as they are (revised on 2026-10-27).
 */
'use strict';
const path = require('path');

function loadTerser() {
  const tries = ['terser', process.env.GB_TERSER_PATH || ''];
  for (const t of tries) {
    if (!t) continue;
    try { return require(t); } catch (e) { /* try next candidate */ }
  }
  throw new Error('Cannot find terser; point NODE_PATH at a node_modules directory containing terser or set GB_TERSER_PATH');
}

/** Remove CSS comments + compress empty lines (there is no "/*" form in the CSS string of this project, which is safe). */
function polishCss(s) {
  return s.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\n\s*\n+/g, '\n').trim() + '\n';
}

/** Inline JS in <script>: Use terser in the same way, only comment + fold white space (no mangle, inline often writes name on window). */
async function polishInline(js) {
  const TERSER = loadTerser();
  const r = await TERSER.minify(js, {
    compress: false,
    mangle: false,
    format: { comments: false, ascii_only: false },
  });
  if (!r.code || r.error) throw (r.error || new Error('terser produced empty output (inline script)'));
  return r.code;
}

/**
 * Remove HTML comments + compress empty lines; leave inline <script> (JS without src) to terser for comments.
 * External links <script src> and blocks with type other than JS are left intact.
 */
async function polishHtml(s) {
  const parts = s.split(/(<script\b[^>]*>)([\s\S]*?)(<\/script>)/gi);
  for (let i = 0; i < parts.length; i += 4) {
    const open = parts[i + 1], body = parts[i + 2];
    if (open && body && !/\bsrc\s*=/i.test(open)) {
      const mt = /\btype\s*=\s*["']?([^"'\s>]+)/i.exec(open);
      const ty = mt ? mt[1].toLowerCase() : '';
      const isJs = !ty || /javascript|ecmascript|^module$/.test(ty);
      if (isJs && body.trim()) parts[i + 2] = await polishInline(body);
    }
    parts[i] = parts[i].replace(/<!--[\s\S]*?-->/g, '').replace(/\n\s*\n+/g, '\n');
  }
  return parts.join('').trim() + '\n';
}

/** Polish JavaScript with terser. compress=false (no behavior change; only removes comments/whitespace and mangles local names). */
async function polishJs(s) {
  const TERSER = loadTerser();
  const r = await TERSER.minify(s, {
    compress: false,
    mangle: { toplevel: false },                     // Keep top-level names for HTML/Worker/host bridge interop
    format: { comments: false, ascii_only: false },  // Preserve localized text verbatim (host feeds UTF-8 to WebView)
  });
  if (!r.code || r.error) throw (r.error || new Error('terser produced empty output'));
  return r.code;
}

/** Dispatch by file extension; ext is 'js', 'css', or 'html' (case-insensitive). */
async function polish(plain, ext) {
  const e = String(ext).toLowerCase().replace(/^\./, '');
  if (e === 'js') return polishJs(plain);
  if (e === 'css') return polishCss(plain);
  return polishHtml(plain);
}

module.exports = { polish, polishCss, polishHtml, polishJs, polishInline };
