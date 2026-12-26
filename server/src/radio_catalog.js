// Radio station table and the curated catalog built from it.
//
// This file is the single source of truth for stations: /api/radio/resolve and
// /api/radio/stream look ids up in RADIO_CATALOG, and /api/radio/catalog serves
// the curated list built from the same rows. Firmware keeps its own ROM table
// (core/radio_preset.h) only as an offline fallback, so adding a station here
// and deploying is enough for devices that read the catalog.
//
// To add a station, see server/RADIO_CATALOG.md: run scripts/test-radio-live.mjs
// on it first and only list it once it decodes as MP3.

export const RADIO_CATEGORIES = ["news", "podcast", "music"];   // index = wire `category`

// Contract limits, shared with the firmware's parser (RADIO_EXPANSION_PLAN.md §4.1).
export const CATALOG_SCHEMA_VERSION = 1;
export const CATALOG_MAX_ITEMS = 20;
export const CATALOG_MAX_BODY_BYTES = 4096;
export const CATALOG_MAX_AGE_S = 300;
const ID_MAX_BYTES = 39;
const NAME_MAX_BYTES = 32;

// The firmware refuses a stream whose Content-Type or URL text contains any of
// these (http_mp3_source.h). A proxied stream's URL carries the id, so an id
// containing one would be routed away from the MP3 decoder.
const DEVICE_BLOCKED_SUBSTRINGS = ["aac", "mp4", "m4a", "ogg", "opus", "flac", "wav"];

