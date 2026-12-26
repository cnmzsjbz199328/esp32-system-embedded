// Host-side tests for the Worker's radio preset resolver.
// Run: node scripts/test-radio-resolve.mjs
//
// Offline by default: fetch is stubbed with canned feeds so the RSS parsing,
// the http/https proxy decision and the error paths are pinned without touching
// the network. Pass --live to additionally hit the real endpoints.

import {
  testFixtures, resolveRadioPreset, resolveRadioOrigin, fetchLatestEpisode
} from "../server/src/index.js";

const { RADIO_CATALOG } = testFixtures();

// Captured before anything stubs it, so the --live pass can restore the real one.
const nativeFetch = globalThis.fetch;

let passed = 0;
let failed = 0;

function check(name, cond, detail = "") {
  if (cond) { passed++; console.log(`  [PASS] ${name}`); }
  else { failed++; console.log(`  [FAIL] ${name}${detail ? " -> " + detail : ""}`); }
}

async function expectReject(name, fn, fragment) {
  try {
    await fn();
    check(name, false, "expected a rejection, got success");
  } catch (err) {
    check(name, err.message.includes(fragment), `message was "${err.message}"`);
  }
}

// --- Canned feeds -----------------------------------------------------------

// CDATA title + an entity-escaped enclosure URL: both are things the real BBC and
// NPR feeds actually do, and both broke naive parsing during development.
const FEED_WITH_CDATA = `<?xml version="1.0"?>
<rss><channel>
  <title>Channel Level Title</title>
  <enclosure url="https://example.com/CHANNEL-LEVEL-WRONG.mp3" type="audio/mpeg"/>
  <item>
    <title><![CDATA[Newest Episode]]></title>
    <enclosure url="https://cdn.example.com/ep1.mp3?a=1&amp;b=2" type="audio/mpeg"/>
  </item>
  <item>
    <title>Older Episode</title>
    <enclosure url="https://cdn.example.com/ep2.mp3" type="audio/mpeg"/>
  </item>
</channel></rss>`;

const FEED_HTTP_ENCLOSURE = `<?xml version="1.0"?>
<rss><channel><item>
  <title>Plain HTTP Episode</title>
  <enclosure url="http://cdn.example.com/plain.mp3" type="audio/mpeg"/>
</item></channel></rss>`;

const FEED_NO_ENCLOSURE = `<?xml version="1.0"?>
<rss><channel><item><title>No Audio Here</title></item></channel></rss>`;

function stubFetch(routes) {
  globalThis.fetch = async (url) => {
    const key = String(url);
    for (const [match, res] of Object.entries(routes)) {
      if (key.includes(match)) return res(key);
    }
    throw new Error(`unstubbed fetch: ${key}`);
  };
}

function feedResponse(xml) {
  return () => ({ ok: true, status: 200, text: async () => xml });
}

// A resolved origin: `finalUrl` is what redirects land on.
function originResponse(finalUrl) {
  return () => ({ ok: true, status: 200, url: finalUrl, body: { cancel: async () => {} } });
}

// --- Tests ------------------------------------------------------------------

console.log("\nRSS parsing");
{
  stubFetch({ "feed.test": feedResponse(FEED_WITH_CDATA) });
  const ep = await fetchLatestEpisode("https://feed.test/f.rss");
  check("takes the first <item>, not the channel-level enclosure",
        ep.url === "https://cdn.example.com/ep1.mp3?a=1&b=2", ep.url);
  check("unwraps a CDATA title", ep.title === "Newest Episode", ep.title);
  check("decodes &amp; in the enclosure URL", !ep.url.includes("&amp;"), ep.url);
}
{
  stubFetch({ "feed.test": feedResponse(FEED_NO_ENCLOSURE) });
  await expectReject("rejects a feed with no <enclosure>",
                     () => fetchLatestEpisode("https://feed.test/f.rss"), "no <enclosure>");
}
{
  stubFetch({ "feed.test": () => ({ ok: false, status: 404, text: async () => "" }) });
  await expectReject("surfaces an upstream feed failure",
                     () => fetchLatestEpisode("https://feed.test/f.rss"), "404");
}

