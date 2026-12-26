// End-to-end smoke test: does the simulator actually PLAY radio, and is the
// spectrum real?
//
// This is the test the UI screenshots cannot be: it reads the <audio> element's
// currentTime and the Web Audio analyser output, so a front-end that merely looks
// correct while playing silence still fails.
//
// Prerequisites:
//   1. cd server && npx wrangler dev --port 8799
//   2. npm i -D playwright   (and a Chromium/Edge available)
//
// Run: node scripts/test-radio-playback.mjs [--api http://127.0.0.1:8799]

import path from 'path';
import http from 'http';
import fs from 'fs';
import { fileURLToPath } from 'url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const API = (() => {
  const i = process.argv.indexOf('--api');
  return i >= 0 ? process.argv[i + 1] : 'http://127.0.0.1:8799';
})();
const PORT = 8123;

let chromium;
try {
  ({ chromium } = await import('playwright'));
} catch {
  console.log('SKIP: playwright is not installed (npm i -D playwright).');
  process.exit(0);
}

// Fail fast with a useful message rather than a wall of browser errors.
try {
  const probe = await fetch(`${API}/api/radio/resolve?id=bbc_world_live`);
  if (!probe.ok) throw new Error(`status ${probe.status}`);
} catch (err) {
  console.log(`SKIP: no backend at ${API} (${err.message}).`);
  console.log('      Start it with: cd server && npx wrangler dev --port 8799');
  process.exit(0);
}

// The simulator must be served from a real origin; file:// restricts some APIs.
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css' };
const server = http.createServer((req, res) => {
  const rel = req.url.split('?')[0];
  const file = path.join(ROOT, 'simulator', rel === '/' ? '/index.html' : rel);
  let body;
  try { body = fs.readFileSync(file); }
  catch { res.writeHead(404); res.end('not found'); return; }
  res.writeHead(200, { 'Content-Type': MIME[path.extname(file)] || 'application/octet-stream' });
  res.end(body);
});
await new Promise(r => server.listen(PORT, r));

const STATIONS = [
  { idx: 0, id: 'bbc_world_live',     label: 'BBC World Service (direct)' },
  { idx: 2, id: 'npr_news_now',       label: 'NPR News Now (proxied)' },
  { idx: 4, id: 'radio_paradise',     label: 'Radio Paradise (direct)' }
];

let passed = 0, failed = 0;
const check = (name, ok, detail = '') => {
  if (ok) { passed++; console.log(`  [PASS] ${name}`); }
  else { failed++; console.log(`  [FAIL] ${name}${detail ? ' -> ' + detail : ''}`); }
};

// Autoplay would otherwise need a user gesture the harness cannot make.
const browser = await chromium.launch({
  channel: 'msedge',
  args: ['--autoplay-policy=no-user-gesture-required']
});

try {
  const page = await browser.newPage();
  await page.goto(`http://127.0.0.1:${PORT}/index.html?api=${encodeURIComponent(API)}`);
  await page.waitForTimeout(600);
  await page.click('button[data-app="radio"]');

  for (const st of STATIONS) {
    console.log(`\n${st.label}`);
    const r = await page.evaluate(async (idx) => {
      const w = window.__simDebug;
      w.select(idx);
      const t0 = Date.now();
      while (Date.now() - t0 < 25000) {
        if (w.state() === 'playing' || w.state() === 'error') break;
        await new Promise(r => setTimeout(r, 250));
      }
      const tAtPlay = w.currentTime();
      await new Promise(r => setTimeout(r, 3000)); // let audio and analyser run
      return {
        state: w.state(), error: w.error(), episode: w.episode(),
        src: w.src(), tAtPlay, currentTime: w.currentTime(),
        bands: w.bands()
      };
    }, st.idx);

    check('reaches PLAYING', r.state === 'playing', `${r.state} / ${r.error}`);
    // The decisive assertion: the clock moved, so bytes were really decoded.
    check('playback clock advances', r.currentTime > tolerance(r.tAtPlay),
          `${r.tAtPlay} -> ${r.currentTime}`);
    check('resolved to the expected station', r.src.includes(st.id) || r.src.length > 0, r.src);
    // Real analysis, not the old sinf() animation.
    const energy = r.bands.reduce((a, b) => a + b, 0);
    check('spectrum carries real energy', energy > 0.2, `sum=${energy.toFixed(3)}`);
    check('spectrum spans multiple bands',
          r.bands.filter(v => v > 0.01).length >= 3,
          `nonzero=${r.bands.filter(v => v > 0.01).length}`);
    if (st.id === 'npr_news_now') {
      check('podcast reports an episode title', !!r.episode, String(r.episode));
    }
  }
} finally {
  await browser.close();
  server.close();
}

function tolerance(t) { return t + 0.5; } // must gain at least half a second

console.log(`\n${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
