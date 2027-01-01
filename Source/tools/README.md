# Source/tools

Build-time and packaging utilities for the Meter Gomoku desktop host and UI bundle.

| File | Purpose |
| --- | --- |
| `encrypt-connect-ui.js` | Entry point for UI packaging. Rebuilds `ui/calc.js` from `ui/src/*.js`, obfuscates `calc.html`, `calc.css`, `calc.js`, and `bridge.js`, packs them with `uipak.js`, and writes `ui.pak` (the host embeds this as `meter-signed-ui.pak`). Requires a 32-character UI key through `UI_KEY` or `ui-key.json`. |
| `ui-obfuse.js` | JavaScript/HTML/CSS comment stripping, identifier mangling, and obfuscation pipeline; uses `terser` and `acorn`. |
| `obfuscator.js` | Low-level obfuscation helper used by the UI pipeline. |
| `uipolish.js` | Lightweight comment-removal/polishing helper. |
| `uipak.js` | Builds and verifies the `MGPK0003` encrypted container (AES-256-GCM + ECDSA P-256 signature) and invokes `sign-ui.ps1` for signing. |
| `sign-ui.ps1` | Signs the UI envelope with the local Windows CNG key `Meter.Gomoku.PakSigner.v3`. Run with `-Init` once to create the key and regenerate `Source/desktop-connect/src/pak_public.h`. |
| `split-ui-js.js` | Splits a monolithic `ui/calc.js` into `ui/src/*.js` modules or verifies that the current modules concatenate byte-for-byte to `calc.js` with `--check`. |
| `ui-key.json.example` | Template for the local `ui-key.json` secret. Copy to `ui-key.json` and set a private 32-character key; never commit the real file. |

## Typical usage

```powershell
# One-time developer setup: create the local UI signing key and public-key header
powershell -NoProfile -ExecutionPolicy Bypass -File Source\tools\sign-ui.ps1 -Init

# Verify that ui/src modules match the generated calc.js bundle
node Source\tools\split-ui-js.js --check

# Package the UI manually (normally invoked by scripts/build_host.py)
$env:UI_KEY = "your-32-character-key-goes-here!!"
node Source\tools\encrypt-connect-ui.js --out .host-build\pak-trainer
```

All tools require Node.js 18 or newer. `encrypt-connect-ui.js` expects `terser` and `acorn` to be resolvable through `NODE_PATH` or `GB_TERSER_PATH`.

Local credentials (`ui-key.json`, `shell-secret.json`, private keys) are excluded by `.gitignore` and must not be published.
