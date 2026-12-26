// Host-side tests for the Worker's radio preset resolver.
// Run: node scripts/test-radio-resolve.mjs
//
// Offline by default: fetch is stubbed with canned feeds so the RSS parsing,
// the http/https proxy decision and the error paths are pinned without touching
// the network. Pass --live to additionally hit the real endpoints.

import worker, {
  testFixtures, resolveRadioPreset, resolveRadioOrigin, fetchLatestEpisode, followRedirects
} from "../server/src/index.js";
import {
  buildRadioCatalog, etagMatches, RADIO_CATEGORIES,
  CATALOG_MAX_ITEMS, CATALOG_MAX_BODY_BYTES
} from "../server/src/radio_catalog.js";

const { RADIO_CATALOG, RADIO_STATIONS } = testFixtures();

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

// These ids, with their kind and UI category, are the entire contract with
// firmware already in the field (core/radio_preset.h): the device sends nothing else.
const FIRMWARE_PRESETS = {
  bbc_world_live:     { kind: "stream", cat: "news" },
  bbc_global_podcast: { kind: "rss",    cat: "podcast" },
  npr_news_now:       { kind: "rss",    cat: "podcast" },
  nhk_world_news:     { kind: "rss",    cat: "podcast" },
  radio_paradise:     { kind: "stream", cat: "music" },
  fip_france:         { kind: "stream", cat: "music" }
};

