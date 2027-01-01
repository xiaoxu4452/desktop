#!/usr/bin/env node
/**
 * Split ui/calc.js into ui/src/*.js at top-level boundaries.
 *
 * The shipped calc.js is a single classic script: every module shares one global scope and the
 * browser executes them top to bottom in filename order. Concatenating the slices must therefore
 * reproduce the original byte for byte - that is the safety property this split relies on.
 *
 * Usage: node tools/split-ui-js.js [--check]
 *   --check  only verify that the current slices still concatenate to calc.js
 */
'use strict';
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const ROOT = path.join(__dirname, '..');
const UI = path.join(ROOT, 'desktop-connect', 'ui');
const SRC = path.join(UI, 'src');
const FULL = path.join(UI, 'calc.js');

// name -> first line of the slice (1-based), in file order
const CUTS = [
  ['00-core.js', 1],
  ['10-state.js', 1271],
  ['20-render.js', 1796],
  ['21-marks.js', 3122],
  ['30-engine.js', 3534],
  ['40-curve.js', 5485],
  ['50-history.js', 6491],
  ['60-vision-a.js', 7524],
  ['61-vision-b.js', 9641],
  ['62-vision-c.js', 12296],
  ['70-review-analyze.js', 15866],
  ['80-review.js', 16785],
  ['90-palette.js', 18014],
  ['91-settings.js', 18241],
  ['92-settings-page.js', 18447],
  ['93-font.js', 18697],
  ['95-analysis.js', 19553],
  ['96-live.js', 19891],
  ['97-ponder.js', 20577],
  ['98-balance.js', 21994],
  ['99-font-prefs.js', 23887],
];

const concat = () => {
  const names = fs.readdirSync(SRC).filter(n => n.endsWith('.js')).sort();
  return names.map(n => fs.readFileSync(path.join(SRC, n))).join('');
};
const sha = b => crypto.createHash('sha256').update(b).digest('hex');

if (process.argv.includes('--check')) {
  const want = fs.readFileSync(FULL);
  const got = concat();
  const ok = sha(want) === sha(Buffer.from(got));
  console.log('[ui-split] ' + (ok ? 'slices match calc.js' : 'MISMATCH: slices != calc.js'));
  process.exit(ok ? 0 : 1);
}

const text = fs.readFileSync(FULL, 'utf8');
const lines = text.split(/(?<=\n)/);          // keep the newline on each element
if (lines.length < CUTS[CUTS.length - 1][1]) {
  console.error('[ui-split] calc.js is shorter than the recorded cut points; refusing');
  process.exit(1);
}
fs.mkdirSync(SRC, { recursive: true });
for (let i = 0; i < CUTS.length; i++) {
  const [name, from] = CUTS[i];
  const to = (i + 1 < CUTS.length) ? CUTS[i + 1][1] : lines.length + 1;
  const body = lines.slice(from - 1, to - 1).join('');
  fs.writeFileSync(path.join(SRC, name), body);
}
const want = Buffer.from(text);
const got = Buffer.from(concat());
if (sha(want) !== sha(got)) {
  console.error('[ui-split] concatenated slices do not match the original; leaving src/ for inspection');
  process.exit(1);
}
console.log('[ui-split] wrote ' + CUTS.length + ' modules to ui/src, concat is byte-identical');
