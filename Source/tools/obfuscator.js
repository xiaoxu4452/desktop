/*
 * obfuscator.js - "32-character random key + double-layer XOR (two sub-interleaved) + character displacement + base64" protection scheme
 *
 * ============================ Solution Description ============================
 * User-specified algorithm flow (implemented verbatim, without additional transformations):
 *
 *   ① 32-character random key K (A-Za-z0-9, a total of 62 characters, 32 randomly selected)
 *   ② Text → UTF-8 byte B
 *   ③ First level XOR: B[i] ^= K[i % 32] —— Periodic key XOR
 *   ④ The second layer of XOR: staggered and superimposed two pseudo-random seed streams
 *        seed1 = hash(K) (derived from the key, the decryption side can recalculate from K)
 *        seed2 = random 32-bit constant (stored with the ciphertext, required by the decryption end)
 *        LCG state recursion: s = (s * 1103515245 + 12345) mod 2^32
 *        i is an even number → stream with seed1; i is an odd number → stream with seed2 ← "two kinds of seeds interleaved"
 *   ⑤ Character shift: Each byte is circularly shifted to the left by shift bits (shift = 0..7, stored with the ciphertext)
 *   ⑥ base64 encoding
 *
 *   Decryption = exact reverse of the above: base64 decode → rotate right shift → interleaved double XOR → key XOR → UTF-8 text
 *
 * [Why this design is safe (relatively speaking)]
 *   · The key itself only appears in the release package in the form of "32 characters scrambled in place + stored in two sections".
 *     No consecutive key string can be found in the file; and both seeds are not equal to the key, so the key cannot be derived by looking at the seeds alone.
 *   ·Three transformations (periodic XOR/interleaved LCG XOR/bit circular shift) are strung together into a chain,
 *     A wrong guess at any step will lead to a complete mistake later. Static analysis must be tested byte by byte.
 *   · Pure JS implementation, no Node crypto / zlib dependencies → runtime (under SEA) and
 *     It can run on the browser side, and there are no compatibility issues across Firefox/Chrome/Edge.
 *
 * [Clear boundaries (must know)]
 *   The key of the symmetric key scheme must eventually exist in the runtime memory, and pure software cannot be "absolutely unbreakable".
 *   The goal of this solution is to "statically unreadable + prevent easy copying + significantly raise the threshold".
 *   This is consistent with the boundaries of all JS protection schemes such as bytenode/jsc. Don't claim to users that it's unhackable.
 * ============================ ============================
 */
'use strict';

const KEY_LEN = 32;
const KEY_ALPHABET = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789';

// ---- LCG: must be bit-by-bit consistent with the implementation in the runtime package ----
// Multiplier 1103515245 / Increment 12345 (classic ANSI-C LCG).
// Note: * in JS will produce floating point errors, Math.imul must be used to ensure 32-bit integer semantics.
//      Otherwise, the seed stream calculated by the build end (Node) and the runtime (browser/SEA) may be inconsistent → decryption garbled code.
function lcgNext(s) {
  return (Math.imul(s, 1103515245) + 12345) >>> 0;
}
// Take the upper 8 bits of the LCG status as the XOR byte (the low bits have poor periodicity, and the high bits are more uniform)
function lcgByte(s) {
  return (s >>> 24) & 0xff;
}

// ---- Derive seed1 from the key (recalculable on the decryption side; does not rely on any external randomness) ----
// Use "accumulated hashing" instead of crypto: pure JS, consistent across terminals, no dependencies.
function seedFromKey(key) {
  let h = 0x811c9dc5 >>> 0;                       // FNV-1a offset base
  for (let i = 0; i < key.length; i++) {
    h ^= key.charCodeAt(i);
    h = Math.imul(h, 0x01000193) >>> 0;           // FNV prime number
  }
  return h >>> 0;
}

// ---- Generate 32-character random key ----
function randomKey() {
  const chars = [];
  // Give priority to crypto’s strong randomness (build-side Node environment) and degenerate to Math.random
  let rnd;
  try { rnd = require('crypto').randomBytes(KEY_LEN); } catch (e) { rnd = null; }
  for (let i = 0; i < KEY_LEN; i++) {
    const v = rnd ? rnd[i] : Math.floor(Math.random() * 256);
    chars.push(KEY_ALPHABET[v % KEY_ALPHABET.length]);
  }
  return chars.join('');
}

// ---- Interleaved double-layer XOR (encryption/decryption share the same function, because XOR is self-reversing) ----
// dir is only used for semantic annotation and does not affect the operation; the parameters are retained so that they are readable at the calling site.
function xorshiftBytes(buf, keyStr, seed2, dir) {
  const k = Buffer.from(keyStr, 'utf8');
  if (k.length !== KEY_LEN) throw new Error('UI key must be exactly 32 characters, got ' + k.length);
  let s1 = seedFromKey(keyStr);
  let s2 = seed2 >>> 0;
  for (let i = 0; i < buf.length; i++) {
    // The second layer: take two seed streams according to odd-even interleaving
    let mix;
    if ((i & 1) === 0) { s1 = lcgNext(s1); mix = lcgByte(s1); }
    else { s2 = lcgNext(s2); mix = lcgByte(s2); }
    // Level 1: Periodic key XOR
    buf[i] = (buf[i] ^ k[i % KEY_LEN] ^ mix) & 0xff;
  }
  return buf;
}