console.log("\nCatalog integrity");
{
  const catalogIds = Object.keys(RADIO_CATALOG);
  check("catalog keeps every core/radio_preset.h id",
        Object.keys(FIRMWARE_PRESETS).every(id => catalogIds.includes(id)), catalogIds.join(","));
  check("original ids keep their kind and category",
        Object.entries(FIRMWARE_PRESETS).every(([id, p]) =>
          RADIO_CATALOG[id].kind === p.kind && RADIO_CATALOG[id].cat === p.cat));
  check("every entry declares a known kind",
        Object.values(RADIO_CATALOG).every(e => e.kind === "stream" || e.kind === "rss"));
  check("every entry declares a known category",
        RADIO_STATIONS.every(s => RADIO_CATEGORIES.includes(s.cat)));
  check("no duplicate ids in the station table",
        new Set(RADIO_STATIONS.map(s => s.id)).size === RADIO_STATIONS.length);
  check("every station url is http(s)",
        RADIO_STATIONS.every(s => /^https?:\/\//.test(s.url)));
  const offered = RADIO_CATEGORIES.flatMap(cat => buildRadioCatalog(RADIO_STATIONS, cat).items);
  check("every listed station passes the catalog's own filters",
        offered.length === RADIO_STATIONS.filter(s => s.catalog !== false).length,
        `${offered.length} offered of ${RADIO_STATIONS.length}`);
  check("12-15 curated stations in total", offered.length >= 12 && offered.length <= 15,
        String(offered.length));
  await expectReject("unknown id is rejected",
                     () => resolveRadioOrigin("not_a_station"), "Unknown radio preset");
  await expectReject("missing id is rejected",
                     () => resolveRadioOrigin(""), "Unknown radio preset");
  await expectReject("an Object.prototype name is not a station",
                     () => resolveRadioOrigin("constructor"), "Unknown radio preset");
}

// --- /api/radio/catalog through the real fetch handler -----------------------

const ENV = { ALLOWED_ORIGIN: "*" };

function call(path, init = {}) {
  return worker.fetch(new Request(`https://worker.test${path}`, init), ENV, {});
}

// The catalog is static data: any upstream access at all would be a bug.
let catalogFetches = 0;
globalThis.fetch = async () => { catalogFetches++; throw new Error("catalog must not fetch"); };

console.log("\nCatalog endpoint");
const served = {};
for (const [index, cat] of RADIO_CATEGORIES.entries()) {
  const res = await call(`/api/radio/catalog?cat=${cat}`);
  const text = await res.text();
  let body = null;
  try { body = JSON.parse(text); } catch { /* checked below */ }
  served[cat] = { res, text, body };
  check(`${cat}: 200 JSON`, res.status === 200 && body !== null, `${res.status} ${text.slice(0, 80)}`);
  if (!body) continue;
  check(`${cat}: exactly the fields v, rev, category, items`,
        JSON.stringify(Object.keys(body)) === JSON.stringify(["v", "rev", "category", "items"]),
        Object.keys(body).join(","));
  check(`${cat}: v is 1 and category is ${index}`, body.v === 1 && body.category === index);
  check(`${cat}: rev is 1-32 ASCII bytes`, /^[\x21-\x7e]{1,32}$/.test(body.rev), body.rev);
  check(`${cat}: ETag is the quoted rev`, res.headers.get("ETag") === `"${body.rev}"`,
        res.headers.get("ETag"));
  check(`${cat}: cached for 300 s`, res.headers.get("Cache-Control") === "public, max-age=300",
        res.headers.get("Cache-Control"));
  check(`${cat}: body within ${CATALOG_MAX_BODY_BYTES} B`,
        new TextEncoder().encode(text).length <= CATALOG_MAX_BODY_BYTES, `${text.length} B`);
  check(`${cat}: 1-${CATALOG_MAX_ITEMS} items`,
        body.items.length >= 1 && body.items.length <= CATALOG_MAX_ITEMS, String(body.items.length));
  check(`${cat}: every item is exactly {id, n, c, b}`,
        body.items.every(i => JSON.stringify(Object.keys(i)) === JSON.stringify(["id", "n", "c", "b"])));
  check(`${cat}: ids are 1-39 ASCII bytes and unique`,
        body.items.every(i => /^[a-z0-9_]{1,39}$/.test(i.id)) &&
        new Set(body.items.map(i => i.id)).size === body.items.length);
  check(`${cat}: names are 1-32 printable ASCII bytes`,
        body.items.every(i => /^[\x20-\x7e]{1,32}$/.test(i.n) && i.n.trim() === i.n));
  check(`${cat}: every item is MP3 with an integer bitrate`,
        body.items.every(i => i.c === "MP3" && Number.isInteger(i.b) && i.b >= 0 && i.b <= 0xffff));
  check(`${cat}: no stream URLs in the catalog`, !/https?:|\/\//.test(text));
  check(`${cat}: every item resolves`, body.items.every(i => Object.hasOwn(RADIO_CATALOG, i.id)));
  check(`${cat}: items only from this category`,
        body.items.every(i => RADIO_CATALOG[i.id].cat === cat));
}
check("each original id is listed in its original category",
      Object.entries(FIRMWARE_PRESETS).every(([id, p]) =>
        served[p.cat].body?.items.some(i => i.id === id)));
check("the three categories have distinct ETags",
      new Set(RADIO_CATEGORIES.map(c => served[c].res.headers.get("ETag"))).size === 3);
{
  const again = await call("/api/radio/catalog?cat=music");
  check("same content, same body and ETag on a repeat request",
        (await again.text()) === served.music.text &&
        again.headers.get("ETag") === served.music.res.headers.get("ETag"));
}

console.log("\nCatalog 304 / errors");
{
  const etag = served.news.res.headers.get("ETag");
  const cases = [
    ["matching ETag", etag, 304],
    ["weak form of the ETag", `W/${etag}`, 304],
    ["ETag inside a list", `"stale", ${etag}`, 304],
    ["wildcard", "*", 304],
    ["stale ETag", '"r1-00000000"', 200],
    ["another category's ETag", served.music.res.headers.get("ETag"), 200]
  ];
  for (const [label, tag, want] of cases) {
    const res = await call("/api/radio/catalog?cat=news", { headers: { "If-None-Match": tag } });
    const text = await res.text();
    check(`If-None-Match ${label} -> ${want}`, res.status === want, String(res.status));
    if (want === 304) {
      check(`  304 has no body but keeps ETag/Cache-Control`,
            text === "" && res.headers.get("ETag") === etag &&
            res.headers.get("Cache-Control") === "public, max-age=300");
    }
  }
  for (const q of ["", "?cat=", "?cat=NEWS", "?cat=all", "?cat=0", "?cat=news%3Bmusic",
                   "?cat=http%3A%2F%2Fexample.com", "?id=bbc_world_live"]) {
    const res = await call(`/api/radio/catalog${q}`);
    const body = await res.json().catch(() => null);
    check(`bad cat "${q || "(none)"}" -> 400 JSON`,
          res.status === 400 && body?.success === false && /cat must be/.test(body.error),
          `${res.status} ${JSON.stringify(body)}`);
  }
  const post = await call("/api/radio/catalog?cat=news", { method: "POST" });
  check("POST -> 405", post.status === 405 && post.headers.get("Allow")?.includes("GET"),
        String(post.status));
  const head = await call("/api/radio/catalog?cat=news", { method: "HEAD" });
  check("HEAD -> 200 with the ETag", head.status === 200 && head.headers.get("ETag") === etag);
  check("no upstream request was made for any catalog call", catalogFetches === 0,
        `${catalogFetches} fetches`);
}

console.log("\nCatalog bounds (builder)");
{
  const st = (id, extra = {}) =>
    ({ id, name: `Station ${id}`, cat: "music", kind: "stream", codec: "MP3", kbps: 128,
       url: `http://example.com/${id}`, ...extra });
  const ids = cat => buildRadioCatalog(st.list, cat).items.map(i => i.id);

  st.list = Array.from({ length: 21 }, (_, i) => st(`s${String(i).padStart(2, "0")}`));
  const cut = ids("music");
  check("21 items are cut to the first 20, in table order",
        cut.length === 20 && cut[0] === "s00" && cut[19] === "s19", cut.join(","));
  st.list = st.list.slice(0, 20);
  check("20 items are all kept", ids("music").length === 20);
  st.list = [st("only")];
  check("1 item is kept", ids("music").join() === "only");
  st.list = [];
  const empty = buildRadioCatalog(st.list, "music");
  check("an empty category is a valid catalog, not an error",
        empty !== null && empty.items.length === 0 && JSON.parse(empty.body).items.length === 0);
  check("an unknown category builds nothing", buildRadioCatalog([st("a")], "sports") === null);

  st.list = [
    st("a".repeat(39), { name: "Long Id" }),
    st("b".repeat(40), { name: "Too Long Id" }),
    st("empty_name", { name: "   " }),
    st("long_name", { name: "N".repeat(33) }),
    st("max_name", { name: "N".repeat(32) }),
    st("padded", { name: "  Padded  " }),
    st("non_ascii", { name: "Radio Café" }),
    st("dup"), st("dup", { name: "Second Dup" }),
    st("aac_feed"), st("wave_radio"),
    st("Upper_Case"), st("has-dash"),
    st("not_mp3", { codec: "AAC" }),
    st("retired", { catalog: false }),
    st("odd_rate", { kbps: 128.5 }),
    st("news_one", { cat: "news" })
  ];
  const got = buildRadioCatalog(st.list, "music").items;
  const gotIds = got.map(i => i.id);
  check("39-byte id kept, 40-byte id dropped (never truncated)",
        gotIds.includes("a".repeat(39)) && !gotIds.some(id => id.startsWith("b")));
  check("blank and 33-byte names dropped, 32-byte name kept",
        !gotIds.includes("empty_name") && !gotIds.includes("long_name") && gotIds.includes("max_name"));
  check("names are trimmed", got.find(i => i.id === "padded")?.n === "Padded");
  check("non-ASCII name dropped", !gotIds.includes("non_ascii"));
  check("duplicate id keeps only the first row",
        gotIds.filter(id => id === "dup").length === 1 &&
        got.find(i => i.id === "dup").n === "Station dup");
  check("ids the firmware would route away from MP3 are dropped",
        !gotIds.includes("aac_feed") && !gotIds.includes("wave_radio"));
  check("ids outside [a-z0-9_] are dropped",
        !gotIds.includes("Upper_Case") && !gotIds.includes("has-dash"));
  check("non-MP3 and retired stations are dropped",
        !gotIds.includes("not_mp3") && !gotIds.includes("retired"));
  check("non-integer bitrate is reported as 0 (unknown)",
        got.find(i => i.id === "odd_rate")?.b === 0);
  check("other categories' stations are not mixed in", !gotIds.includes("news_one"));
  check("retired stations stay resolvable in the live table",
        RADIO_STATIONS.filter(s => s.catalog === false).every(s => Object.hasOwn(RADIO_CATALOG, s.id)));
}

console.log("\nCatalog revisions");
{
  const base = [
    { id: "m1", name: "Music One", cat: "music", kind: "stream", codec: "MP3", kbps: 128, url: "http://a.test/1" },
    { id: "m2", name: "Music Two", cat: "music", kind: "stream", codec: "MP3", kbps: 128, url: "http://a.test/2" },
    { id: "n1", name: "News One",  cat: "news",  kind: "stream", codec: "MP3", kbps: 64,  url: "http://a.test/3" }
  ];
  const rev = (list, cat = "music") => buildRadioCatalog(list, cat).rev;
  const edit = (i, change) => base.map((s, j) => (j === i ? { ...s, ...change } : s));
  check("same table -> same rev", rev(base) === rev(base.map(s => ({ ...s }))));
  check("renaming a station changes the rev", rev(edit(0, { name: "Music Uno" })) !== rev(base));
  check("changing a bitrate changes the rev", rev(edit(0, { kbps: 96 })) !== rev(base));
  check("reordering changes the rev", rev([base[1], base[0], base[2]]) !== rev(base));
  check("adding a station changes the rev",
        rev([...base, { ...base[0], id: "m3", name: "Music Three" }]) !== rev(base));
  check("removing a station from the catalog changes the rev",
        rev(edit(1, { catalog: false })) !== rev(base));
  check("a stream URL change alone does not (the catalog has no URLs)",
        rev(edit(0, { url: "http://b.test/1" })) === rev(base));
  check("editing music leaves the news rev alone",
        rev(edit(0, { name: "Music Uno" }), "news") === rev(base, "news"));
  check("empty categories still differ by category",
        rev([], "news") !== rev([], "music"));
  check("etagMatches ignores an absent header", etagMatches(null, '"x"') === false);
}

// --- Compatibility of the existing radio routes -----------------------------

console.log("\nResolve route compatibility");
{
  const live = url => () => ({ ok: true, status: 200, url, body: { cancel: async () => {} } });
  stubFetch({ "nis.stream.publicradio.org": live("https://nis.stream.publicradio.org/nis.mp3") });
  const res = await call("/api/radio/resolve?id=mpr_news");
  const body = await res.json();
  check("a new https station resolves through the handler",
        res.status === 200 && body.success === true && body.id === "mpr_news");
  check("  ...keeping the existing response fields",
        ["success", "id", "name", "live", "episodeTitle", "proxied", "url"].every(k => k in body),
        Object.keys(body).join(","));
  check("  ...as a relative proxied path by default",
        body.proxied === true && body.url === "/api/radio/stream?id=mpr_news", body.url);
  check("  ...uncached, as a live stream", res.headers.get("Cache-Control") === "no-store");

  const http = await (await call("/api/radio/resolve?id=mpr_news&transport=http")).json();
  check("transport=http still returns an absolute plain-http proxy URL",
        http.url === "http://worker.test/api/radio/stream?id=mpr_news", http.url);

  stubFetch({ "stream0.wfmu.org": live("http://stream0.wfmu.org/freeform-128k") });
  const direct = await (await call("/api/radio/resolve?id=wfmu_freeform&transport=http")).json();
  check("transport=http leaves a direct http station direct",
        direct.proxied === false && direct.url === "http://stream0.wfmu.org/freeform-128k", direct.url);

  // A retired station leaves the catalog but must keep resolving for any
  // device that already has its id.
  const retired = RADIO_STATIONS.filter(s => s.catalog === false);
  const listed = RADIO_CATEGORIES.flatMap(cat => buildRadioCatalog(RADIO_STATIONS, cat).items.map(i => i.id));
  check("retired stations are not in the catalog", retired.every(s => !listed.includes(s.id)),
        retired.map(s => s.id).join(","));
  for (const s of retired) {
    stubFetch({ "": url => ({ ok: true, status: 200, url, body: { cancel: async () => {} } }) });
    const r = await (await call(`/api/radio/resolve?id=${s.id}`)).json();
    check(`retired id ${s.id} still resolves`, r.success === true && r.id === s.id, JSON.stringify(r));
  }

  for (const id of Object.keys(FIRMWARE_PRESETS)) {
    stubFetch({
      ".rss": feedResponse(FEED_HTTP_ENCLOSURE),
      ".xml": feedResponse(FEED_HTTP_ENCLOSURE),
      "": url => ({ ok: true, status: 200, url, body: { cancel: async () => {} } })
    });
    const r = await (await call(`/api/radio/resolve?id=${id}`)).json();
    check(`original id ${id} still resolves`, r.success === true && r.id === id, JSON.stringify(r));
  }
  const unknown = await call("/api/radio/resolve?id=not_a_station");
  check("unknown id is still a 404", unknown.status === 404);
}

console.log("\nRedirect policy");
{
  // Each stub answers for one URL, as a real server would.
  function stubRedirects(map) {
    const seen = [];
    globalThis.fetch = async (url, init = {}) => {
      seen.push(String(url));
      if (init.redirect !== "manual") throw new Error("redirects must be walked by hand");
      const loc = map[String(url)];
      if (loc) return new Response(null, { status: 302, headers: { Location: loc } });
      return new Response("audio", { status: 200 });
    };
    return seen;
  }
  let seen = stubRedirects({ "http://a.test/live": "/node/live", "http://a.test/node/live": "https://b.test/x.mp3" });
  check("relative and absolute redirects are followed to the end",
        (await followRedirects("http://a.test/live")) === "https://b.test/x.mp3", seen.join(" > "));

  const refused = {
    "loopback IP": "http://127.0.0.1/admin",
    "private IP": "http://10.0.0.5/",
    "IPv6 literal": "http://[::1]/",
    "localhost": "http://localhost:8000/",
    ".internal host": "http://metadata.internal/",
    "non-http scheme": "ftp://a.test/file.mp3",
    "credentials": "http://user:pass@a.test/x.mp3",
    "unexpected port": "http://a.test:22/"
  };
  for (const [label, target] of Object.entries(refused)) {
    seen = stubRedirects({ "http://a.test/live": target });
    await expectReject(`redirect to ${label} is refused`,
                       () => followRedirects("http://a.test/live"), "refused");
    check(`  ...without contacting it`, seen.length === 1, seen.join(" > "));
  }
  await expectReject("a refused starting URL is never fetched",
                     () => followRedirects("http://192.168.1.1/"), "refused");

  const chain = {};
  for (let i = 0; i < 7; i++) chain[`http://a.test/${i}`] = `http://a.test/${i + 1}`;
  seen = stubRedirects(chain);
  await expectReject("more than 5 redirects is an error",
                     () => followRedirects("http://a.test/0"), "too many");
  check("  ...after at most 6 requests", seen.length === 6, String(seen.length));
  stubRedirects({});
  check("port 8000 (Icecast) is allowed",
        (await followRedirects("http://a.test:8000/live")) === "http://a.test:8000/live");

  globalThis.fetch = async () => new Response("gone", { status: 404 });
  await expectReject("an upstream 404 is still an error",
                     () => followRedirects("http://a.test/live"), "404");
}

console.log("\nStream proxy");
{
  let upstreamRange = null;
  let upstreamCalls = 0;
  globalThis.fetch = async (url, init = {}) => {
    upstreamCalls++;
    if (init.redirect === "manual") return new Response(null, { status: 200 });   // resolve probe
    upstreamRange = new Headers(init.headers).get("Range");
    const body = new ReadableStream({
      start(c) { c.enqueue(new Uint8Array([0xff, 0xfb, 0x90, 0x64])); c.close(); }
    });
    return new Response(body, {
      status: 206,
      headers: { "Content-Type": "audio/mpeg", "Content-Range": "bytes 0-3/4", "Content-Length": "4" }
    });
  };
  const res = await call("/api/radio/stream?id=venice_classic", { headers: { Range: "bytes=0-" } });
  const bytes = new Uint8Array(await res.arrayBuffer());
  check("Range is passed upstream", upstreamRange === "bytes=0-", String(upstreamRange));
  check("206 and Content-Range survive the proxy",
        res.status === 206 && res.headers.get("Content-Range") === "bytes 0-3/4", String(res.status));
  check("Accept-Ranges is added to a 206", res.headers.get("Accept-Ranges") === "bytes");
  check("audio bytes and type pass through",
        bytes.length === 4 && bytes[0] === 0xff && res.headers.get("Content-Type") === "audio/mpeg");
  check("proxied audio is never cached", res.headers.get("Cache-Control") === "no-store");
  check("one probe plus one stream request upstream", upstreamCalls === 2, String(upstreamCalls));
  const bad = await call("/api/radio/stream?id=not_a_station");
  check("stream for an unknown id is a 404", bad.status === 404, String(bad.status));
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
