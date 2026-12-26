# Radio catalog

The Worker serves a curated list of radio stations per UI category, so stations
can be added or removed by deploying the Worker instead of reflashing devices.
Firmware keeps its six ROM presets as an offline fallback.

Single source of truth: `RADIO_STATIONS` in `src/radio_catalog.js`. The resolve,
stream and catalog routes all read it.

## Endpoints

| Route | Purpose |
|---|---|
| `GET /api/radio/catalog?cat=news\|podcast\|music` | Curated list for one category (new) |
| `GET /api/radio/resolve?id=<id>[&transport=http]` | Unchanged: playable URL for one station |
| `GET /api/radio/stream?id=<id>` | Unchanged: TLS-terminating byte pipe for HTTPS origins |

### Catalog response

```json
{"v":1,"rev":"r1-b4735d35","category":2,"items":[
  {"id":"radio_paradise","n":"Radio Paradise","c":"MP3","b":128}
]}
```

| Field | Rule |
|---|---|
| `v` | Schema version, 1 |
| `rev` | `r1-` + FNV-1a of this category's content. Changes whenever an item changes; editing one category leaves the others' rev alone. At most 32 ASCII bytes |
| `category` | 0 = news, 1 = podcast, 2 = music |
| `items` | At most 20, in table order; the rest are cut |
| `id` | `[a-z0-9_]`, 1–39 bytes. Must not contain `aac mp4 m4a ogg opus flac wav`: the firmware reads those in a URL as "not MP3" |
| `n` | 1–32 printable ASCII bytes, trimmed |
| `c` | Only `MP3` is offered |
| `b` | Reference bitrate in kbps; 0 = unknown or varies per episode |

A row that breaks a rule is left out of the catalog rather than truncated. The
offline tests fail if any listed row is left out, so this shows up before a
deploy. The body is at most 4096 B.

Headers: `Cache-Control: public, max-age=300` and `ETag: "<rev>"`. A matching
`If-None-Match` (strong, `W/` or `*`) gets `304` with no body. An unknown or
missing `cat` gets `400 {"success":false,"error":...}`; other methods get `405`.
The catalog makes no upstream requests and returns no stream URLs.

## Adding a station

1. Find a public MP3 stream that needs no login. Prefer MPEG-1 Layer III at
   44.1/48 kHz, 128 kbps: the format of the presets proven on hardware. Prefer
   `http://`, which the device streams directly. An `https://` station is relayed
   through `/api/radio/stream` for as long as it plays.
2. Check its identity (`icy-name` header). The name or path is not proof: a
   `mellow-128` stream turned out to be AAC, and one `*_128.mp3` URL turned out
   to be another station.
3. Add a row to `RADIO_STATIONS`, then run:
   ```bash
   node scripts/test-radio-resolve.mjs                 # offline contract tests
   node scripts/test-radio-live.mjs --id <id> --seconds 60
   ```
   The live check resolves the station, opens the play URL as the firmware does
   (one GET, no redirect, 200, no refused Content-Type), then decodes it with
   ffmpeg and requires non-silent MP3. It checks the server side only; on-device
   playback still has to be confirmed on the board.
4. Deploy. Devices pick the change up within 5 minutes, the next time they
   open Radio.

## Retiring a station

Set `catalog: false` on the row and do not delete it. It leaves the catalog, but
`resolve`/`stream` keep working for devices that still have the id cached or
playing, and for older firmware whose ROM lists it. Delete the row only once no
deployed firmware has it in ROM. The six ROM ids (`bbc_world_live`,
`bbc_global_podcast`, `npr_news_now`, `nhk_world_news`, `radio_paradise`,
`fip_france`) must never be deleted.

## Upstream URL policy

`resolve` walks redirects by hand: at most 5 hops, and 8 s to get headers on
each. It refuses a hop or a final URL that is not http(s), carries credentials,
uses a port other than 80/443/8000/8080/8443, or names an IP literal,
`localhost`, `*.local`, `*.internal` or `*.home.arpa`. This checks the URL text
only and cannot see where a public hostname resolves. What keeps this from being
an open proxy is that every starting URL comes from the station table, never
from the request. The stream proxy fetches the URL that resolve has already
checked.

## Station verification — 2026-12-26