// ---- Character shift (circular shift; shift is the number of left shifts, and the same number of right shifts when decrypting) ----
function shiftBytes(buf, shift, inverse) {
  const s = ((shift % 8) + 8) % 8;
  if (s === 0) return buf;
  const right = s;                 // Encryption is shifted left by s bits → Decryption is shifted right by s bits
  const left = 8 - s;              // Equivalent to right shift s bits = left shift (8-s) bits
  const amt = inverse ? left : s;  // Uniformly expressed as "left shift amt"
  if (amt === 0) return buf;
  for (let i = 0; i < buf.length; i++) {
    buf[i] = ((buf[i] << amt) | (buf[i] >> (8 - amt))) & 0xff;
  }
  return buf;
}

// ---- Key split storage: scramble the 32-character key into two segments (the continuous key string cannot be found in the file) ----
// Return {a: string, b: string, order: number[]}
// Reduction rule: full[i] = (order[i] === 0 ? a : b)[used[order[i]]++]
function splitKey(keyStr) {
  const n = keyStr.length;
  const order = [];
  const takeA = [];
  const takeB = [];
  // Alternate allocation: even-numbered bits are carried into a, odd-numbered bits are carried into b, and then each independently disrupts the internal order.
  for (let i = 0; i < n; i++) order.push(i & 1);
  const idxA = [], idxB = [];
  for (let i = 0; i < n; i++) { (order[i] === 0 ? idxA : idxB).push(i); }
  shuffle(idxA); shuffle(idxB);
  const a = idxA.map(i => keyStr[i]).join('');
  const b = idxB.map(i => keyStr[i]).join('');
  // Record the reading sequence mapping of each segment, and the decryption end can restore the position accordingly.
  const posA = idxA.slice(), posB = idxB.slice();
  void takeA; void takeB;
  return { a, b, posA, posB, order };
}

function joinKey(pack) {
  const n = pack.order.length;
  const out = new Array(n);
  let ia = 0, ib = 0;
  for (let i = 0; i < n; i++) {
    if (pack.order[i] === 0) out[pack.posA[ia]] = pack.a[ia++];
    else out[pack.posB[ib]] = pack.b[ib++];
  }
  return out.join('');
}

function shuffle(arr) {
  let r;
  try { r = require('crypto').randomBytes(arr.length); } catch (e) { r = null; }
  for (let i = arr.length - 1; i > 0; i--) {
    const v = r ? r[i] : Math.floor(Math.random() * 256);
    const j = v % (i + 1);
    const t = arr[i]; arr[i] = arr[j]; arr[j] = t;
  }
  return arr;
}

// ---- Encryption: text → {b64, seed2, shift, keyPack} ----
function obfuscate(plainText, keyStr) {
  const key = keyStr || randomKey();
  let seed2;
  try { seed2 = require('crypto').randomBytes(4).readUInt32BE(0); }
  catch (e) { seed2 = Math.floor(Math.random() * 0xffffffff) >>> 0; }
  let shift;
  try { shift = require('crypto').randomBytes(1)[0] % 8; }
  catch (e) { shift = Math.floor(Math.random() * 8); }

  const buf = Buffer.from(plainText, 'utf8');
  xorshiftBytes(buf, key, seed2, 'enc');        // ③ Periodic key XOR + ④ Interleaved double seed XOR
  shiftBytes(buf, shift, false);                // ⑤ Shift left by shift bit
  return {
    b64: buf.toString('base64'),                // ⑥ base64
    seed2: seed2 >>> 0,
    shift: shift,
    key: key,
    keyPack: splitKey(key)
  };
}

// ---- Decryption: {b64, seed2, shift, key} → text ----
function deobfuscate(b64, seed2, shift, keyStr) {
  const buf = Buffer.from(b64, 'base64');
  shiftBytes(buf, shift, true);                 // Inverse ⑤
  xorshiftBytes(buf, keyStr, seed2, 'dec');     // Inverse ④③ (XOR self-inverse, please note that the order is opposite to encryption)
  return buf.toString('utf8');
}

