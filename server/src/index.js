// Cloudflare Workers AI All-In-One Backend with Server-Side Edge-TTS & General LLM

import { RADIO_STATIONS, RADIO_CATALOG, CATALOG_MAX_AGE_S, radioCatalogFor, etagMatches } from "./radio_catalog.js";

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);

    // WebSocket Upgrade Handler for ESP32 & Web Simulator
    if (request.headers.get("Upgrade") === "websocket") {
      const pair = new WebSocketPair();
      const [client, server] = Object.values(pair);

      server.accept();
      handleWebSocketSession(server, env);

      return new Response(null, { status: 101, webSocket: client });
    }

    const corsHeaders = {
      "Access-Control-Allow-Origin": env.ALLOWED_ORIGIN || "*",
      "Access-Control-Allow-Methods": "GET, POST, OPTIONS",
      "Access-Control-Allow-Headers": "Content-Type",
      "Content-Type": "application/json"
    };

    if (request.method === "OPTIONS") {
      return new Response(null, { headers: corsHeaders });
    }

    if (url.pathname === "/health") {
      return new Response(
        JSON.stringify({ status: "online", backend: "Cloudflare Workers AI", freeTier: true, tts: true }),
        { headers: corsHeaders }
      );
    }

    if (url.pathname === "/api/chat" && request.method === "POST") {
      try {
        const body = await request.json();
        const userPrompt = body.prompt || "你好";
        const result = await processIntentAndLLM(env, userPrompt);
        const audioUrl = buildAudioUrl(result);
        return new Response(
          JSON.stringify({ success: true, prompt: userPrompt, audioUrl, ...result }),
          { headers: corsHeaders }
        );
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    // Raw 16kHz Mono 16-bit PCM ASR Endpoint
    if (url.pathname === "/api/asr" && request.method === "POST") {
      try {
        const pcm = new Uint8Array(await request.arrayBuffer());
        if (pcm.byteLength < 3200) {
          return new Response(JSON.stringify({ success: false, error: "too short" }), { status: 400, headers: corsHeaders });
        }
        if (pcm.byteLength > 480 * 1024) {
          return new Response(JSON.stringify({ success: false, error: "too long" }), { status: 413, headers: corsHeaders });
        }
        const wav = pcmToWav(pcm, 16000, 1);
        const b64Wav = uint8ArrayToBase64(new Uint8Array(wav));
        let text = "";
        try {
          const r = await env.AI.run("@cf/openai/whisper-large-v3-turbo", {
            audio: b64Wav,
            language: "zh",
            task: "transcribe",
            vad_filter: true
          });
          text = (r.text || "").trim();
        } catch (e1) {
          console.warn("[ASR] whisper-large-v3-turbo failed, falling back to whisper:", e1.message);
          const r = await env.AI.run("@cf/openai/whisper", {
            audio: [...new Uint8Array(wav)]
          });
          text = (r.text || "").trim();
        }
        return new Response(JSON.stringify({ success: true, text }), { headers: corsHeaders });
      } catch (err) {
        return new Response(JSON.stringify({ success: false, error: err.message }), { status: 500, headers: corsHeaders });
      }
    }

    // One-round-trip Audio POST /api/voice
    if (url.pathname === "/api/voice" && request.method === "POST") {
      try {
        const pcm = new Uint8Array(await request.arrayBuffer());
        if (pcm.byteLength < 3200) {
          return new Response(JSON.stringify({ success: false, error: "too short" }), { status: 400, headers: corsHeaders });
        }
        const wav = pcmToWav(pcm, 16000, 1);
        const b64Wav = uint8ArrayToBase64(new Uint8Array(wav));
        let text = "";
        try {
          const r = await env.AI.run("@cf/openai/whisper-large-v3-turbo", {
            audio: b64Wav,
            language: "zh",
            task: "transcribe",
            vad_filter: true
          });
          text = (r.text || "").trim();
        } catch (e1) {
          const r = await env.AI.run("@cf/openai/whisper", {
            audio: [...new Uint8Array(wav)]
          });
          text = (r.text || "").trim();
        }

        if (!text) {
          return new Response(JSON.stringify({ success: false, error: "ASR_EMPTY" }), { status: 400, headers: corsHeaders });
        }

        const result = await processIntentAndLLM(env, text);
        const audioUrl = buildAudioUrl(result);
        return new Response(
          JSON.stringify({ success: true, text, audioUrl, ...result }),
          { headers: corsHeaders }
        );
      } catch (err) {
        return new Response(JSON.stringify({ success: false, error: err.message }), { status: 500, headers: corsHeaders });
      }
    }

    // Live weather readings for the dashboard ENVIRONMENT card (ESP32 + simulator).
    // The client renders whatever this returns; it holds no readings of its own.
    if (url.pathname === "/api/weather") {
      try {
        const weather = await getWeather(env, url.searchParams.get("city"));
        return new Response(JSON.stringify({ success: true, weather }), { headers: corsHeaders });
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: 502, headers: corsHeaders }
        );
      }
    }

    // Voice-driven track search. Two upstreams: one supplies playable audio, the
    // other artist metadata. Neither is required — a result with tracks but no
    // metadata is still useful, so the two are raced rather than chained.
    if (url.pathname === "/api/music/search") {
      const q = (url.searchParams.get("q") || "").trim().slice(0, MUSIC_QUERY_MAX_CHARS);
      if (!q) {
        return new Response(
          JSON.stringify({ success: false, error: "missing query" }),
          { status: 400, headers: corsHeaders }
        );
      }
      try {
        const { tracks, artistMeta } = await searchMusic(q, env);
        return new Response(JSON.stringify({ success: true, query: q, artistMeta, tracks }), {
          headers: {
            // Same query, same answer, for long enough to cover a user retrying
            // a phrase the recogniser mangled the first time.
            ...corsHeaders,
            "Cache-Control": "public, max-age=300"
          }
        });
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: err.status || 502, headers: corsHeaders }
        );
      }
    }

    // Byte pipe for track audio, for the same reason /api/radio/stream exists:
    // the upstream CDN is HTTPS-only and the device has no RAM budget for a TLS
    // session. The URL is taken as a parameter rather than re-resolved from a
    // track id — re-running the search would cost a second round trip — so the
    // host is checked against an allowlist to keep this from being an open proxy.
    if (url.pathname === "/api/music/stream") {
      const target = url.searchParams.get("url") || "";
      try {
        const origin = assertAllowedMusicOrigin(target, env);
        const upstream = await fetch(origin, {
          headers: {
            "User-Agent": MUSIC_USER_AGENT,
            ...(request.headers.get("Range") ? { Range: request.headers.get("Range") } : {})
          },
          signal: AbortSignal.timeout(MUSIC_STREAM_TIMEOUT_MS)
        });
        if (!upstream.ok && upstream.status !== 206) {
          throw Object.assign(new Error(`Upstream returned ${upstream.status}`), { status: 502 });
        }

        const passthrough = new Headers({
          // Without this the browser plays the audio but Web Audio cannot analyse
          // it, so the spectrum bars would read all zeros.
          "Access-Control-Allow-Origin": env.ALLOWED_ORIGIN || "*",
          "Content-Type": upstream.headers.get("Content-Type") || "audio/mpeg",
          "Cache-Control": "no-store"
        });
        // A media element opens with `Range: bytes=0-`, so the upstream answers
        // 206 — and a 206 without Content-Range is malformed, which browsers
        // reject outright even though curl accepts it.
        for (const h of ["Content-Range", "Accept-Ranges", "Content-Length"]) {
          const v = upstream.headers.get(h);
          if (v) passthrough.set(h, v);
        }
        if (upstream.status === 206 && !passthrough.has("Accept-Ranges")) {
          passthrough.set("Accept-Ranges", "bytes");
        }
        passthrough.set("Access-Control-Expose-Headers",
                        "Content-Length, Content-Range, Accept-Ranges, Content-Type");

        return new Response(upstream.body, { status: upstream.status, headers: passthrough });
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: err.status || 502, headers: corsHeaders }
        );
      }
    }

    // Curated station list for one UI category, built from the same table that
    // resolve uses. Names and ids only: a device still asks /api/radio/resolve
    // for the stream, so nothing here goes stale when a CDN URL changes.
    // Contract: RADIO_EXPANSION_PLAN.md section 4.1 (esp32-lcd154 repo).
    if (url.pathname === "/api/radio/catalog") {
      if (request.method !== "GET" && request.method !== "HEAD") {
        return new Response(
          JSON.stringify({ success: false, error: "Method not allowed" }),
          { status: 405, headers: { ...corsHeaders, Allow: "GET, HEAD, OPTIONS" } }
        );
      }
      const catalog = radioCatalogFor(url.searchParams.get("cat"));
      if (!catalog) {
        return new Response(
          JSON.stringify({ success: false, error: "cat must be one of: news, podcast, music" }),
          { status: 400, headers: corsHeaders }
        );
      }
      const headers = {
        ...corsHeaders,
        "Cache-Control": `public, max-age=${CATALOG_MAX_AGE_S}`,
        ETag: catalog.etag,
        "Access-Control-Expose-Headers": "ETag"
      };
      if (etagMatches(request.headers.get("If-None-Match"), catalog.etag)) {
        delete headers["Content-Type"];
        return new Response(null, { status: 304, headers });
      }
      return new Response(request.method === "HEAD" ? null : catalog.body, { headers });
    }

    // Resolves a radio preset to a final, directly-playable plain-HTTP MP3 URL.
    // The device has one HTTP client and an MP3 decoder and nothing else: it cannot
    // parse RSS, and TLS would cost it RAM it needs for decode buffers. So the two
    // messy parts — podcast feeds that are XML rather than audio, and HTTPS origins —
    // are handled here instead. See docs/PLAN_RADIO.md section 6.
    if (url.pathname === "/api/radio/resolve") {
      const id = url.searchParams.get("id") || "";
      // Opt-in for RAM-constrained devices (e.g. esp32_wroom32_audio, no PSRAM)
      // that cannot afford a TLS session once Bluetooth A2DP is already up.
      // Default clients are untouched: the relative path they already expect.
      const wantHttpStream = url.searchParams.get("transport") === "http";
      try {
        const resolved = await resolveRadioPreset(id, wantHttpStream ? `http://${url.host}` : null);
        return new Response(JSON.stringify({ success: true, ...resolved }), {
          headers: {
            ...corsHeaders,
            // Live streams must never be cached; a podcast episode URL is stable
            // until the feed publishes the next one, so cache it briefly.
            "Cache-Control": resolved.live ? "no-store" : "public, max-age=600"
          }
        });
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: err.status || 502, headers: corsHeaders }
        );
      }
    }

    // Byte pipe for presets whose origin is HTTPS-only. Terminates TLS here so the
    // device sees plain HTTP. Only reached for the short podcast episodes; the
    // always-on live stations resolve to a direct http:// origin and never hit this.
    if (url.pathname === "/api/radio/stream") {
      const id = url.searchParams.get("id") || "";
      try {
        const origin = await resolveRadioOrigin(id);
        const upstream = await fetch(origin.url, {
          headers: {
            "User-Agent": RADIO_USER_AGENT,
            // Pass Range through so the device can resume after a drop.
            ...(request.headers.get("Range") ? { Range: request.headers.get("Range") } : {})
          }
        });
        if (!upstream.ok && upstream.status !== 206) {
          throw Object.assign(new Error(`Upstream returned ${upstream.status}`), { status: 502 });
        }
        const passthrough = new Headers({
          // Without this the browser will still *play* the audio but Web Audio
          // cannot analyse it: createMediaElementSource on a non-CORS cross-origin
          // stream yields silence, so the spectrum bars would read all zeros.
          "Access-Control-Allow-Origin": env.ALLOWED_ORIGIN || "*",
          "Content-Type": upstream.headers.get("Content-Type") || "audio/mpeg",
          "Cache-Control": "no-store"
        });

        // Range plumbing has to survive the hop. A media element opens with
        // `Range: bytes=0-`, so the upstream answers 206 — and a 206 without
        // Content-Range is malformed, which browsers reject outright
        // (NotSupportedError) even though curl happily accepts it.
        for (const h of ["Content-Range", "Accept-Ranges", "Content-Length"]) {
          const v = upstream.headers.get(h);
          if (v) passthrough.set(h, v);
        }
        if (upstream.status === 206 && !passthrough.has("Accept-Ranges")) {
          passthrough.set("Accept-Ranges", "bytes");
        }
        // Let the page read what it needs to show buffering/seek state.
        passthrough.set("Access-Control-Expose-Headers",
                        "Content-Length, Content-Range, Accept-Ranges, Content-Type");

        return new Response(upstream.body, { status: upstream.status, headers: passthrough });
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: err.status || 502, headers: corsHeaders }
        );
      }
    }

    // High-Quality Server-Side TTS MP3 Endpoint for ESP32 & Web Simulator
    if (url.pathname === "/api/tts") {
      // Capped: this endpoint is unauthenticated, and the Google fallback silently
      // truncates past ~200 chars anyway. Our own speech lines are far shorter.
      const text = (url.searchParams.get("text") || "你好").slice(0, TTS_MAX_CHARS);
      const voice = url.searchParams.get("voice") || env.DEFAULT_TTS_VOICE || "zh-CN-XiaoxiaoNeural";
      try {
        const audioBuffer = await synthesizeTTS(text, voice);
        return new Response(audioBuffer, {
          headers: {
            "Access-Control-Allow-Origin": env.ALLOWED_ORIGIN || "*",
            "Content-Type": "audio/mpeg",
            "Cache-Control": "public, max-age=86400"
          }
        });
      } catch (err) {
        return new Response(
          JSON.stringify({ success: false, error: err.message }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    return new Response(
      JSON.stringify({ message: "ESP32 Cyber Desk Companion Backend Online", wsEndpoint: "/ws", ttsEndpoint: "/api/tts" }),
      { headers: corsHeaders }
    );
  }
};

// --- Music search & stream resolution ---
//
// Mirrors core/music_track.h. There is no catalogue here on purpose: unlike the
// radio, every track is the answer to a query the user spoke, so the only fixed
// things are the upstreams and the shape we hand back.

const MUSIC_USER_AGENT = "esp32-cyber-desk/1.0 (+music)";
const MUSIC_QUERY_MAX_CHARS = 64;
const MUSIC_SEARCH_TIMEOUT_MS = 6000;
const MUSIC_STREAM_TIMEOUT_MS = 15000;

// Matches core::MUSIC_MAX_RESULTS. Sending more would only be discarded by both
// front-ends, and each entry costs the device a fixed 66-byte slot.
const MUSIC_MAX_RESULTS = 4;

// Unofficial third-party mirror. It is the weakest link in this feature — no
// contract, no status page — so it is overridable without a code change, and its
// failure is reported rather than swallowed.
const MUSIC_SEARCH_API_DEFAULT = "https://music-api.albatross0071.workers.dev";

// Hosts /api/music/stream will relay. Anything else is refused, so the endpoint
// cannot be used as a general-purpose proxy by anyone who finds the URL. Kept in
// step with whatever MUSIC_SEARCH_API resolves its audio to.
const MUSIC_STREAM_HOSTS_DEFAULT = ["aac.saavncdn.com", "c.saavncdn.com"];

function musicStreamHosts(env) {
  const configured = (env && env.MUSIC_STREAM_HOSTS) || "";
  const list = configured.split(",").map((h) => h.trim()).filter(Boolean);
  return list.length > 0 ? list : MUSIC_STREAM_HOSTS_DEFAULT;
}

function assertAllowedMusicOrigin(raw, env) {
  if (!raw) throw Object.assign(new Error("missing url"), { status: 400 });
  let parsed;
  try {
    parsed = new URL(raw);
  } catch {
    throw Object.assign(new Error("malformed url"), { status: 400 });
  }
  if (parsed.protocol !== "https:" && parsed.protocol !== "http:") {
    throw Object.assign(new Error("unsupported scheme"), { status: 400 });
  }
  // Exact host match, not a suffix test: a suffix check for "saavncdn.com" would
  // also accept "notsaavncdn.com".
  if (!musicStreamHosts(env).includes(parsed.hostname)) {
    throw Object.assign(new Error("host not allowed"), { status: 403 });
  }
  return parsed.toString();
}

async function searchMusic(query, env) {
  const fetchJson = (u) =>
    fetch(u, {
      headers: { "User-Agent": MUSIC_USER_AGENT },
      signal: AbortSignal.timeout(MUSIC_SEARCH_TIMEOUT_MS)
    })
      .then((r) => (r.ok ? r.json() : null))
      .catch(() => null);

  const searchApi = (env && env.MUSIC_SEARCH_API) || MUSIC_SEARCH_API_DEFAULT;
  const [audioRes, metaRes] = await Promise.all([
    fetchJson(`${searchApi}/api/search/songs?query=${encodeURIComponent(query)}`),
    fetchJson(`https://www.theaudiodb.com/api/v1/json/2/search.php?s=${encodeURIComponent(query)}`)
  ]);

  // The audio upstream is the only one that can fail the whole request: metadata
  // is decoration, but a result with no playable stream is not a result.
  if (!audioRes) {
    throw Object.assign(new Error("music search upstream unavailable"), { status: 502 });
  }

  const results = (audioRes.data && audioRes.data.results) || [];
  const tracks = results
    .map((t) => {
      const best = t.downloadUrl && t.downloadUrl.length > 0
        ? t.downloadUrl[t.downloadUrl.length - 1].url
        : "";
      return {
        id: t.id,
        name: t.name || "",
        year: t.year || "",
        // Upstream reports seconds; both front-ends want seconds too, but the
        // field has been seen absent on singles.
        durationSec: Number(t.duration) || 0,
        image: t.image && t.image.length > 0 ? t.image[t.image.length - 1].url : "",
        artist: t.artists && t.artists.primary
          ? t.artists.primary.map((a) => a.name).join(", ")
          : (t.album ? t.album.name : ""),
        // Always proxied. Handing the device an https:// CDN URL would give it
        // something it cannot open — see the endpoint comment above.
        streamUrl: best ? `/api/music/stream?url=${encodeURIComponent(best)}` : ""
      };
    })
    .filter((t) => t.streamUrl)
    .slice(0, MUSIC_MAX_RESULTS);

  let artistMeta = null;
  if (metaRes && metaRes.artists && metaRes.artists.length > 0) {
    const a = metaRes.artists[0];
    artistMeta = {
      name: a.strArtist,
      genre: a.strGenre || "",
      style: a.strStyle || "",
      formedYear: a.intFormedYear || "",
      country: a.strCountry || "",
      thumb: a.strArtistCutout || a.strArtistThumb || "",
      bio: a.strBiographyCN || a.strBiographyEN || "",
      mvUrl: a.strMusicVid || ""
    };
  }

  return { tracks, artistMeta };
}

// --- Radio preset resolution ---
// Stations live in radio_catalog.js, which /api/radio/catalog is built from too.
// The original six ids mirror RADIO_PRESETS in core/radio_preset.h and must not
// change: that id is all an older device sends. `kind` is the part the firmware
// cannot deal with: "stream" is already playable audio, "rss" is a podcast feed
// whose newest <enclosure> has to be looked up before anything can be decoded.

const RADIO_USER_AGENT = "esp32-cyber-desk/1.0 (+radio)";

// Feeds are a few hundred KB at most; this cap keeps a pathological feed from
// blowing the Worker's memory while still covering the first <item> by a wide margin.
const RSS_MAX_BYTES = 512 * 1024;

// Longest URL we will hand the device to fetch directly. Podcast CDNs sign their
// episode URLs: the BBC's run past 2700 characters, which would force a matching
// buffer into firmware RAM. Anything over this goes through the proxy instead, so
// the device's URL buffer can be a fixed, small size.
const MAX_DIRECT_URL_LEN = 512;

// Bounds on the redirect walk in followRedirects(). Each hop is a fresh
// connection to a live stream, so neither may be open-ended.
const RADIO_MAX_REDIRECTS = 5;
const RADIO_PROBE_TIMEOUT_MS = 8000;

// Ports a stream may be served on. Icecast/Shoutcast commonly use 8000/8080.
const RADIO_ALLOWED_PORTS = new Set(["", "80", "443", "8000", "8080", "8443"]);

function radioError(message, status) {
  return Object.assign(new Error(message), { status });
}

// Resolves a preset id to the real upstream audio URL, following the feed and any
// redirects. Returns the origin URL — not what the device should connect to; see
// resolveRadioPreset for that.
async function resolveRadioOrigin(id) {
  const entry = Object.hasOwn(RADIO_CATALOG, id) ? RADIO_CATALOG[id] : null;
  if (!entry) throw radioError(`Unknown radio preset: ${id || "(missing id)"}`, 404);

  let target = entry.url;
  let episodeTitle = null;

  if (entry.kind === "rss") {
    const episode = await fetchLatestEpisode(entry.url);
    target = episode.url;
    episodeTitle = episode.title;
  }

  return { entry, url: await followRedirects(target), episodeTitle };
}

// Public shape returned to the device. `streamBaseHttp`, when set, is a plain
// "http://host" origin to prefix the proxied stream path with instead of
// leaving it relative — see the /api/radio/resolve handler for why.
async function resolveRadioPreset(id, streamBaseHttp = null) {
  const { entry, url, episodeTitle } = await resolveRadioOrigin(id);

  // A plain-HTTP origin can be streamed directly, which keeps the always-on live
  // stations off our bandwidth entirely. HTTPS origins must come back through the
  // proxy, because the device has no RAM budget for a TLS session — and so must
  // over-long signed URLs, which it has no buffer for.
  const direct = url.startsWith("http://") && url.length <= MAX_DIRECT_URL_LEN;
  const proxiedPath = `/api/radio/stream?id=${encodeURIComponent(id)}`;

  return {
    id,
    name: entry.name,
    live: entry.kind === "stream",
    episodeTitle,
    proxied: !direct,
    url: direct ? url : (streamBaseHttp ? `${streamBaseHttp}${proxiedPath}` : proxiedPath)
  };
}

// Pulls the newest <enclosure> out of a podcast feed. Deliberately regex-based:
// a real XML parse would cost more than it buys for a single well-known field,
// and the feeds in the catalogue wrap titles in CDATA that a naive parse trips on.
async function fetchLatestEpisode(feedUrl) {
  const res = await fetch(feedUrl, { headers: { "User-Agent": RADIO_USER_AGENT } });
  if (!res.ok) throw radioError(`Feed fetch failed (${res.status})`, 502);

  const xml = (await res.text()).slice(0, RSS_MAX_BYTES);

  // Scope to the first <item> so a channel-level <enclosure> cannot win.
  const firstItem = xml.match(/<item[\s>][\s\S]*?<\/item>/i);
  const scope = firstItem ? firstItem[0] : xml;

  const enclosure = scope.match(/<enclosure[^>]+url=["']([^"']+)["']/i);
  if (!enclosure) throw radioError("Feed contained no <enclosure> audio URL", 502);

  const rawTitle = scope.match(/<title>([\s\S]*?)<\/title>/i);
  const title = rawTitle
    ? rawTitle[1].replace(/<!\[CDATA\[([\s\S]*?)\]\]>/g, "$1").trim()
    : null;

  return { url: decodeXmlEntities(enclosure[1]), title };
}

function decodeXmlEntities(s) {
  return s.replace(/&amp;/g, "&").replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, '"');
}

// Rejects an upstream URL the Worker should not connect to on a station's
// behalf: anything but http(s), embedded credentials, unusual ports, and names
// or IP literals that point at loopback/private space. This is a check on the
// URL text only; it cannot see where a public hostname resolves. What keeps
// this from being an open proxy is that every starting URL comes from the
// station table, never from the request.
function assertSafeRadioUrl(raw) {
  let u;
  try { u = new URL(raw); } catch { throw radioError("Upstream URL is not valid", 502); }
  const host = u.hostname.toLowerCase();
  const isIpLiteral = /^\d+\.\d+\.\d+\.\d+$/.test(host) || host.startsWith("[");
  if ((u.protocol !== "http:" && u.protocol !== "https:") ||
      u.username || u.password ||
      !RADIO_ALLOWED_PORTS.has(u.port) ||
      isIpLiteral || host === "localhost" ||
      /\.(localhost|local|internal|home\.arpa)$/.test(host)) {
    throw radioError(`Upstream URL refused: ${u.protocol}//${host}${u.port ? ":" + u.port : ""}`, 502);
  }
  return u.href;
}

async function cancelBody(res) {
  if (res.body) {
    try { await res.body.cancel(); } catch { /* already closed */ }
  }
}

// Follows redirects to learn the final URL and, more importantly, its scheme.
// Hops are walked by hand so each target is checked before it is contacted,
// with a cap on both hop count and the wait for headers. Bodies are cancelled
// immediately: for a live stream they would otherwise run forever.
async function followRedirects(url) {
  let current = assertSafeRadioUrl(url);
  for (let hop = 0; ; hop++) {
    const res = await fetch(current, {
      redirect: "manual",
      headers: { "User-Agent": RADIO_USER_AGENT },
      signal: AbortSignal.timeout(RADIO_PROBE_TIMEOUT_MS)
    });
    const location = res.status >= 300 && res.status < 400 ? res.headers.get("Location") : null;
    await cancelBody(res);
    if (!location) {
      if (!res.ok) throw radioError(`Origin fetch failed (${res.status})`, 502);
      return assertSafeRadioUrl(res.url || current);
    }
    if (hop >= RADIO_MAX_REDIRECTS) throw radioError("Origin redirected too many times", 502);
    current = assertSafeRadioUrl(new URL(location, current).href);
  }
}

// --- Topic Table: one keyword set, read two ways ---
// `exec` is what happens when the user is commanding; `brief` is what gets spoken
// when they are asking about the feature instead. Keeping both on one entry is why
// "打开双摆" and "介绍一下双摆的原理" can share keywords without colliding.
//
// Ordered most-specific first: a prompt naming a concrete mode ("太阳系") must win
// over the generic lab launcher ("科学实验室") that follows it.
const TOPICS = [
  {
    id: "solar",
    keywords: ["太阳系", "开普勒", "solar"],
    exec: { action: "LAUNCH_SOLAR_SYSTEM", speech: "好的，正在为您开启 2D 太阳系行星轨道实验室！", targetApp: "science", mode: 0 },
    brief: "太阳系实验按开普勒定律实时演算行星轨道，你可以看到近日点更快、远日点更慢的真实速度变化，也能调整时间流速观察长周期的轨道进动。"
  },
  {
    id: "fourier",
    keywords: ["傅里叶", "外环", "分解", "fourier"],
    exec: { action: "LAUNCH_FOURIER", speech: "好的，正在为您加载傅里叶外环分解矢量图！", targetApp: "science", mode: 1 },
    brief: "傅里叶实验用一串首尾相连的旋转圆环，把任意周期波形分解成正弦分量的叠加。圆环越多还原越精确，你能直观看到方波是怎么被正弦波拼出来的。"
  },
  {
    id: "pendulum",
    keywords: ["双摆", "混沌", "pendulum"],
    exec: { action: "LAUNCH_CHAOS_PENDULUM", speech: "好的，正在启动双摆混沌物理模拟器！", targetApp: "science", mode: 2 },
    brief: "双摆是经典的混沌系统。两根摆杆的运动没有解析解，初始角度差万分之一度，几秒后轨迹就会完全分道扬镳。屏幕上会拖出摆锤的历史轨迹。"
  },
  {
    id: "science",
    keywords: ["科学", "实验室", "science"],
    exec: { action: "LAUNCH_SCIENCE_LAB", speech: "好的，正在为您打开科学实验室！", targetApp: "science", mode: 0 },
    brief: "科学实验室里有三个实验。太阳系，按开普勒定律演示行星轨道；傅里叶分解，用旋转外环画出任意波形；双摆混沌，展示初始条件的微小差异如何放大。你想看哪一个？"
  },
  {
    id: "reminder",
    keywords: ["备忘", "日程", "提醒列表", "reminder"],
    // requireNav: "备忘/日程" also appear in add/delete requests ("加个备忘 15点开会"),
    // so this only launches the panel when paired with an explicit navigation verb.
    requireNav: true,
    exec: { action: "LAUNCH_REMINDER", speech: "好的，正在为您打开备忘提醒面板！", targetApp: "reminder" },
    brief: "备忘提醒可以用一句话添加日程，比如说提醒我下午三点开会，我会自动解析出时间和事项。也可以说删掉某条提醒，我会先跟你确认再删。"
  },
  {
    id: "radio",
    keywords: ["电台", "广播", "新闻", "bbc", "npr", "radio"],
    requireNav: true,
    exec: { action: "LAUNCH_RADIO", speech: "好的，正在为您开启 Cyber 实时电台与 BBC 新闻广播！", targetApp: "radio" },
    brief: "网络电台集成 BBC World Service 24小时直播、BBC 全球新闻播客和 NPR 5分钟新闻快报，支持实时 8 频段彩色音频波形展示。"
  },
  {
    id: "music",
    keywords: ["音乐", "歌曲", "播放音乐", "听歌", "放歌", "music"],
    exec: { action: "LAUNCH_MUSIC", speech: "好的，正在为您开启音乐播放器，接下来 10 秒内我将监听您的音乐搜索指令...", targetApp: "music", activeListening: true, listeningTimeout: 10 },
    brief: "音乐应用支持语音即时搜歌与流式播放，音频经后端代理转发，并聚合 TheAudioDB 歌手元数据。"
  },
  {
    id: "dashboard",
    keywords: ["控制台", "桌面", "仪表盘", "dashboard"],
    exec: { action: "LAUNCH_DASHBOARD", speech: "好的，正在为您返回桌面控制台！", targetApp: "dashboard", cardIndex: 0 },
    brief: "桌面控制台有三张卡片：系统概览、运行状态里能看到 CPU 和内存占用、还有天气卡片显示当前的气温和空气质量。"
  },
  {
    id: "weather",
    keywords: ["天气", "气温", "温度", "weather"],
    // Speaks: the spoken line carries the reading itself, not just an ack. `live`
    // means the speech is built from the fetched readings, so no static text here.
    exec: { action: "SHOW_WEATHER", live: "weather", targetApp: "dashboard", cardIndex: 2, feedback: "speak" },
    brief: "天气卡片显示实时气温、天气状况和空气质量，数据来自云端气象接口，你可以直接问我今天天气怎么样。"
  },
  {
    id: "telemetry",
    keywords: ["系统", "内存", "cpu", "telemetry"],
    // The readings live on the device, not here — the server can only supply the
    // sentence shape. The client fills the placeholders from its own counters and
    // synthesizes the result, so this line can never quote a stale number.
    exec: {
      action: "SHOW_TELEMETRY",
      speechTemplate: "系统运行稳定，CPU 使用率约 {cpu}%，剩余内存 {freeRam} KB，已运行 {uptime} 秒。",
      targetApp: "dashboard",
      cardIndex: 1,
      feedback: "speak"
    },
    brief: "运行状态卡片实时显示 CPU 占用、剩余内存和运行时长，可以用来确认设备有没有跑满负载。"
  }
];

const CAPABILITY_OVERVIEW = "我目前有五个功能：桌面控制台，可以看天气和系统状态；备忘提醒，能用语音添加和删除日程；科学实验室，有三个可交互的物理模拟；网络电台，能听 BBC 新闻和音乐直播；还有语音助手，也就是我自己。你可以说打开某一个，或者问我某个功能具体能做什么。";

// Markers that mean "the user is asking, not commanding" — they veto execution.
// Deliberately narrow: bare "什么"/"怎么" would swallow data queries like
// "今天天气怎么样", which must still route to SHOW_WEATHER.
const DESCRIBE_MARKERS = [
  "有哪些", "哪些", "哪几", "介绍", "讲讲", "说说", "解释",
  "什么功能", "有什么", "能做什么", "会做什么", "干什么", "干嘛",
  "原理", "区别", "怎么用", "如何使用", "是什么", "为什么",
  "what can you", "what features", "which experiment", "tell me about", "explain", "how does"
];

// Asked about the device as a whole rather than one feature ("你有什么功能").
// Only consulted when no topic matched, so these can stay broad without stealing
// "为什么天是蓝的" and friends away from the LLM.
const OVERVIEW_KEYWORDS = [
  "功能", "能力", "会些什么", "会什么", "能做什么", "能做些什么", "会做什么",
  "能干什么", "干什么", "干嘛", "帮我做", "capabilit", "feature"
];

const CHAT_MODEL = "@cf/meta/llama-3.1-8b-instruct-fast";

const NAV_VERBS = ["打开", "进入", "切换", "显示", "查看", "回到", "返回", "open", "show", "go to"];

// Bare periods of day, used when no digits are present ("提醒我下午开会").
const PERIOD_DEFAULTS = [
  { word: "凌晨", hour: 5 },
  { word: "早上", hour: 8 },
  { word: "上午", hour: 10 },
  { word: "中午", hour: 12 },
  { word: "下午", hour: 15 },
  { word: "傍晚", hour: 18 },
  { word: "晚上", hour: 20 },
  { word: "夜里", hour: 22 }
];

const PM_WORDS = ["下午", "傍晚", "晚上", "夜里"];

// Returns { timeStr: "HH:MM"|null, matchedText: <the literal time substring>|null }.
// matchedText is handed to parseReminderTitle so only the real time expression is
// removed from the title, instead of stripping every digit and 点/分 in the sentence.
function parseReminderTime(text) {
  const m = text.match(/(\d{1,2})\s*[:：点时]\s*(\d{1,2})?\s*分?/);
  if (m) {
    let hour = parseInt(m[1], 10);
    const minute = m[2] ? parseInt(m[2], 10) : 0;
    if (hour <= 12 && PM_WORDS.some(w => text.includes(w))) {
      hour = hour === 12 ? 12 : hour + 12;
    }
    if (hour > 23 || minute > 59) return { timeStr: null, matchedText: null };
    return {
      timeStr: `${String(hour).padStart(2, "0")}:${String(minute).padStart(2, "0")}`,
      matchedText: m[0]
    };
  }

  const period = PERIOD_DEFAULTS.find(p => text.includes(p.word));
  if (period) {
    return { timeStr: `${String(period.hour).padStart(2, "0")}:00`, matchedText: period.word };
  }

  return { timeStr: null, matchedText: null };
}

// Command scaffolding stripped as whole phrases. Sorted longest-first below so a
// longer phrase always wins over its own prefix/suffix ("的提醒" before "提醒"),
// and so verbs that belong to the title ("开会") survive.
const REMINDER_FILLERS = [
  "帮我设置一个", "帮我设定一个", "帮我添加一个", "帮我加一个", "帮我设置", "帮我添加", "帮我记一下", "帮我",
  "给我设置", "给我添加", "给我",
  "提醒我一下", "提醒我", "提醒", "记一下", "记得",
  "设置一个", "设定一个", "添加一个", "新建一个", "创建一个",
  "设置", "设定", "添加", "新建", "创建",
  "一个", "的闹钟", "的备忘", "的提醒", "闹钟", "备忘", "请", "要"
].sort((a, b) => b.length - a.length);

// Deletion phrasing, stripped before the title parser runs so "删掉下午的会议"
// reduces to "会议" instead of keeping the verb as part of the search keyword.
const DELETE_FILLERS = [
  "帮我删掉", "帮我删除", "帮我取消", "把", "那条", "这条", "那个", "这个",
  "删掉", "删除", "取消", "删", "的"
].sort((a, b) => b.length - a.length);

function stripDeleteVerbs(text) {
  let out = text;
  for (const filler of DELETE_FILLERS) {
    out = out.split(filler).join(" ");
  }
  return out;
}

function parseReminderTitle(text, matchedText) {
  let title = matchedText ? text.replace(matchedText, " ") : text;
  for (const filler of REMINDER_FILLERS) {
    title = title.split(filler).join(" ");
  }
  // Drop any leftover period-of-day word that was not the matched time expression.
  for (const p of PERIOD_DEFAULTS) {
    title = title.split(p.word).join(" ");
  }
  return title.replace(/[，,。.！!？?、\s]+/g, " ").trim();
}

async function processIntentAndLLM(env, userPrompt) {
  const promptLower = userPrompt.toLowerCase();
  const hasNavVerb = NAV_VERBS.some(v => promptLower.includes(v));

  // 1. Describe-intent veto. Checked before anything can execute: an LLM never gets
  // to trigger hardware, and a question about a feature must not launch it.
  const isAsking = DESCRIBE_MARKERS.some(m => promptLower.includes(m));
  const matchedTopics = TOPICS.filter(t =>
    t.keywords.some(kw => promptLower.includes(kw.toLowerCase()))
  );

  if (isAsking) {
    // A single topic -> read its blurb. Two or more means a comparison
    // ("傅里叶和双摆有什么区别"), which no single blurb answers, so let the LLM take it.
    if (matchedTopics.length === 1) {
      return {
        action: "DESCRIBE_CAPABILITY",
        speech: matchedTopics[0].brief,
        topic: matchedTopics[0].id,
        feedback: "speak",
        isFunctionCall: false
      };
    }
    if (matchedTopics.length === 0 && OVERVIEW_KEYWORDS.some(k => promptLower.includes(k))) {
      return {
        action: "DESCRIBE_OVERVIEW",
        speech: CAPABILITY_OVERVIEW,
        topic: "overview",
        feedback: "speak",
        isFunctionCall: false
      };
    }
  } else {
    // 2. Hardware UI launchers (keywords are compared lower-cased on both sides).
    // Default feedback is a beep: the screen switching *is* the acknowledgement,
    // so speaking the same thing back is redundant latency.
    for (const topic of matchedTopics) {
      if (topic.requireNav && !hasNavVerb) continue;

      const result = {
        action: topic.exec.action,
        speech: topic.exec.speech,
        speechTemplate: topic.exec.speechTemplate,
        targetApp: topic.exec.targetApp,
        mode: topic.exec.mode,
        cardIndex: topic.exec.cardIndex,
        feedback: topic.exec.feedback || "beep",
        isFunctionCall: true
      };

      // Live topics speak the reading itself, so the fetch has to happen before we
      // answer. A failed fetch degrades to an honest "can't reach it" line rather
      // than a plausible-sounding number nobody measured.
      if (topic.exec.live === "weather") {
        try {
          result.weather = await getWeather(env, extractCity(userPrompt));
          result.speech = describeWeather(result.weather);
        } catch (err) {
          console.error("[Weather] lookup failed:", err && err.stack ? err.stack : err);
          result.action = "WEATHER_UNAVAILABLE";
          result.speech = "抱歉，暂时取不到最新的天气数据，请稍后再试。";
          result.error = String(err && err.message ? err.message : err);
        }
      }

      return result;
    }
  }

  // 2. Smart Local Reminder Management
  if (promptLower.includes("提醒") || promptLower.includes("闹钟") || promptLower.includes("备忘") || promptLower.includes("删掉") || promptLower.includes("取消")) {
    if (promptLower.includes("删") || promptLower.includes("取消")) {
      // Which one to delete is decided against the client's own list, so the server
      // sends a query rather than a verdict. Previously it just said "found it" and
      // the client dropped whatever happened to be last.
      const { timeStr, matchedText } = parseReminderTime(userPrompt);
      const keyword = parseReminderTitle(stripDeleteVerbs(userPrompt), matchedText);
      return {
        action: "DELETE_REMINDER",
        reminderQuery: { time: timeStr, keyword: keyword || null },
        speechTemplate: "已为您删除【{target}】的提醒。",
        noMatchSpeech: "没有找到匹配的提醒，请说清楚时间或事项。",
        targetApp: "reminder",
        feedback: "speak",
        isFunctionCall: true
      };
    }

    const { timeStr, matchedText } = parseReminderTime(userPrompt);
    const titleStr = parseReminderTitle(userPrompt, matchedText);

    if (!timeStr && !titleStr) {
      return {
        action: "REMINDER_NEED_INFO",
        speech: "请问需要设定在什么时间？以及提醒的具体事项是什么？",
        targetApp: "reminder",
        feedback: "speak",
        isFunctionCall: true
      };
    } else if (!timeStr) {
      return {
        action: "REMINDER_NEED_TIME",
        speech: `已记录事项“${titleStr}”，请问需要设定在什么具体时间？`,
        targetApp: "reminder",
        feedback: "speak",
        isFunctionCall: true
      };
    } else if (!titleStr || titleStr.length < 1) {
      return {
        action: "REMINDER_NEED_TITLE",
        speech: `已记录时间“${timeStr}”，请问提醒的具体事项是什么？`,
        targetApp: "reminder",
        feedback: "speak",
        isFunctionCall: true
      };
    }

    return {
      action: "ADD_REMINDER_SUCCESS",
      speech: `好的，已成功在本地为您添加【${timeStr} ${titleStr}】的提醒！`,
      targetApp: "reminder",
      reminderItem: { time: timeStr, title: titleStr.toUpperCase() },
      feedback: "speak",
      isFunctionCall: true
    };
  }

  // 3. General Chat & Creative Generation
  if (!env.AI) {
    console.error("[AI] Workers AI binding is missing — check the [ai] block in wrangler.toml and redeploy.");
    return {
      action: "AI_UNAVAILABLE",
      speech: "抱歉，小智的云端大脑还没有接上（Workers AI 绑定缺失），暂时无法回答这个问题。",
      feedback: "speak",
      isFunctionCall: false
    };
  }

  try {
    // llama-3-8b-instruct was deprecated 2026-05-30. The -fast variants were
    // explicitly exempted from that round, so this one is the stable choice.
    const response = await env.AI.run(CHAT_MODEL, {
      messages: [
        { role: "system", content: "你是赛博桌宠 AI 助手小智，充满智慧与文采。如果用户请求创作诗歌或日常问答，请生动文雅地回答，字数控制在 80 字以内。" },
        { role: "user", content: userPrompt }
      ]
    });
    const aiResponseText = response.response || response.text;
    if (!aiResponseText) {
      throw new Error(`empty completion, raw keys: ${Object.keys(response).join(",")}`);
    }
    return {
      action: "GENERAL_CHAT",
      speech: aiResponseText,
      feedback: "speak",
      isFunctionCall: false
    };
  } catch (err) {
    // Never mask this with canned text: an identical reply for every prompt is the
    // symptom that hid a broken AI binding for a long time.
    console.error("[AI] env.AI.run failed:", err && err.stack ? err.stack : err);
    return {
      action: "AI_ERROR",
      speech: "抱歉，小智的云端大脑暂时开小差了，请稍后再试。",
      error: String(err && err.message ? err.message : err),
      feedback: "speak",
      isFunctionCall: false
    };
  }
}

// --- WebSocket Streaming Session Handler ---
function handleWebSocketSession(ws, env) {
  ws.send(JSON.stringify({ type: "system", message: "Connected to Cloudflare Workers AI Engine" }));

  ws.addEventListener("message", async (event) => {
    try {
      const data = JSON.parse(event.data);

      if (data.type === "ping") {
        ws.send(JSON.stringify({ type: "pong", timestamp: Date.now() }));
        return;
      }

      if (data.type === "chat" || data.type === "voice_prompt") {
        ws.send(JSON.stringify({ type: "status", state: "THINKING", prompt: data.text }));
        
        const result = await processIntentAndLLM(env, data.text || "你好");
        const audioUrl = buildAudioUrl(result);

        ws.send(JSON.stringify({
          type: "ai_response",
          state: audioUrl ? "SPEAKING" : "IDLE",
          text: result.speech,
          speechTemplate: result.speechTemplate,
          noMatchSpeech: result.noMatchSpeech,
          audioUrl: audioUrl,
          feedback: result.feedback,
          topic: result.topic,
          action: result.action,
          targetApp: result.targetApp,
          mode: result.mode,
          cardIndex: result.cardIndex,
          weather: result.weather,
          reminderItem: result.reminderItem,
          reminderQuery: result.reminderQuery,
          error: result.error,
          isFunctionCall: result.isFunctionCall
        }));
      }
    } catch (err) {
      ws.send(JSON.stringify({ type: "error", message: err.message }));
    }
  });
}

// Measured against the live worker: Edge-TTS returns audio up to ~200 chars and
// yields nothing past ~300 (which then also blows the Google fallback's own ~200
// char ceiling, so the request 500s). Cap at the last length known to synthesize.
const TTS_MAX_CHARS = 200;

// Null for beep-only results. Returning no URL is what keeps a launch command off
// the TTS path entirely — no synthesis, no MP3 fetch, nothing between the word and
// the screen changing.
// Also null when a speechTemplate is present: the final sentence depends on values
// only the client holds, so the client fills it in and calls /api/tts itself.
function buildAudioUrl(result) {
  if (result.speechTemplate) return null;
  if (result.feedback !== "speak" || !result.speech) return null;
  return `/api/tts?text=${encodeURIComponent(result.speech)}`;
}

// Static blurbs are silently truncated by the /api/tts cap if they run long, which
// would be invisible in testing. Surface it in `wrangler tail` instead.
for (const topic of TOPICS) {
  if (topic.brief.length > TTS_MAX_CHARS) {
    console.error(`[TTS] brief for "${topic.id}" is ${topic.brief.length} chars, over the ${TTS_MAX_CHARS} cap`);
  }
}
if (CAPABILITY_OVERVIEW.length > TTS_MAX_CHARS) {
  console.error(`[TTS] capability overview is ${CAPABILITY_OVERVIEW.length} chars, over the ${TTS_MAX_CHARS} cap`);
}

// --- Live Weather (Open-Meteo: keyless, no account, CC-BY) ---

// WMO weather codes collapsed onto the four conditions the renderers know about
// (see core/weather_data.h) — the LCD has one icon per condition, not 30.
function mapWeatherCode(code) {
  if (code <= 1) return "SUNNY";
  if (code <= 48) return "CLOUDY";                       // 2,3 cloud cover; 45,48 fog
  if (code >= 71 && code <= 77) return "SNOW";
  if (code === 85 || code === 86) return "SNOW";
  return "RAIN";                                          // drizzle, rain, showers, thunder
}

// PM2.5 (µg/m³) bands, matching the labels the dashboard card prints.
const AQI_BANDS = [
  { max: 12,  label: "EXCELLENT", zh: "优"    },
  { max: 35,  label: "GOOD",      zh: "良"    },
  { max: 55,  label: "MODERATE",  zh: "中等"  },
  { max: 150, label: "POOR",      zh: "较差"  },
  { max: Infinity, label: "HAZARDOUS", zh: "极差" }
];

const CONDITION_ZH = { SUNNY: "晴朗", CLOUDY: "多云", RAIN: "有雨", SNOW: "有雪" };

const WEATHER_TTL_MS = 10 * 60 * 1000; // readings update hourly upstream; 10 min is plenty
const weatherCache = new Map();

async function fetchJson(url) {
  const resp = await fetch(url, { signal: AbortSignal.timeout(6000) });
  if (!resp.ok) throw new Error(`${new URL(url).hostname} returned ${resp.status}`);
  return resp.json();
}

// Pulls a place name out of "查询墨尔本明天的天气". Returns null when the prompt
// names no city, which means "use DEFAULT_CITY" rather than "fail".
const CITY_PREFIX_NOISE = ["查询", "查一下", "查查", "看看", "看一下", "告诉我", "现在", "今天", "明天", "的", "请问", "帮我"];

function extractCity(prompt) {
  const m = prompt.match(/([一-龥A-Za-z\s]{2,20}?)(?:的)?(?:今天|明天|现在)?(?:的)?(?:天气|气温|温度|weather)/i);
  if (!m) return null;
  let city = m[1];
  for (const noise of CITY_PREFIX_NOISE) {
    city = city.split(noise).join("");
  }
  city = city.trim();
  return city.length >= 2 && city.length <= 20 ? city : null;
}

// Name of an already-resolved place in another language. Optional by design: a
// miss costs the nicer name, not the reading.
async function localizedName(id, lang) {
  try {
    const j = await fetchJson(`https://geocoding-api.open-meteo.com/v1/get?id=${id}&language=${lang}`);
    return j.name || null;
  } catch (err) {
    console.warn(`[Weather] ${lang} name lookup failed for id ${id}:`, err.message);
    return null;
  }
}

// The LCD font has no glyphs past ASCII, so "Zürich" must reach it as "ZURICH"
// rather than as a box. NFD splits the accent off the base letter first.
function toAscii(name) {
  return (name || "").normalize("NFD").replace(/[^\x20-\x7E]/g, "").replace(/\s+/g, " ").trim().toUpperCase();
}

async function getWeather(env, city) {
  const query = (city || env.DEFAULT_CITY || "Adelaide").trim();

  const cached = weatherCache.get(query);
  if (cached && Date.now() - cached.at < WEATHER_TTL_MS) return cached.data;

  // Two names are needed for two different sinks: `city` is drawn by the ESP32
  // bitmap font (ASCII only), `cityLabel` is spoken by TTS inside a Chinese
  // sentence, where "墨尔本" beats "Melbourne". The search index is per-language —
  // "墨尔本" does not resolve against language=en — so the query decides which
  // lookup runs first, and the id resolves the other name.
  const search = async (lang) => {
    const j = await fetchJson(
      `https://geocoding-api.open-meteo.com/v1/search?name=${encodeURIComponent(query)}&count=1&language=${lang}&format=json`
    );
    return j.results && j.results[0];
  };

  const zhQuery = /[一-龥]/.test(query);
  let place = await search(zhQuery ? "zh" : "en");
  if (!place) place = await search(zhQuery ? "en" : "zh");
  if (!place) throw new Error(`unknown city: ${query}`);

  const otherName = await localizedName(place.id, zhQuery ? "en" : "zh");
  const enName = zhQuery ? (otherName || place.name) : place.name;
  const zhName = zhQuery ? place.name : otherName;

  const { latitude, longitude } = place;
  // Air quality is a separate host and is the flakier of the two — a miss costs the
  // PM2.5 line, not the whole card, so it settles independently.
  const [forecast, air] = await Promise.all([
    fetchJson(`https://api.open-meteo.com/v1/forecast?latitude=${latitude}&longitude=${longitude}&current=temperature_2m,relative_humidity_2m,weather_code`),
    fetchJson(`https://air-quality-api.open-meteo.com/v1/air-quality?latitude=${latitude}&longitude=${longitude}&current=pm2_5`).catch(() => null)
  ]);

  const cur = forecast.current;
  if (!cur) throw new Error("forecast response carried no `current` block");

  const pm25 = air && air.current && air.current.pm2_5 != null ? Math.round(air.current.pm2_5) : null;
  const band = pm25 == null ? null : AQI_BANDS.find(b => pm25 <= b.max);

  const data = {
    // Stripped to ASCII: this string is drawn by the ESP32 bitmap font, which has
    // no glyphs beyond it, and a stray accent would render as garbage.
    city: toAscii(enName) || toAscii(query) || "UNKNOWN",
    cityLabel: zhName || enName || query,
    condition: mapWeatherCode(cur.weather_code),
    tempC: Math.round(cur.temperature_2m),
    humidity: Math.round(cur.relative_humidity_2m),
    pm25,
    airQuality: band ? band.label : null,
    airQualityZh: band ? band.zh : null,
    observedAt: cur.time,
    fetchedAt: new Date().toISOString()
  };

  weatherCache.set(query, { at: Date.now(), data });
  return data;
}

function describeWeather(w) {
  const air = w.airQualityZh ? `，空气质量${w.airQualityZh}` : "";
  return `当前${w.cityLabel}天气${CONDITION_ZH[w.condition]}，气温 ${w.tempC}°C，湿度 ${w.humidity}%${air}。`;
}

// --- Server-Side Edge-TTS Audio Generation ---
async function synthesizeTTS(text, voice = "zh-CN-XiaoxiaoNeural") {
  const cleanText = text.replace(/<[^>]+>/g, "").trim();
  if (!cleanText) return new Uint8Array(0).buffer;

  // 1. Primary: Edge TTS WebSocket
  try {
    const edgeAudio = await fetchEdgeTTS(cleanText, voice);
    if (edgeAudio && edgeAudio.byteLength > 100) {
      return edgeAudio;
    }
  } catch (err) {
    console.warn("[TTS] Edge-TTS failed, attempting fallback:", err.message);
  }

  // 2. Fallback: Online MP3 TTS API
  try {
    const fallbackUrl = `https://translate.google.com/translate_tts?ie=UTF-8&tl=zh-CN&client=tw-ob&q=${encodeURIComponent(cleanText)}`;
    const resp = await fetch(fallbackUrl, {
      headers: {
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"
      }
    });
    if (resp.ok) {
      return await resp.arrayBuffer();
    }
  } catch (err) {
    console.error("[TTS] Fallback TTS failed:", err.message);
  }

  throw new Error("TTS Audio Generation failed on server");
}

async function fetchEdgeTTS(text, voice) {
  const requestId = crypto.randomUUID().replace(/-/g, "");
  const timestamp = new Date().toISOString();
  
  const wsUrl = "wss://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1?TrustedClientToken=6A5AA1D4EA634079B92087971F988F15";
  
  const resp = await fetch(wsUrl, {
    headers: {
      "Upgrade": "websocket",
      "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Safari/537.36 Edg/130.0.0.0",
      "Origin": "chrome-extension://jdiccldimpdaibocdkbfnbicngiofkic"
    }
  });

  const ws = resp.webSocket;
  if (!ws) {
    throw new Error("Failed to open WebSocket to Edge TTS");
  }

  ws.accept();

  return new Promise((resolve, reject) => {
    const audioChunks = [];
    const timeout = setTimeout(() => {
      try { ws.close(); } catch (e) {}
      if (audioChunks.length > 0) {
        resolve(combineAudioChunks(audioChunks));
      } else {
        reject(new Error("Edge TTS timeout"));
      }
    }, 8000);

    ws.addEventListener("message", (event) => {
      if (typeof event.data === "string") {
        if (event.data.includes("Path:turn.end")) {
          clearTimeout(timeout);
          try { ws.close(); } catch (e) {}
          resolve(combineAudioChunks(audioChunks));
        }
      } else if (event.data instanceof ArrayBuffer) {
        const view = new DataView(event.data);
        if (event.data.byteLength > 2) {
          const headerLen = view.getUint16(0);
          if (event.data.byteLength >= 2 + headerLen) {
            const headerText = new TextDecoder().decode(event.data.slice(2, 2 + headerLen));
            if (headerText.includes("Path:audio")) {
              const audioPayload = event.data.slice(2 + headerLen);
              audioChunks.push(audioPayload);
            }
          }
        }
      }
    });

    ws.addEventListener("error", (err) => {
      clearTimeout(timeout);
      try { ws.close(); } catch (e) {}
      if (audioChunks.length > 0) {
        resolve(combineAudioChunks(audioChunks));
      } else {
        reject(err);
      }
    });

    const configMsg = `X-Timestamp:${timestamp}\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n{"context":{"synthesis":{"audio":{"metadataversion":"2020-02-25","dataformat":"audio-24khz-48kbitrate-mono-mp3"}}}}`;
    ws.send(configMsg);

    const ssmlMsg = `X-RequestId:${requestId}\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:${timestamp}\r\nPath:ssml\r\n\r\n<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='zh-CN'><voice name='${voice}'><prosody pitch='+0Hz' rate='+0%' volume='+0%'>${text}</prosody></voice></speak>`;
    ws.send(ssmlMsg);
  });
}

function combineAudioChunks(chunks) {
  const totalLen = chunks.reduce((acc, chunk) => acc + chunk.byteLength, 0);
  const combined = new Uint8Array(totalLen);
  let offset = 0;
  for (const chunk of chunks) {
    combined.set(new Uint8Array(chunk), offset);
    offset += chunk.byteLength;
  }
  return combined.buffer;
}

function uint8ArrayToBase64(bytes) {
  let binary = "";
  const len = bytes.byteLength;
  for (let i = 0; i < len; i++) {
    binary += String.fromCharCode(bytes[i]);
  }
  return btoa(binary);
}

function pcmToWav(pcmBytes, sampleRate = 16000, numChannels = 1, bitsPerSample = 16) {
  const dataLen = pcmBytes.byteLength;
  const buffer = new ArrayBuffer(44 + dataLen);
  const view = new DataView(buffer);

  const writeString = (offset, string) => {
    for (let i = 0; i < string.length; i++) {
      view.setUint8(offset + i, string.charCodeAt(i));
    }
  };

  writeString(0, "RIFF");
  view.setUint32(4, 36 + dataLen, true);
  writeString(8, "WAVE");
  writeString(12, "fmt ");
  view.setUint32(16, 16, true); // Subchunk1Size (16 for PCM)
  view.setUint16(20, 1, true);  // AudioFormat (1 for PCM)
  view.setUint16(22, numChannels, true);
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, sampleRate * numChannels * (bitsPerSample / 8), true);
  view.setUint16(32, numChannels * (bitsPerSample / 8), true);
  view.setUint16(34, bitsPerSample, true);
  writeString(36, "data");
  view.setUint32(40, dataLen, true);

  new Uint8Array(buffer, 44).set(pcmBytes);
  return buffer;
}

// Named exports for host-side tests (scripts/test-router.mjs, test-radio-resolve.mjs).
//
// The Workers runtime validates every top-level export as an entrypoint and rejects
// non-function values with "Incorrect type for map entry '<name>'", which stops
// `wrangler dev` from booting at all. Functions are fine, so the data fixtures are
// handed out through an accessor rather than exported directly.
export function testFixtures() {
  return { TOPICS, CAPABILITY_OVERVIEW, TTS_MAX_CHARS, RADIO_CATALOG, RADIO_STATIONS };
}

export {
  processIntentAndLLM, buildAudioUrl,
  getWeather, describeWeather, extractCity, mapWeatherCode,
  resolveRadioPreset, resolveRadioOrigin, fetchLatestEpisode, followRedirects
};
