// Runs index.html's script under node with a stub DOM, draws
// N whole patterns like zandtafel --dump, and writes the canvas (PPM, without
// the ball, which the page draws as a DOM element) plus the raw height map.
//   node frame/ref.js index.html OUT.ppm SEED SCENES BAK KIND LIGHT [SIZE]
const fs = require("fs"), vm = require("vm");
const [html, out, seed, scenes, bak, kind, light, size] = process.argv.slice(2);
const src = /<script>([\s\S]*?)<\/script>/.exec(fs.readFileSync(html, "utf8"))[1]
  + "\n;globalThis.__api = { finishScene, relight, get H() { return H; }, get px32() { return px32; } };";
const el = () => ({ textContent: "", value: "560", checked: false, style: { left: "", top: "", setProperty() {} },
  addEventListener() {}, getContext: () => ({ createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }), putImageData() {} }) });
let startFn = null;
const ctx = {
  document: { getElementById: el, querySelectorAll: () => [], documentElement: { style: { setProperty() {} } } },
  window: { claude: { hot: { ready: (f) => { startFn = f; } } } },
  location: { hash: "" }, matchMedia: () => ({ matches: false }), requestAnimationFrame() {},
  Math, Date, Number, String, Uint8Array, Uint32Array, Int16Array, Uint8ClampedArray,
};
vm.createContext(ctx);
vm.runInContext(src, ctx);
startFn({ seed: Number(seed), bak, kind, light, size: Number(size) || 1 });
const api = ctx.__api;
for (let i = 1; i < Number(scenes); i++) api.finishScene();
api.relight();
const W = 1024, HT = 768, px = api.px32, buf = Buffer.alloc(W * HT * 3);
for (let i = 0; i < W * HT; i++) { const v = px[i]; buf[3 * i] = v & 255; buf[3 * i + 1] = (v >>> 8) & 255; buf[3 * i + 2] = (v >>> 16) & 255; }
fs.writeFileSync(out, Buffer.concat([Buffer.from(`P6\n${W} ${HT}\n255\n`), buf]));
fs.writeFileSync(out + ".h", Buffer.from(api.H.buffer));
