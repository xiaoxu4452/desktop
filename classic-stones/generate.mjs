// node generate.mjs
// Orthographic lighting study. Bake the static surfaces once. No canvas, light
// calculation, network or animation is needed on a player's device.
import { chromium } from "playwright";
import { mkdir, writeFile } from "node:fs/promises";

const channel = process.env.BROWSER_CHANNEL || (process.platform === "win32" ? "msedge" : "chromium");
const browser = await chromium.launch(channel === "chromium" ? {} : {channel});
try {
  const page = await browser.newPage();
  const data = await page.evaluate(() => {
    const images = {};
    function image(key, size, sample, quality, aa = 1) {
      const canvas = document.createElement("canvas");
      canvas.width = canvas.height = size;
      const ctx = canvas.getContext("2d");
      const buffer = ctx.createImageData(size, size);
      const pixels = buffer.data;
      for (let i = 0; i < size * size; i++) {
        let r = 0, g = 0, b = 0, a = 0;
        for (let u = 0; u < aa; u++) for (let v = 0; v < aa; v++) {
          const x = (i % size + (u + .5) / aa) / size;
          const y = (Math.floor(i / size) + (v + .5) / aa) / size;
          const [red, green, blue, alpha = 1] = sample(x, y);
          a += alpha;
          r += alpha * red;
          g += alpha * green;
          b += alpha * blue;
        }
        if (a > 0) {
          pixels[i * 4] = r / a;
          pixels[i * 4 + 1] = g / a;
          pixels[i * 4 + 2] = b / a;
          pixels[i * 4 + 3] = a * 255 / (aa * aa);
        }
      }
      ctx.putImageData(buffer, 0, 0);
      images[key] = canvas.toDataURL("image/webp", quality);
    }
    const sq = x => x * x;
    const clamp = t => Math.max(0, Math.min(1, t));
    const smooth = t => (3 - 2 * clamp(t)) * sq(clamp(t));
    const mix = (a, b, t) => a + (b - a) * t;
    const bell = (d, width) => Math.exp(-sq(d / width));

    function stone(style, black, u, v) {
      const x = (u - .5) * 2, y = (v - .5) * 2;
      const r = Math.hypot(x, y);
      if (r >= 1) return [0, 0, 0, 0];
      const thin = style === "thin", glossy = style === "polished";
      // The shallow lens has a mostly planar face with a radiused shoulder.
      // The other two profiles have a continuous convex crown.
      const z = Math.sqrt(1 - r * r);
      const slope = thin
        ? .092 * r + .46 * Math.max(0, (r - .87) / .13) ** 2 / z
        : (glossy ? .63 : .72) * r / z;
      const nz = 1 / Math.hypot(1, slope);
      const nx = x / (r || 1) * slope * nz, ny = y / (r || 1) * slope * nz;
      const light = -.46 * nx - .59 * ny + .664 * nz;
      const d = Math.max(0, light);
      const bounced = clamp(.44 * nx + .55 * ny + .28);
      const rim = smooth((r - .973) / .027);
      const glancing = (1 - nz) ** 1.6;

      // Project a broad studio light and the narrow reflection of the board
      // into the view ray. Roughness controls the size of each lobe.
      const rx = 2 * nz * nx, ry = 2 * nz * ny, rz = 2 * nz * nz - 1;
      const u1 = .82 * rx - .572 * ry;
      const v1 = .572 * rx + .82 * ry;
      const lit = smooth((.657 * rz - .754 * v1 - .1) / .53);
      const elevation = .657 * v1 + .754 * rz;
      const window = lit * Math.exp(-sq(u1 / .59) - sq(elevation / .54));
      const strip = lit * Math.exp(-((u1 / .397) ** 4) - sq((elevation + .08) / .134));
      const point = lit * Math.exp(-sq((u1 + .036) / .16) - sq(elevation / .134));
      const reflected = bell(rz + .355, glossy ? .175 : .36) * bounced;
      let tone, warm;
      if (thin) {
        tone = black ? 13 + 14 * d + 3 * nz - 4 * (x + y) : 162 + 57 * nz + 45 * d;
        tone += (black ? 18 : 5) * bell(Math.hypot(x + .45, y + .52), .66);
        tone += (black ? 12 : 6) * glancing;
        const bevel = bell(r - .936, .018);
        tone += bevel * (black ? (18 + 36 * (-x - y)) : 16 * (-x - y));
        tone -= (black ? 7 : 11) * smooth((r - .934) / .04);
        warm = black ? -2 : .65;
      } else if (black) {
        tone = 4 + (glossy ? 16 : 28) * d + 5 * nz
          + (glossy ? 69 : 81) * window + 13 * glancing
          + (glossy ? 54 : 27) * reflected;
        if (glossy) tone += strip * 99 + point * 104;
        warm = -3 - 4 * window + 5 * reflected;
      } else {
        tone = 139 + 51 * nz + (glossy ? 44 : 65) * d + 11 * Math.sqrt(d)
          + (glossy ? 6 : 9) * window + (glossy ? 44 : 19) * reflected
          + 9 * glancing;
        if (glossy) tone += strip * 32 + point * 42;
        warm = 1.8 + 7 * reflected - 4 * (1 - d);
      }
      tone = mix(tone, black ? 8 : 123, rim * .64);
      return [tone + warm, tone, tone - warm * 1.23];
    }
    for (const style of ["thin", "convex", "polished"]) {
      for (const side of ["Black", "White"]) {
        image(style + side, 224, (u, v) => stone(style, side === "Black", u, v), .96, 3);
      }
    }

    return images;
  });
  const dir = new URL("./webp/", import.meta.url);
  await mkdir(dir, { recursive: true });
  for (const [name, url] of Object.entries(data)) {
    if (!url.startsWith("data:image/webp;base64,")) throw new Error("WebP encoding failed");
    await writeFile(new URL(name + ".webp", dir), Buffer.from(url.split(",")[1], "base64"));
  }
  const js = "// Generated by generate.mjs\nglobalThis.ClassicStoneTextures = " + JSON.stringify(data, null, 2) + ";\n";
  await writeFile(new URL("textures.js", import.meta.url), js);
} finally {
  await browser.close();
}
