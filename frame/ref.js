// Runs index.html's script under node with a stub DOM, draws
// N whole patterns like zandtafel --dump, and writes the canvas (PPM, without
// the ball, which the page draws as a DOM element) plus the raw height map:
// floats for glijden (the default), bytes for stempel.
//   node frame/ref.js index.html OUT.ppm SEED SCENES BAK KIND LIGHT [SIZE [ZAND]]
// Or, like zandtafel --dump --proefbaan, the ball on the fixed test path
// (proefbaan() in zandtafel.c, the same sums here):
//   node frame/ref.js index.html OUT.ppm proefbaan BAK SIZE [ZAND]
// The script runs in node's own context, not a vm one: there its globals go
// through the context object, which made the sand 7 times slower.
const fs = require("fs"), vm = require("vm");
const W = 1024, HT = 768;
const [html, out, ...rest] = process.argv.slice(2);
const proef = rest[0] === "proefbaan";
const [seed, scenes, bak, kind, light, size, zand] = proef
  ? [1, 1, rest[1], "golven", "amber", rest[2], rest[3]] : rest;
const src = /<script>([\s\S]*?)<\/script>/.exec(fs.readFileSync(html, "utf8"))[1]
  + "\n;globalThis.__api = { finishScene, relight, stamp, setBak, sandInit, setLight, grainInit, work,"
  + " setSize(s) { size = s; }, setZand(z) { zand = z; },"
  + " get H() { return zand === 'glijden' ? Hf : H; }, get px32() { return px32; },"
  + " get RP() { return RP; }, get PITCH_PX() { return PITCH_PX; } };";
const el = () => ({ textContent: "", value: "560", checked: false, style: { left: "", top: "", visibility: "", setProperty() {} },
  addEventListener() {}, getContext: () => ({ createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }), putImageData() {} }) });
let startFn = null;
Object.assign(globalThis, {
  document: { getElementById: el, querySelectorAll: () => [], documentElement: { style: { setProperty() {} } } },
  window: { claude: { hot: { ready: (f) => { startFn = f; } } } },
  location: { hash: "" }, matchMedia: () => ({ matches: false }), requestAnimationFrame() {},
});
vm.runInThisContext(src);
const api = globalThis.__api;
if (proef) {
  api.setSize(Number(size) || 1);
  api.setZand(zand || "glijden");
  api.sandInit();
  api.grainInit();
  api.setLight(light);
  api.setBak(bak);
  proefbaan(api);
} else {
  startFn({ seed: Number(seed), bak, kind, light, size: Number(size) || 1, zand: zand || "glijden" });
  api.work(Infinity);      // the raking, which the page does a piece per frame
  for (let i = 1; i < Number(scenes); i++) api.finishScene();
}
api.relight();
const px = api.px32, buf = Buffer.alloc(W * HT * 3);
for (let i = 0; i < W * HT; i++) { const v = px[i]; buf[3 * i] = v & 255; buf[3 * i + 1] = (v >>> 8) & 255; buf[3 * i + 2] = (v >>> 16) & 255; }
fs.writeFileSync(out, Buffer.concat([Buffer.from(`P6\n${W} ${HT}\n255\n`), buf]));
fs.writeFileSync(out + ".h", Buffer.from(api.H.buffer));

// proefbaan() of zandtafel.c: only + - * / and sqrt, which C and V8 round alike
function proefbaan(api) {
  const CX = W / 2, CY = HT / 2, RP = api.RP;
  let bx = CX, by = CY, ux = 1, uy = 0;   // as setBak() leaves them
  const to = (nx, ny) => {
    const mx = nx - bx, my = ny - by, d = Math.sqrt(mx * mx + my * my);
    if (d > 0.05) { ux = mx / d; uy = my / d; }
    bx = nx; by = ny;
    api.stamp(bx, by, ux, uy);
  };
  const grow = api.PITCH_PX / (2 * Math.PI);
  let r = 0, ex = 1, ey = 0;
  while (r < RP) {
    const t = r > 1 ? 0.5 / r : 0.5, c = (1 - t * t) / (1 + t * t), s = 2 * t / (1 + t * t);
    const nx = c * ex - s * ey, ny = s * ex + c * ey;
    ex = nx; ey = ny;
    r += grow * 2 * t;
    to(CX + r * ex, CY + r * ey);
  }
  const runs = [[-0.95, -0.2, 0.95, 0.3], [0.1, -0.95, -0.2, 0.95], [-0.7, 0.7, 0.7, -0.7],
    [0.9, 0.2, -0.9, -0.1], [-0.4, -0.85, 0.45, 0.85]];
  for (const [a0, a1, e0, e1] of runs) {
    const ax = CX + RP * a0, ay = CY + RP * a1, mx = CX + RP * e0 - ax, my = CY + RP * e1 - ay;
    const n = Math.ceil(Math.sqrt(mx * mx + my * my));
    for (let i = 0; i <= n; i++) to(ax + mx * i / n, ay + my * i / n);
  }
}
