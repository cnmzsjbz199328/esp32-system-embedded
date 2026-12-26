// Live check that every listed station still plays as MP3. Network + ffmpeg.
// Run before adding a station to server/src/radio_catalog.js, and now and then
// after, because station URLs change without notice.
//
//   node scripts/test-radio-live.mjs                       # resolve in-process
//   node scripts/test-radio-live.mjs --api http://127.0.0.1:8799   # via a running Worker
//   node scripts/test-radio-live.mjs --id mpr_news,fip_jazz --seconds 60
//
// Without --api, a proxied station is decoded from its origin instead of through
// /api/radio/stream; with --api the proxy path is exercised too.
//
// Per station: resolve; open the play URL the way the firmware does (no redirect
// following, HTTP 200 required, Content-Type and URL text free of the formats it
// refuses); then decode --seconds of audio with ffmpeg and require MP3 that is
// not silent. This checks the server side only: it is not evidence that the
// board plays the station.
//
// Exit: 0 all passed, 1 a station failed, 2 skipped (no ffmpeg or no backend) —
// a skip is not a pass.

import { spawn, spawnSync } from "node:child_process";
import { testFixtures, resolveRadioPreset, resolveRadioOrigin } from "../server/src/index.js";

const { RADIO_STATIONS } = testFixtures();

const arg = name => {
  const i = process.argv.indexOf(name);
  return i >= 0 ? process.argv[i + 1] : null;
};
const API = arg("--api");
const SECONDS = Number(arg("--seconds") || 20);
const ONLY = arg("--id")?.split(",").map(s => s.trim()).filter(Boolean);
const CONCURRENCY = 5;
const UA = "esp32-cyber-desk/1.0 (+radio)";
const DEVICE_BLOCKED = ["aac", "mp4", "m4a", "ogg", "opus", "flac", "wav"];   // http_mp3_source.h
const PROVEN_RATES = [44100, 48000];   // what the presets that play on the board use

if (spawnSync("ffmpeg", ["-version"]).status !== 0) {
  console.log("SKIP (not a pass): ffmpeg is not on PATH.");
  process.exit(2);
}
if (API) {
  try {
    const probe = await fetch(`${API}/health`, { signal: AbortSignal.timeout(5000) });
    if (!probe.ok) throw new Error(`status ${probe.status}`);
  } catch (err) {
    console.log(`SKIP (not a pass): no backend at ${API} (${err.message}).`);
    console.log("      Start one with: cd server && wrangler dev --port 8799");
    process.exit(2);
  }
}

const stations = RADIO_STATIONS.filter(s => (ONLY ? ONLY.includes(s.id) : s.catalog !== false));
if (ONLY && stations.length !== ONLY.length) {
  console.log(`Unknown id in --id: ${ONLY.filter(id => !stations.some(s => s.id === id)).join(", ")}`);
  process.exit(1);
}

async function resolve(id) {
  if (API) {
    const res = await fetch(`${API}/api/radio/resolve?id=${encodeURIComponent(id)}`);
    const body = await res.json();
    if (!body.success) throw new Error(`resolve: ${body.error}`);
    return { ...body, playUrl: new URL(body.url, API).href, path: body.proxied ? "proxy" : "direct" };
  }
  const r = await resolveRadioPreset(id);
  if (!r.proxied) return { ...r, playUrl: r.url, path: "direct" };
  const origin = await resolveRadioOrigin(id);
  return { ...r, playUrl: origin.url, path: "origin" };
}

// What the firmware's HTTPClient sees: one GET, no redirects.
async function deviceOpen(url) {
  const res = await fetch(url, {
    redirect: "manual",
    headers: { "User-Agent": UA },
    signal: AbortSignal.timeout(10000)
  });
  const type = res.headers.get("Content-Type") || "";
  try { await res.body?.cancel(); } catch { /* closed */ }
  return { status: res.status, type };
}