// ---- Binary container version (for tools/uipak.js)----
// **Same set of operators** as obfuscate/deobfuscate, except base64 is not used:
//   · Old format = one `*.enc` text per file (SEED2/SHIFT/B64 plain text header + extra large base64 single line),
//     The extension and shape are too similar to ransomware/backdoor payloads, and anti-virus software can easily delete the UI files as well;
//   · New format = single `ui.pak`, the ciphertext is directly in bytes, and the host needs one less base64 decoding.
function obfuscateRaw(plainText, keyStr) {
  const key = keyStr || randomKey();
  let seed2;
  try { seed2 = require('crypto').randomBytes(4).readUInt32BE(0); }
  catch (e) { seed2 = Math.floor(Math.random() * 0xffffffff) >>> 0; }
  let shift;
  try { shift = require('crypto').randomBytes(1)[0] % 8; }
  catch (e) { shift = Math.floor(Math.random() * 8); }
  const buf = Buffer.from(plainText, 'utf8');
  xorshiftBytes(buf, key, seed2, 'enc');
  shiftBytes(buf, shift, false);
  return { buf: buf, seed2: seed2 >>> 0, shift: shift, key: key };
}

function deobfuscateRaw(buf, seed2, shift, keyStr) {
  shiftBytes(buf, shift, true);
  xorshiftBytes(buf, keyStr, seed2, 'dec');
  return buf;
}

// ---- Generate runtime self-deobfuscating wrapper (single line; runs on Node/SEA side) ----
// Key points (SEA environment):
//   · In the SEA single file exe, the outer script is executed by embedderRunCjs, and the internal vm.runInThisContext
//     Cannot get require - require/module/__dirname etc. must be explicitly injected into the executed source code as parameters.
//   · __dirname must point to the "directory where the exe is located" (real disk path), because the source code must be located using it
//     resources/ and python/. Under SEA, use path.dirname(process.execPath) to obtain it.
//   · Three steps for runtime deobfuscation (strictly reciprocal with the construction side): base64 decoding → shift right → double-layer XOR → text
//   · Inline the key table in the package and use the location table to spell it back - no consecutive 32-character key string can be found in the file.
function buildWrapper(enc, filename) {
  const kp = enc.keyPack;
  // Spell back the key at runtime: press order[i] to select the segment, press posA/posB to determine the original position
  const keyParts = JSON.stringify([kp.a, kp.b, kp.posA, kp.posB, kp.order]);
  return "(function(){'use strict';" +
    "var KT=" + keyParts + ",S2=" + (enc.seed2 >>> 0) + ",SH=" + enc.shift + "," +
    "B=Buffer.from(" + JSON.stringify(enc.b64) + ",'base64'),F=" + JSON.stringify(filename) + ";" +
    // --- Spell back the 32-character master key ---
    "var a=KT[0],b=KT[1],pA=KT[2],pB=KT[3],order=KT[4];" +
    "var O=new Array(order.length),ia=0,ib=0,i;" +
    "for(i=0;i<order.length;i++){if(order[i]===0){O[pA[ia]]=a.charAt(ia);ia++;}else{O[pB[ib]]=b.charAt(ib);ib++;}}" +
    "var K=O.join('');" +
    // ---Environment variables take precedence (to facilitate the issuance of keys in different batches)---
    "if(typeof process!=='undefined'&&process.env&&process.env.GB_MASTER_KEY){K=process.env.GB_MASTER_KEY;}" +
    // ---Inverse "Character Displacement"---
    "var sh=((SH%8)+8)%8;if(sh!==0){var amt=8-sh,bi;" +
    "for(bi=0;bi<B.length;bi++){B[bi]=((B[bi]<<amt)|(B[bi]>>(8-amt)))&255;}}" +
    // --- Inverse "double-level XOR": the first level periodic key, the second level two seeds interleaved by odd and even (XOR self-reverse) ---
    "var s1=0x811c9dc5>>>0,kk;" +
    "for(kk=0;kk<K.length;kk++){s1^=K.charCodeAt(kk);s1=Math.imul(s1,0x01000193)>>>0;}" +
    "var s2=S2>>>0,ki=K.length;" +
    "for(bi=0;bi<B.length;bi++){var mix;" +
    "if(bi%2===0){s1=(Math.imul(s1,1103515245)+12345)>>>0;mix=(s1>>>24)&255;}" +
    "else{s2=(Math.imul(s2,1103515245)+12345)>>>0;mix=(s2>>>24)&255;}" +
    "B[bi]=(B[bi]^K.charCodeAt(bi%ki)^mix)&255;}" +
    // --- Source code after execution of restoration (__dirname cannot be obtained under SEA, use the directory where the exe is located instead) ---
    "var pt=require('path'),M={exports:{}},vm=require('vm');" +
    "var D=pt.dirname(process.execPath),F2=pt.join(D,F);" +
    "vm.runInThisContext('(function(require,module,exports,__filename,__dirname,process,Buffer,console,global){'+B.toString('utf8')+'\\n})',{filename:F})" +
    "(require,M,M.exports,F2,D,process,Buffer,console,global);" +
  "})();";
}

module.exports = {
  KEY_LEN, KEY_ALPHABET,
  randomKey, seedFromKey, xorshiftBytes, shiftBytes,
  splitKey, joinKey, obfuscate, deobfuscate,
  obfuscateRaw, deobfuscateRaw,
  lcgNext, lcgByte, buildWrapper
};
