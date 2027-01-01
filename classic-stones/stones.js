// Classic black & white stones. Load textures.js first. No DOM during import.
(function (surface) {
  "use strict";
  function stones(id, name, group, depth, textures) {
    return { id, name, group, depth, textures };
  }
  const styles = [
    stones("flat-ink", "纯平黑白", "平面", 0),
    stones("low-matte", "薄型磨砂", "薄边", 4, [surface.thinBlack, surface.thinWhite]),
    stones("round-biconvex", "立体双凸", "柔光", 14, [surface.convexBlack, surface.convexWhite]),
    stones("round-polish", "圆润亮面", "高光", 11, [surface.polishedBlack, surface.polishedWhite]),
  ];

  // Use a distinct prefix for each SVG to avoid collisions in one document.
  function create(style, prefix) {
    const config = styles.find(s => s.id === style);
    if (!config) throw new RangeError("Unknown stone style: " + style);
    if (!/^[a-zA-Z][\w-]*$/.test(prefix || "")) throw new TypeError("Pass a unique SVG id prefix");
    const {depth, textures} = config;
    const id = prefix + "-" + style;
    const shadow = id + "-contact";
    const falloff = depth ? `<radialGradient id="${shadow}">
      <stop stop-color="#170d05" stop-opacity=".75"/>
      <stop offset=".72" stop-color="#1d0f04" stop-opacity=".60"/>
      <stop offset=".86" stop-color="#201104" stop-opacity=".43"/>
      <stop offset="1" stop-color="#261608" stop-opacity="0"/>
    </radialGradient>` : "";
    const sides = [1, 2].map(side => {
      const black = side === 1;
      const base = black ? "#151617" : "#fff";
      const face = textures
        ? `<circle r="98" fill="${base}"/><image x="-100" y="-100" width="200" height="200" href="${textures[side - 1]}"/>`
        : `<circle r="98" fill="${base}" stroke="${black ? "#101010" : "#59534c"}" stroke-width="4"/>`;
      const contact = depth
        ? `<ellipse cx="${depth * .62}" cy="${depth}" rx="${103 + depth}" ry="${102 + depth}" fill="url(#${shadow})"/>`
        : "";
      return `<g id="${id}-side-${side}">${contact}${face}</g>`;
    });
    function stone(player, x, y, r) {
      if (player !== 1 && player !== 2) throw new TypeError("1 = black, 2 = white");
      if (![x, y, r].every(Number.isFinite) || r <= 0) throw new RangeError("Invalid geometry");
      return `<use href="#${id}-side-${player}" transform="translate(${x} ${y}) scale(${r / 100})"/>`;
    }
    return { defs: "<defs>" + falloff + sides.join("") + "</defs>", stone };
  }

  globalThis.ClassicStones = { styles: styles.map(({id, name, group}) => ({id, name, group})), create };
})(globalThis.ClassicStoneTextures);
