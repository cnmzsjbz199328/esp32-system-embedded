// Host-side routing tests for the Worker intent router.
// Run: node scripts/test-router.mjs
//
// Covers the execute / describe / chat three-way split without touching the
// network — env.AI is stubbed, so anything falling through to the LLM surfaces
// as AI_UNAVAILABLE, which is exactly the signal we want for a routing test.

import {
  processIntentAndLLM, buildAudioUrl, testFixtures,
  getWeather, describeWeather, extractCity, mapWeatherCode
} from "../server/src/index.js";

// Data fixtures come through an accessor; see the export block in index.js.
const { TOPICS, CAPABILITY_OVERVIEW, TTS_MAX_CHARS } = testFixtures();

const NO_AI = { DEFAULT_CITY: "Adelaide" };

// Open-Meteo stubbed by hostname: the routing tests stay offline, and the canned
// payloads pin the code->condition and PM2.5->label mappings at the same time.
globalThis.fetch = async (url) => {
  const u = new URL(url);
  const zh = u.searchParams.get("language") === "zh";
  const name = zh ? "阿德莱德" : "Adelaide";

  let json;
  if (u.hostname.startsWith("geocoding-api")) {
    json = u.pathname.endsWith("/get")
      ? { id: 2078025, name }                                                  // name-by-id
      : { results: [{ id: 2078025, name, latitude: -34.93, longitude: 138.6 }] }; // search
  } else if (u.hostname.startsWith("air-quality-api")) {
    json = { current: { pm2_5: 7.4 } };
  } else {
    json = { current: { temperature_2m: 19.4, relative_humidity_2m: 58, weather_code: 3, time: "2026-08-02T09:00" } };
  }
  return { ok: true, status: 200, json: async () => json };
};

const CASES = [
  // --- execute: beeps, no speech synthesis ---
  ["打开太阳系",              "LAUNCH_SOLAR_SYSTEM",    "beep"],
  ["太阳系",                  "LAUNCH_SOLAR_SYSTEM",    "beep"],
  ["帮我把双摆打开",          "LAUNCH_CHAOS_PENDULUM",  "beep"],
  ["进入科学实验室",          "LAUNCH_SCIENCE_LAB",     "beep"],
  ["回到桌面",                "LAUNCH_DASHBOARD",       "beep"],
  ["打开备忘",                "LAUNCH_REMINDER",        "beep"],

  // --- execute but speaks: the line carries a reading the ack wouldn't ---
  ["今天天气怎么样",          "SHOW_WEATHER",           "speak"],
  ["现在气温多少",            "SHOW_WEATHER",           "speak"],

  // --- speaks, but the sentence is finished client-side, so no server audio URL ---
  ["看一下内存占用",          "SHOW_TELEMETRY",         "speak-client"],

  // --- describe: the regressions this change exists to fix ---
  ["介绍一下双摆混沌的原理",  "DESCRIBE_CAPABILITY",    "speak"],
  ["科学实验室有哪些实验",    "DESCRIBE_CAPABILITY",    "speak"],
  ["傅里叶实验是什么",        "DESCRIBE_CAPABILITY",    "speak"],
  ["备忘功能怎么用",          "DESCRIBE_CAPABILITY",    "speak"],
  ["你有什么功能",            "DESCRIBE_OVERVIEW",      "speak"],
  ["你能做什么",              "DESCRIBE_OVERVIEW",      "speak"],

  // --- reminder flow must survive the veto ---
  ["提醒我下午3点开会",       "ADD_REMINDER_SUCCESS",   "speak"],
  ["提醒我开会",              "REMINDER_NEED_TIME",     "speak"],
  ["删掉那条提醒",            "DELETE_REMINDER",        "speak-client"],
  ["删掉14:30的会议",         "DELETE_REMINDER",        "speak-client"],

  // --- cross-topic comparison and unrelated chat both fall to the LLM ---
  ["傅里叶和双摆有什么区别",  "AI_UNAVAILABLE",         "speak"],
  ["写一首关于秋天的诗",      "AI_UNAVAILABLE",         "speak"]
];

let pass = 0, fail = 0;

for (const [prompt, wantAction, wantFeedback] of CASES) {
  const r = await processIntentAndLLM(NO_AI, prompt);
  const audioUrl = buildAudioUrl(r);
  const okAction = r.action === wantAction;
  // "speak-client" is still feedback:"speak" on the wire — it differs only in that
  // the final sentence (and therefore the audio) is assembled by the client.
  const okFeedback = r.feedback === (wantFeedback === "speak-client" ? "speak" : wantFeedback);
  // A beep must produce no TTS URL; a plain speak must produce one; a client-side
  // speak must produce none *and* must hand over a template to fill.
  const okAudio =
    wantFeedback === "beep" ? audioUrl === null :
    wantFeedback === "speak-client" ? audioUrl === null && typeof r.speechTemplate === "string" :
    typeof audioUrl === "string";

  if (okAction && okFeedback && okAudio) {
    pass++;
    console.log(`  PASS  ${prompt.padEnd(24)} -> ${r.action} / ${r.feedback}`);
  } else {
    fail++;
    console.log(`  FAIL  ${prompt.padEnd(24)} -> ${r.action} / ${r.feedback} / audioUrl=${audioUrl === null ? "null" : "set"}`);
    console.log(`        expected ${wantAction} / ${wantFeedback}`);
  }
}

// --- Live weather: mapping and sentence assembly, against the stubbed upstream ---
const weatherChecks = [
  ["condition mapping", mapWeatherCode(3) === "CLOUDY" && mapWeatherCode(0) === "SUNNY" && mapWeatherCode(71) === "SNOW" && mapWeatherCode(61) === "RAIN"],
  ["city extraction",   extractCity("查询墨尔本今天的天气") === "墨尔本" && extractCity("今天天气怎么样") === null]
];
const live = await getWeather(NO_AI, null);
weatherChecks.push(
  ["readings from upstream", live.tempC === 19 && live.humidity === 58 && live.condition === "CLOUDY"],
  ["ascii card name, zh spoken name", live.city === "ADELAIDE" && live.cityLabel === "阿德莱德"],
  ["pm2.5 band",             live.pm25 === 7 && live.airQuality === "EXCELLENT"],
  ["speech quotes readings", describeWeather(live).includes("19°C") && describeWeather(live).includes("阿德莱德")]
);
for (const [label, ok] of weatherChecks) {
  if (ok) { pass++; console.log(`  PASS  ${label}`); }
  else    { fail++; console.log(`  FAIL  ${label}`); }
}

// A reminder deletion must carry a query the client can resolve, not a bare "found it".
const del = await processIntentAndLLM(NO_AI, "删掉14:30的会议");
if (del.reminderQuery && del.reminderQuery.time === "14:30" && del.reminderQuery.keyword.includes("会议")) {
  pass++; console.log("  PASS  delete carries a resolvable query");
} else {
  fail++; console.log(`  FAIL  delete query -> ${JSON.stringify(del.reminderQuery)}`);
}

// Every spoken blurb must fit under the measured TTS ceiling, or it gets silently
// truncated mid-sentence in production.
for (const t of TOPICS) {
  if (t.brief.length > TTS_MAX_CHARS) {
    fail++;
    console.log(`  FAIL  brief "${t.id}" is ${t.brief.length} chars > ${TTS_MAX_CHARS}`);
  }
}
if (CAPABILITY_OVERVIEW.length > TTS_MAX_CHARS) {
  fail++;
  console.log(`  FAIL  overview is ${CAPABILITY_OVERVIEW.length} chars > ${TTS_MAX_CHARS}`);
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail === 0 ? 0 : 1);
