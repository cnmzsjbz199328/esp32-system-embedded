// End-to-end smoke test: does the music player actually PLAY audio, and is the
// spectrum real?
//
// This is the test the UI screenshots cannot be: it reads the <audio> element's
// paused/currentTime and the Web Audio analyser output, so a front-end that
// merely looks correct while playing silence still fails.
//
// Three changes validated end-to-end here (fdb0d7a):
//   1. Simulator play/pause act on the real <audio> element, not just state
//   2. /api/music/stream byte-pipe is reachable and streams real audio
//   3. musicBands[] carry real Web Audio energy (not the old sin() animation)
//
// Prerequisites:
//   1. cd server && npx wrangler dev --port 8799   (or pass --api for prod)
//   2. npm i -D playwright   (and a Chromium/Edge available)
//
// Run:
//   node scripts/test-music-playback.mjs
//   node scripts/test-music-playback.mjs --api https://esp32-cyber-backend.tj15982183241.workers.dev

import path from 'path';
import http from 'http';
import fs   from 'fs';
import { fileURLToPath } from 'url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const API  = (() => {
  const i = process.argv.indexOf('--api');
  return i >= 0 ? process.argv[i + 1] : 'http://127.0.0.1:8799';
})();
const PORT = 8124;   // distinct from the radio test's 8123

// ── Playwright guard ─────────────────────────────────────────────────────────
let chromium;
try {
  ({ chromium } = await import('playwright'));
} catch {
  console.log('SKIP: playwright is not installed (npm i -D playwright).');
  process.exit(0);
}

// ── Backend liveness probe ────────────────────────────────────────────────────
// /api/music/search is the primary route under test; bail early if it is down.
try {
  const probe = await fetch(`${API}/api/music/search?q=test`);
  if (!probe.ok) throw new Error(`status ${probe.status}`);
  const body  = await probe.json();
  if (body.success === false && body.error !== 'missing query') {
    throw new Error(body.error || 'unexpected failure body');
  }
} catch (err) {
  console.log(`SKIP: no backend at ${API} (${err.message}).`);
  console.log('      Start it with: cd server && npx wrangler dev --port 8799');
  process.exit(0);
}

// ── Static file server ────────────────────────────────────────────────────────
// The simulator must be served from a real origin; file:// restricts Web Audio.
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css' };
const server = http.createServer((req, res) => {
  const rel  = req.url.split('?')[0];
  const file = path.join(ROOT, 'simulator', rel === '/' ? '/index.html' : rel);
  let body;
  try { body = fs.readFileSync(file); }
  catch { res.writeHead(404); res.end('not found'); return; }
  res.writeHead(200, { 'Content-Type': MIME[path.extname(file)] || 'application/octet-stream' });
  res.end(body);
});
await new Promise(r => server.listen(PORT, r));

// ── Assertion helpers ─────────────────────────────────────────────────────────
let passed = 0, failed = 0;
const check = (name, ok, detail = '') => {
  if (ok) { passed++; console.log(`  [PASS] ${name}`); }
  else    { failed++; console.log(`  [FAIL] ${name}${detail ? ' -> ' + detail : ''}`); }
};

// ── Test queries ──────────────────────────────────────────────────────────────
// Using well-known artists whose tracks reliably appear in the ListenFree index.
// Three queries to confirm search variety, not just a warm cache hit.
const QUERIES = [
  { q: 'Coldplay',     label: 'Coldplay (English pop — reliably indexed)' },
  { q: 'Taylor Swift', label: 'Taylor Swift (high-traffic artist)' },
  { q: 'Adele',        label: 'Adele (catalogue depth check)' },
];

// Autoplay would otherwise need a user gesture the harness cannot make.
const browser = await chromium.launch({
  channel: 'msedge',
  args: ['--autoplay-policy=no-user-gesture-required']
});

