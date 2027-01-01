# Classic Stones - Four Black and White Stone Styles

Open `index.html` directly in a browser to preview all styles offline. The stone size can be switched from the upper-right corner, and no dependencies are needed for previewing.

| Style ID | Style | Texture prefix |
| --- | --- | --- |
| `flat-ink` | Flat black and white | Pure SVG, no texture |
| `low-matte` | Thin matte | `thin` |
| `round-biconvex` | Three-dimensional biconvex | `convex` |
| `round-polish` | Round and polished | `polished` |

## Web integration

Include `textures.js` and `stones.js` in this order. `defs` is inserted once per board, and each subsequent stone only adds one `use` element.

```html
<svg id="board" viewBox="0 0 240 130" style="background:#e8bb7e"></svg>
<script src="textures.js"></script>
<script src="stones.js"></script>
<script>
  const art = ClassicStones.create("round-polish", "board1");
  document.getElementById("board").innerHTML =
    art.defs + art.stone(1, 65, 60, 46) + art.stone(2, 175, 60, 46);
</script>
```

- The second argument to `create` is the SVG reference prefix. Use letters, digits, underscores, or hyphens, starting with a letter, and use a different prefix for each board in the same document.
- `stone(color, cx, cy, radius)` takes the stone color (`1` for black, `2` for white), center coordinates, and radius in the same units as the SVG `viewBox`.
- Move numbers are an independent text layer; see `index.html` for an example. The board background and grid can be styled separately.
- Other frameworks can use the six 224 x 224 transparent WebP files in `webp/` directly. Each style has black and white variants; contact shadows are drawn separately by `stones.js`.

## Regenerating textures

`generate.mjs` contains the lighting and texture generation code. Regenerating textures requires Node.js and Playwright (`npm install playwright`). Windows uses Edge by default; on other platforms run `npx playwright install chromium`, or select a browser channel with the `BROWSER_CHANNEL` environment variable.

Run `node generate.mjs` in this directory to regenerate `textures.js` and the WebP files in `webp/`. Shadow depth and flat stone coloring are configured in `stones.js`.