// One row per station. `kind`: "stream" is already playable audio, "rss" is a
// podcast feed whose newest <enclosure> is looked up at resolve time.
// `kbps` is a reference bitrate only (0 = unknown or varies per episode).
// `catalog: false` keeps the id resolvable for devices that already have it
// while removing it from /api/radio/catalog: retire stations that way, never
// by deleting the row, or older devices lose a station they can still select.
//
// The first six ids are the firmware ROM presets and must not change.
export const RADIO_STATIONS = [
  { id: "bbc_world_live",     name: "BBC World Service",    cat: "news",    kind: "stream", codec: "MP3", kbps: 56,
    url: "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service" },
  { id: "bbc_global_podcast", name: "BBC Global News",      cat: "podcast", kind: "rss",    codec: "MP3", kbps: 0,
    url: "https://podcasts.files.bbci.co.uk/p02nq0gn.rss" },
  { id: "npr_news_now",       name: "NPR News Now",         cat: "podcast", kind: "rss",    codec: "MP3", kbps: 0,
    url: "https://feeds.npr.org/500005/podcast.xml" },
  { id: "nhk_world_news",     name: "NHK World English",    cat: "podcast", kind: "rss",    codec: "MP3", kbps: 0,
    url: "https://www.nhk.or.jp/rj/podcast/rss/english.xml" },
  { id: "radio_paradise",     name: "Radio Paradise",       cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://stream.radioparadise.com/mp3-128" },
  { id: "fip_france",         name: "FIP Radio France",     cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://icecast.radiofrance.fr/fip-midfi.mp3" },

  // Added 2026-12-26. Each decoded as MPEG-1 Layer III at 44.1/48 kHz, 128 kbps,
  // the same format as the two presets already proven on hardware.
  { id: "mpr_news",           name: "MPR News",             cat: "news",    kind: "stream", codec: "MP3", kbps: 128,
    url: "https://nis.stream.publicradio.org/nis.mp3" },
  { id: "wbez_chicago",       name: "WBEZ Chicago",         cat: "news",    kind: "stream", codec: "MP3", kbps: 128,
    url: "https://stream.wbez.org/wbez128.mp3" },
  { id: "franceinfo",         name: "franceinfo (French)",  cat: "news",    kind: "stream", codec: "MP3", kbps: 128,
    url: "http://icecast.radiofrance.fr/franceinfo-midfi.mp3" },
  { id: "fip_jazz",           name: "FIP Jazz",             cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://icecast.radiofrance.fr/fipjazz-midfi.mp3" },
  { id: "france_musique",     name: "France Musique",       cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://icecast.radiofrance.fr/francemusique-midfi.mp3" },
  { id: "venice_classic",     name: "Venice Classic Radio", cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "https://uk2.streamingpulse.com/ssl/vcr1" },
  { id: "wfmu_freeform",      name: "WFMU Freeform Radio",  cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://stream0.wfmu.org/freeform-128k" },

  // Retired 2026-12-26, the day they were added. They play, but SomaFM answered
  // the deployed Worker's resolve probe with 403 in 5 of 22 tries (once it timed
  // out instead); other stations were 12/12. Kept resolvable, per the rule above.
  { id: "soma_groove_salad",  name: "SomaFM Groove Salad",  cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://ice1.somafm.com/groovesalad-128-mp3", catalog: false },
  { id: "soma_defcon",        name: "SomaFM DEF CON Radio", cat: "music",   kind: "stream", codec: "MP3", kbps: 128,
    url: "http://ice1.somafm.com/defcon-128-mp3", catalog: false }
];

// id -> station, for resolve/stream. First row wins on a duplicate id; the
// offline tests reject duplicates so that never reaches a deploy. No prototype,
// so an id such as "constructor" finds nothing rather than Object's own method.
export const RADIO_CATALOG = Object.create(null);
for (const s of RADIO_STATIONS) {
  if (!Object.hasOwn(RADIO_CATALOG, s.id)) RADIO_CATALOG[s.id] = s;
}

// Returns the catalog item for a station, or null if the station must not be
// offered: retired, not MP3, or a field the firmware would reject or truncate.
function catalogItem(s) {
  if (s.catalog === false || s.codec !== "MP3") return null;
  if (typeof s.id !== "string" || !/^[a-z0-9_]+$/.test(s.id) || s.id.length > ID_MAX_BYTES) return null;
  if (DEVICE_BLOCKED_SUBSTRINGS.some(bad => s.id.includes(bad))) return null;
  const n = typeof s.name === "string" ? s.name.trim() : "";
  if (!n || n.length > NAME_MAX_BYTES || !/^[\x20-\x7e]+$/.test(n)) return null;
  const b = Number.isInteger(s.kbps) && s.kbps >= 0 && s.kbps <= 0xffff ? s.kbps : 0;
  return { id: s.id, n, c: "MP3", b };
}

// FNV-1a, 32-bit. Only needs to change whenever the content does; it is not
// a security boundary.
function fnv1a32(text) {
  let h = 0x811c9dc5;
  for (let i = 0; i < text.length; i++) {
    h ^= text.charCodeAt(i);
    h = Math.imul(h, 0x01000193);
  }
  return (h >>> 0).toString(16).padStart(8, "0");
}

// Builds one category's catalog. Pure, so tests can feed it edge-case tables.
// `rev` is derived from the content, per category: editing a music station
// changes the music rev and ETag and leaves news and podcast cached.
// Returns null for an unknown category.
export function buildRadioCatalog(stations, cat) {
  const category = RADIO_CATEGORIES.indexOf(cat);
  if (category < 0) return null;

  const seen = new Set();
  const items = [];
  for (const s of stations) {
    if (s.cat !== cat || seen.has(s.id)) continue;
    const item = catalogItem(s);
    if (!item) continue;
    seen.add(item.id);
    items.push(item);
    if (items.length === CATALOG_MAX_ITEMS) break;   // table order decides who is cut
  }

  const rev = `r${CATALOG_SCHEMA_VERSION}-${fnv1a32(JSON.stringify({ category, items }))}`;
  let body = JSON.stringify({ v: CATALOG_SCHEMA_VERSION, rev, category, items });
  // Not reachable with the field limits above (20 full-length items are ~2 KB);
  // kept so a future field cannot silently push the body past the device cap.
  while (body.length > CATALOG_MAX_BODY_BYTES && items.length) {
    items.pop();
    body = JSON.stringify({ v: CATALOG_SCHEMA_VERSION, rev, category, items });
  }
  return { rev, etag: `"${rev}"`, category, items, body };
}

const builtCatalogs = new Map();

// The live table's catalog for `cat`, built once per isolate.
export function radioCatalogFor(cat) {
  if (!RADIO_CATEGORIES.includes(cat)) return null;
  if (!builtCatalogs.has(cat)) builtCatalogs.set(cat, buildRadioCatalog(RADIO_STATIONS, cat));
  return builtCatalogs.get(cat);
}

// True if an If-None-Match header names `etag` (weak or strong form, or "*").
export function etagMatches(ifNoneMatch, etag) {
  if (!ifNoneMatch) return false;
  return ifNoneMatch.split(",").some(tag => {
    const t = tag.trim();
    return t === "*" || t.replace(/^W\//, "") === etag;
  });
}