// -vn: podcast episodes can carry cover art in their ID3 tag, which ffmpeg would
// otherwise treat as a one-frame video stream and report time=0 for.
function decode(url) {
  return new Promise(resolveDecode => {
    const ff = spawn("ffmpeg", [
      "-hide_banner", "-nostdin", "-user_agent", UA, "-rw_timeout", "15000000",
      "-t", String(SECONDS), "-i", url, "-vn", "-af", "volumedetect", "-f", "null", "-"
    ]);
    let log = "";
    ff.stderr.on("data", d => { log += d; });
    const killer = setTimeout(() => ff.kill("SIGKILL"), (SECONDS + 30) * 1000);
    ff.on("close", () => {
      clearTimeout(killer);
      const a = log.match(/Audio: (\w+)[^,]*, (\d+) Hz, ([\w.]+)[^\n]*?(?:, (\d+) kb\/s)?\n/);
      const times = [...log.matchAll(/time=(\d+):(\d+):([\d.]+)/g)];
      const t = times.at(-1);
      resolveDecode({
        codec: a?.[1] ?? null,
        rate: a ? Number(a[2]) : 0,
        channels: a?.[3] ?? "?",
        kbps: a?.[4] ? Number(a[4]) : 0,
        seconds: t ? Number(t[1]) * 3600 + Number(t[2]) * 60 + Number(t[3]) : 0,
        meanDb: Number(log.match(/mean_volume: (-?[\d.]+) dB/)?.[1] ?? -Infinity)
      });
    });
  });
}

async function checkStation(s) {
  const problems = [];
  const notes = [];
  let r;
  try { r = await resolve(s.id); } catch (err) { return { s, problems: [err.message], notes }; }

  if (r.path === "direct" && r.playUrl.length > 512) problems.push("direct URL over 512 chars");
  if (DEVICE_BLOCKED.some(b => r.playUrl.toLowerCase().includes(b))) {
    problems.push("URL text names a format the firmware refuses");
  }
  try {
    const open = await deviceOpen(r.playUrl);
    if (open.status !== 200) problems.push(`device-style GET returned ${open.status}, not 200`);
    if (DEVICE_BLOCKED.some(b => open.type.toLowerCase().includes(b))) {
      problems.push(`Content-Type "${open.type}" is refused by the firmware`);
    }
    notes.push(open.type || "no Content-Type");
  } catch (err) {
    problems.push(`device-style GET failed: ${err.message}`);
  }

  const d = await decode(r.playUrl);
  if (d.codec !== "mp3") problems.push(`decoded as ${d.codec ?? "nothing"}, not MP3`);
  if (d.seconds < SECONDS * 0.9) problems.push(`only ${d.seconds.toFixed(1)} s decoded of ${SECONDS}`);
  if (!(d.meanDb > -50)) problems.push(`silent (mean ${d.meanDb} dB)`);
  if (d.codec === "mp3" && !PROVEN_RATES.includes(d.rate)) {
    notes.push(`WARN ${d.rate} Hz is not a rate proven on the board`);
  }
  return { s, r, d, problems, notes };
}

console.log(`Radio live check  ${new Date().toISOString()}  ${API ? `via ${API}` : "in-process"}  ${SECONDS}s each\n`);
const results = [];
for (let i = 0; i < stations.length; i += CONCURRENCY) {
  results.push(...await Promise.all(stations.slice(i, i + CONCURRENCY).map(checkStation)));
}

let failed = 0;
for (const { s, r, d, problems, notes } of results) {
  const ok = problems.length === 0;
  if (!ok) failed++;
  const fmt = d ? `${d.codec ?? "-"} ${d.rate || "-"}Hz ${d.channels} ${d.kbps || "?"}kbps ${d.seconds.toFixed(0)}s ${d.meanDb.toFixed(1)}dB` : "-";
  console.log(`[${ok ? "PASS" : "FAIL"}] ${s.cat.padEnd(7)} ${s.id.padEnd(20)} ${(r?.path ?? "-").padEnd(6)} ${fmt}`);
  console.log(`         ${notes.join("; ")}${problems.length ? `  -> ${problems.join("; ")}` : ""}`);
}
console.log(`\n${results.length - failed} passed, ${failed} failed (server-side decode only; not on-device playback)`);
process.exit(failed === 0 ? 0 : 1);