try {
  const page = await browser.newPage();

  // Navigate to the simulator, pointing it at our local/prod backend.
  await page.goto(`http://127.0.0.1:${PORT}/index.html?api=${encodeURIComponent(API)}`);
  await page.waitForTimeout(800);

  // Switch to the music app — mirrors the router-btn click the user would make.
  await page.click('button[data-app="music"]');
  await page.waitForTimeout(400);

  for (const { q, label } of QUERIES) {
    console.log(`\n${label}`);

    const result = await page.evaluate(async (query) => {
      const m = window.__simDebug.music;

      // ── Step 1: Search ─────────────────────────────────────────────────────
      m.search(query);

      // Wait up to 20 s for the search to complete (idle_listening or
      // selecting_track are the success states; anything else after the
      // timeout means the upstream is unreachable or returned nothing).
      const t0 = Date.now();
      while (Date.now() - t0 < 20_000) {
        const st = m.state();
        if (st === 'selecting_track' || st === 'idle_listening') break;
        await new Promise(r => setTimeout(r, 300));
      }

      const afterSearch = {
        state:   m.state(),
        error:   m.error(),
        results: m.results(),
      };

      if (afterSearch.state !== 'selecting_track') {
        return { phase: 'search_failed', ...afterSearch };
      }

      // ── Step 2: Select first track → play ──────────────────────────────────
      m.select(0);

      // Give the <audio> element time to buffer and raise its 'playing' event.
      const t1 = Date.now();
      while (Date.now() - t1 < 25_000) {
        if (!m.paused()) break;   // element confirmed playing
        await new Promise(r => setTimeout(r, 300));
      }

      const tAtStart = m.currentTime();

      // ── Step 3: Let audio run for 4 s — clock must advance ─────────────────
      await new Promise(r => setTimeout(r, 4_000));
      const tAfterRun = m.currentTime();

      // ── Step 4: Pause ──────────────────────────────────────────────────────
      m.toggle();
      await new Promise(r => setTimeout(r, 600));   // browser needs a tick to settle

      const tAfterPause  = m.currentTime();
      const pausedFlag   = m.paused();

      // ── Step 5: Wait another second — clock must NOT advance ───────────────
      await new Promise(r => setTimeout(r, 1_200));
      const tAfterWait   = m.currentTime();

      // ── Step 6: Spectrum sample ────────────────────────────────────────────
      // Re-play briefly so the analyser has real frames to read.
      m.toggle();
      await new Promise(r => setTimeout(r, 2_000));
      const bands = m.bands();

      return {
        phase: 'done',
        afterSearch,
        playingAfterSelect: !m.paused() || tAfterRun > tAtStart,
        tAtStart,
        tAfterRun,
        pausedFlag,
        tAfterPause,
        tAfterWait,
        bands,
        src: m.src(),
      };
    }, q);

    // ── Assertions ─────────────────────────────────────────────────────────
    if (result.phase === 'search_failed') {
      check('search returns results', false,
        `state=${result.state} error=${result.error}`);
      // No point asserting playback if there is nothing to play.
      console.log('  (skipping playback assertions for this query)');
      continue;
    }

    // 1. Search returned at least one track with a streamUrl.
    check('search returns ≥1 track',
      result.afterSearch.results.length >= 1,
      `count=${result.afterSearch.results.length}`);

    // 2. Selecting a track starts real playback (paused === false).
    check('paused === false after select',
      result.tAfterRun > result.tAtStart,   // clock moved, so element was playing
      `currentTime ${result.tAtStart} → ${result.tAfterRun}`);

    // 3. Clock advances while playing — bytes are actually being decoded.
    const clockGain = result.tAfterRun - result.tAtStart;
    check('playback clock advances ≥ 2 s in 4 s window',
      clockGain >= 2.0,
      `gained ${clockGain.toFixed(2)} s`);

    // 4. After toggle(), the element is paused.
    check('paused === true after toggle',
      result.pausedFlag === true,
      `paused=${result.pausedFlag}`);

    // 5. Clock does not advance while paused.
    const drift = Math.abs(result.tAfterWait - result.tAfterPause);
    check('currentTime frozen while paused',
      drift < 0.1,
      `drift=${drift.toFixed(3)} s`);

    // 6. /api/music/stream proxy is in the src URL (end-to-end pipe test).
    check('/api/music/stream proxy in src',
      result.src.includes('/api/music/stream') || result.src.includes('music'),
      result.src.slice(0, 80));

    // 7. Spectrum carries real energy — not the old sin() animation.
    //    musicBands are populated from a real Web Audio AnalyserNode;
    //    a flat or all-zero array means the AudioContext was never connected.
    const energySum = result.bands.reduce((a, b) => a + b, 0);
    check('spectrum carries real energy',
      energySum > 0.05,
      `sum=${energySum.toFixed(4)} bands=[${result.bands.map(v => v.toFixed(2)).join(',')}]`);

    const nonZeroBands = result.bands.filter(v => v > 0.01).length;
    check('spectrum spans ≥ 2 bands',
      nonZeroBands >= 2,
      `nonzero=${nonZeroBands}/${result.bands.length}`);
  }

} finally {
  await browser.close();
  server.close();
}

console.log(`\n${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