Server side only: resolved through a local `wrangler dev`, opened the way the
firmware does, and decoded with ffmpeg for 60 s, then again for 30 s. After the
deploy, every station was decoded again through the production Worker for 20 s.
**Local checks run from your own IP, while the deployed probe runs from
Cloudflare's.** So after adding a station, also run
`scripts/test-radio-live.mjs --api <production URL>` a few times. "Proxy"
means the audio went through `/api/radio/stream`. **None of the new stations has
been played on the board yet.**

### Listed (13)

| id | Cat | Path | Decoded | Notes |
|---|---|---|---|---|
| bbc_world_live | news | direct | MP3 24 kHz stereo 56 kbps | ROM preset. Known on-device decode failure is unresolved; 24 kHz is not a rate proven on the board |
| mpr_news | news | proxy (https) | MP3 44.1 kHz 128 | icy-name "MPR News" |
| wbez_chicago | news | proxy (https) | MP3 44.1 kHz 128 | |
| franceinfo | news | direct | MP3 48 kHz 128 | French; same Radio France servers as FIP |
| bbc_global_podcast | podcast | proxy | MP3 44.1 kHz mono 64 | ROM preset. Known on-device "0 PCM" failure is unresolved; see below |
| npr_news_now | podcast | proxy | MP3 44.1 kHz 128 | ROM preset |
| nhk_world_news | podcast | proxy | MP3 44.1 kHz 64 | ROM preset |
| radio_paradise | music | direct | MP3 44.1 kHz 128 | ROM preset, proven on the board |
| fip_france | music | direct | MP3 48 kHz 128 | ROM preset, proven on the board |
| fip_jazz | music | direct | MP3 48 kHz 128 | |
| france_musique | music | direct | MP3 48 kHz 128 | |
| venice_classic | music | proxy (https) | MP3 44.1 kHz 128 | icy-name "VCR Auditorium \| Venice Classic Radio Italia" |
| wfmu_freeform | music | direct | MP3 44.1 kHz 128 | icy-name "WFMU Freeform Radio" |

The newest BBC Global News episode starts with a 70,719-byte ID3 tag that
carries cover art. The NPR and NHK episodes have 34 and 44 bytes. This may
explain the on-device failure, but no one has checked it on the board yet.

### Retired (resolvable, not in the catalog)

| id | Why |
|---|---|
| soma_groove_salad, soma_defcon | They play, and passed every local check. But once deployed, SomaFM answered the Worker's resolve probe with 403 in 5 of 22 tries, and once it timed out; other stations were 12/12. The probe runs from Cloudflare's shared egress IPs, so local tests cannot show this. SomaFM also rate-limited the test machine after repeated connections. |

### Tested, not listed

| Candidate | Result |
|---|---|
| Radio Paradise `mellow-128` | **AAC**, despite the name |
| `ais-sa3.cdnstream1.com/2632_128.mp3` (thought to be OPB) | Plays, but icy-name is WFME: wrong station |
| WUNC `wunc-128-mp3` | Plays, but icy-br says 56 against a 128 label |
| Deutschlandfunk | Redirects to a tokenised one-off URL |
| CBC Radio One | HLS/AAC |
| ABC Australia (NewsRadio, Adelaide, RN, Jazz, Classic, triple j) `live-radio01.mediahubaustralia.com` | DNS does not resolve |
| Jazz24, KCRW, Bloomberg 991, WAMU | No connection |
| KEXP, Nightride FM | MP3 at 320 kbps over https: held back for proxy load |
| NPR program stream, WNYC | MP3 at 32 kHz 96 kbps: not a rate proven on the board |
| RNZ National, WBUR, KQED | MP3 at 22–24 kHz, 32–64 kbps; WBUR also redirects |
| KUOW | Redirects to a numbered streamtheworld node; 96 kbps |
| SomaFM Secret Agent | Passed locally; left out for the same reason as the other SomaFM channels |

## Deploying and rolling back

Production is the Worker `esp32-cyber-backend` (`wrangler.toml`). The plan is
to upload a version without moving traffic, test it, then promote it:

```bash
cd server
wrangler deployments list                   # record the live version id = rollback target
wrangler versions upload --tag radio-catalog-20261226   # no traffic moves
# test the version's preview URL: catalog x3, resolve for the 6 ROM ids, one proxied stream
wrangler versions deploy <new-version-id>@100%
# rollback:
wrangler rollback <previous-version-id>
```

A rollback is safe for devices. Firmware without catalog support never calls it.
Firmware with catalog support falls back to its ROM list on a 404.
