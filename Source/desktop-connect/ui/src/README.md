# ui/src - calc.js source modules

`ui/calc.js` is a **generated bundle** and should not be edited manually. It is composed of the modules in this directory concatenated in filename order. The runtime remains a single classic script: all modules share the global scope, and execution order matches the concatenation order.

## Editing workflow

1. Edit only `ui/src/*.js`, choosing files by responsibility:
   - `00-core`: constants, utilities, and layout scheduling
   - `10-state`: application state
   - `20-render`: board rendering
   - `21-marks`: analysis markers
   - `30-engine`: engine bridge
   - `40-curve`: evaluation curve
   - `50-history`: game-history drawer
   - `60~62-vision`: image recognition
   - `70-review-analyze`: review analysis
   - `80-review`: review UI
   - `90-palette`: palette handling
   - `91/92-settings`: settings pages
   - `93-font`: font page
   - `95~98`: analysis, live analysis, background ponder, and balance-point views
   - `99-font-prefs`: font preferences
2. During packaging, `Source/tools/encrypt-connect-ui.js` rebuilds `ui/calc.js` from these modules automatically. Both trainer and review build chains use the same path.
3. Manual verification (run from the repository root):

```powershell
node Source/tools/split-ui-js.js --check   # Verify calc.js equals the concatenation of ui/src modules
node Source/tools/split-ui-js.js           # Only for initial split/re-split; overwrites src/
```

## Constraints

- Split points must lie on top-level statement boundaries; the concatenated modules must reproduce the prior `calc.js` **byte-for-byte** (the split tool verifies SHA-256).
- Do not add `import` or `export`: this is not an ES module and must remain a single classic script at runtime.
- When adding a module, use a two-digit prefix to define its order (for example `63-vision-d.js`) and update the `CUTS` table in `split-ui-js.js`.