console.log("\nProxy decision");
{
  // https origin -> device must be sent to our proxy, not the origin.
  stubFetch({
    "podcasts.files.bbci.co.uk": feedResponse(FEED_WITH_CDATA),
    "cdn.example.com": originResponse("https://cdn.example.com/ep1.mp3")
  });
  const r = await resolveRadioPreset("bbc_global_podcast");
  check("https origin is proxied", r.proxied === true);
  check("proxied url points at /api/radio/stream",
        r.url === "/api/radio/stream?id=bbc_global_podcast", r.url);
  check("podcast is not marked live", r.live === false);
  check("episode title is passed through", r.episodeTitle === "Newest Episode", r.episodeTitle);
}
{
  // http origin -> device streams direct, keeping it off Worker bandwidth.
  stubFetch({
    "podcasts.files.bbci.co.uk": feedResponse(FEED_HTTP_ENCLOSURE),
    "cdn.example.com": originResponse("http://cdn.example.com/plain.mp3")
  });
  const r = await resolveRadioPreset("bbc_global_podcast");
  check("http origin is not proxied", r.proxied === false);
  check("direct url is the origin", r.url === "http://cdn.example.com/plain.mp3", r.url);
}
{
  // A live station is already playable: no feed fetch should happen at all.
  let feedHits = 0;
  globalThis.fetch = async (url) => {
    const key = String(url);
    if (key.includes(".rss") || key.includes(".xml")) { feedHits++; }
    return { ok: true, status: 200, url: key, body: { cancel: async () => {} } };
  };
  const r = await resolveRadioPreset("bbc_world_live");
  check("live station skips RSS resolution", feedHits === 0);
  check("live station is marked live", r.live === true);
  check("live station streams direct", r.proxied === false && r.url.startsWith("http://"), r.url);
  check("live station has no episode title", r.episodeTitle === null);
}
{
  // An https redirect on a nominally-http station must still flip to the proxy.
  stubFetch({ "stream.radioparadise.com": originResponse("https://stream.radioparadise.com/mp3-128") });
  const r = await resolveRadioPreset("radio_paradise");
  check("station redirected to https is proxied", r.proxied === true, r.url);
}
{
  // Signed podcast URLs run to thousands of characters; the device has no buffer
  // for that, so length alone must force the proxy even over plain http.
  const longUrl = "http://cdn.example.com/ep.mp3?sig=" + "x".repeat(3000);
  stubFetch({
    "podcasts.files.bbci.co.uk": feedResponse(FEED_HTTP_ENCLOSURE),
    "cdn.example.com": originResponse(longUrl)
  });
  const r = await resolveRadioPreset("bbc_global_podcast");
  check("over-long http url is proxied", r.proxied === true, `${r.url.length} chars`);
  check("proxy url stays short", r.url.length < 128, r.url);
}
{
  // ...but a normal-length http url still goes direct.
  stubFetch({
    "podcasts.files.bbci.co.uk": feedResponse(FEED_HTTP_ENCLOSURE),
    "cdn.example.com": originResponse("http://cdn.example.com/short.mp3")
  });
  const r = await resolveRadioPreset("bbc_global_podcast");
  check("normal-length http url stays direct", r.proxied === false, r.url);
}

console.log("\nCatalog integrity");
{
  // These ids are the entire contract with the firmware: the device sends nothing else.
  const FIRMWARE_IDS = [
    "bbc_world_live", "bbc_global_podcast", "npr_news_now",
    "nhk_world_news", "radio_paradise", "fip_france"
  ];
  const catalogIds = Object.keys(RADIO_CATALOG);
  check("catalog matches core/radio_preset.h ids",
        FIRMWARE_IDS.every(id => catalogIds.includes(id)) && catalogIds.length === FIRMWARE_IDS.length,
        catalogIds.join(","));
  check("every entry declares a known kind",
        Object.values(RADIO_CATALOG).every(e => e.kind === "stream" || e.kind === "rss"));
  await expectReject("unknown id is rejected",
                     () => resolveRadioOrigin("not_a_station"), "Unknown radio preset");
  await expectReject("missing id is rejected",
                     () => resolveRadioOrigin(""), "Unknown radio preset");
}

// --- Optional live pass -----------------------------------------------------

if (process.argv.includes("--live")) {
  console.log("\nLive endpoints (network)");
  globalThis.fetch = nativeFetch;
  for (const id of Object.keys(RADIO_CATALOG)) {
    try {
      const r = await resolveRadioPreset(id);
      check(`${id} resolves`, typeof r.url === "string" && r.url.length > 0,
            `${r.url} (proxied=${r.proxied})`);
      console.log(`         -> ${r.proxied ? "PROXY" : "DIRECT"} ${r.url}`);
    } catch (err) {
      check(`${id} resolves`, false, err.message);
    }
  }
}

console.log(`\n${passed} passed, ${failed} failed`);
process.exit(failed === 0 ? 0 : 1);
