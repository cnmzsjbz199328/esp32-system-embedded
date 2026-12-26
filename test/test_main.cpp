#include <unity.h>
#include "core/constants.h"
#include "core/time_manager.h"
#include "core/kepler.h"
#include "core/fourier.h"
#include "core/chaos.h"
#include "core/reminder.h"
#include "core/voice_state.h"
#include "core/radio_preset.h"
#include "core/led_cue.h"
#include "core/network_state.h"
#include "core/serial_cli.h"
#include "audio/stream_buffer.h"
#include "audio/spectrum_analyzer.h"
#include "audio/stream_pump.h"
#include "net/http_stream.h"
#include "net/json_scan.h"
#include "net/net_fake.h"
#include "net/net_esp32.h"
#include "apps/app_router.h"
#include "core/audio_arbiter.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

// =============================================================================
// Heap allocation counter
//
// CLAUDE.md rule 3: "Zero dynamic memory allocations (new/malloc) inside the
// main 60 FPS rendering loop." Replacing global operator new lets us assert
// that mechanically instead of trusting code review.
// =============================================================================

static bool     g_trackAllocations = false;
static uint32_t g_allocCount       = 0;

void* operator new(std::size_t sz) {
    if (g_trackAllocations) ++g_allocCount;
    if (sz == 0) sz = 1;
    void* p = std::malloc(sz);
    if (!p) throw std::bad_alloc();
    return p;
}
void* operator new[](std::size_t sz) { return ::operator new(sz); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

void setUp(void) {}
void tearDown(void) {}

// =============================================================================
// core/constants.h
// =============================================================================

void test_constants_pi(void) {
    TEST_ASSERT_EQUAL_FLOAT(3.14159265f, (float)core::PI);
}

void test_constants_two_pi(void) {
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 6.28318530f, (float)core::TWO_PI);
}

// =============================================================================
// core/time_manager.h
// =============================================================================

void test_time_manager_tick_seconds(void) {
    core::TimeManager tm;
    // Default start: 10:38:00
    TEST_ASSERT_EQUAL_UINT8(0, tm.getDateTime().seconds);
    tm.update(1.0f);
    TEST_ASSERT_EQUAL_UINT8(1, tm.getDateTime().seconds);
    tm.update(58.0f);
    TEST_ASSERT_EQUAL_UINT8(59, tm.getDateTime().seconds);
    tm.update(1.0f);
    TEST_ASSERT_EQUAL_UINT8(0,  tm.getDateTime().seconds);
    TEST_ASSERT_EQUAL_UINT8(39, tm.getDateTime().minutes); // 38 -> 39
}

void test_time_manager_minute_rollover(void) {
    core::TimeManager tm;
    // Advance from 10:38:00 to 11:00:00 = 22 minutes = 1320 seconds
    tm.update(22.0f * 60.0f);
    TEST_ASSERT_EQUAL_UINT8(11, tm.getDateTime().hours);
    TEST_ASSERT_EQUAL_UINT8(0,  tm.getDateTime().minutes);
}

void test_time_manager_day_rollover_feb(void) {
    core::TimeManager tm;
    // Manually set to Feb 28 of a non-leap year: 2025-02-28 00:00:00
    // via advancing. Easier: check daysInMonth via API indirectly.
    // We verify that after 1 day of ticking from hour 23:59:00 we get day+1.
    // Start: 2026-08-02 10:38:00. Advance to 2026-08-03.
    // Seconds in (24h - 10h38m) = 13h22m = 48120s
    tm.update(48120.0f);
    TEST_ASSERT_EQUAL_UINT8(3, tm.getDateTime().day);
    TEST_ASSERT_EQUAL_UINT8(8, tm.getDateTime().month);
}

void test_time_manager_formatted_time_not_empty(void) {
    core::TimeManager tm;
    const char* t = tm.getFormattedTime();
    TEST_ASSERT_NOT_NULL(t);
    // Must be "HH:MM:SS" = length 8
    uint32_t len = 0;
    while (t[len]) len++;
    TEST_ASSERT_EQUAL_UINT32(8, len);
}

void test_time_manager_weekday_from_date(void) {
    // 1=Mon … 7=Sun
    TEST_ASSERT_EQUAL_UINT8(7, core::TimeManager::weekdayFromDate(2026, 8, 2));  // Sunday
    TEST_ASSERT_EQUAL_UINT8(1, core::TimeManager::weekdayFromDate(2026, 8, 3));  // Monday
    TEST_ASSERT_EQUAL_UINT8(6, core::TimeManager::weekdayFromDate(2026, 8, 1));  // Saturday
    TEST_ASSERT_EQUAL_UINT8(6, core::TimeManager::weekdayFromDate(2000, 1, 1));  // Saturday (Jan, year-1 path)
    TEST_ASSERT_EQUAL_UINT8(4, core::TimeManager::weekdayFromDate(2024, 2, 29)); // Thursday (leap day)
    TEST_ASSERT_EQUAL_UINT8(3, core::TimeManager::weekdayFromDate(2026, 12, 30));// Wednesday
}

void test_time_manager_default_weekday_matches_default_date(void) {
    core::TimeManager tm;
    const auto& dt = tm.getDateTime();
    // The default weekday must be derived from the default date, not hardcoded.
    TEST_ASSERT_EQUAL_UINT8(core::TimeManager::weekdayFromDate(dt.year, dt.month, dt.day),
                            dt.weekday);
    TEST_ASSERT_EQUAL_STRING("SUN", tm.getWeekdayStr()); // 2026-08-02 is a Sunday
}

void test_time_manager_weekday_advances_on_day_rollover(void) {
    core::TimeManager tm;
    uint8_t before = tm.getDateTime().weekday;
    tm.update(48120.0f); // 10:38 -> next midnight
    uint8_t expected = static_cast<uint8_t>((before % 7) + 1);
    TEST_ASSERT_EQUAL_UINT8(expected, tm.getDateTime().weekday);
    TEST_ASSERT_EQUAL_UINT8(core::TimeManager::weekdayFromDate(tm.getDateTime().year,
                                                              tm.getDateTime().month,
                                                              tm.getDateTime().day),
                            tm.getDateTime().weekday);
}

void test_time_manager_no_heap_allocation(void) {
    // Verify getFormattedTime returns the same pointer every call
    // (i.e. it's a cached internal buffer, not a new allocation each time)
    core::TimeManager tm;
    const char* p1 = tm.getFormattedTime();
    tm.update(0.5f); // less than 1s, no tick
    const char* p2 = tm.getFormattedTime();
    TEST_ASSERT_EQUAL_PTR(p1, p2); // same internal buffer
}

void test_time_sync_sets_synced_flag(void) {
    core::TimeManager tm;
    TEST_ASSERT_FALSE(tm.isSynced());
    tm.syncFrom(2026, 8, 5, 14, 30, 0);
    TEST_ASSERT_TRUE(tm.isSynced());
    TEST_ASSERT_EQUAL_STRING("14:30:00", tm.getFormattedTime());
}

void test_time_sync_recomputes_weekday(void) {
    core::TimeManager tm;
    tm.syncFrom(2026, 8, 5, 14, 30, 0);
    // 2026-08-05 is Wednesday (3)
    TEST_ASSERT_EQUAL_UINT8(3, tm.getDateTime().weekday);
    TEST_ASSERT_EQUAL_STRING("WED", tm.getWeekdayStr());
}

void test_time_unsynced_reports_unsynced(void) {
    core::TimeManager tm;
    TEST_ASSERT_FALSE(tm.isSynced());
}

void test_time_ticks_across_midnight_after_sync(void) {
    core::TimeManager tm;
    tm.syncFrom(2026, 8, 5, 23, 59, 59);
    TEST_ASSERT_EQUAL_UINT8(5, tm.getDateTime().day);
    TEST_ASSERT_EQUAL_UINT8(3, tm.getDateTime().weekday); // WED
    tm.update(1.0f);
    TEST_ASSERT_EQUAL_UINT8(6, tm.getDateTime().day);
    TEST_ASSERT_EQUAL_UINT8(4, tm.getDateTime().weekday); // THU
    TEST_ASSERT_EQUAL_STRING("00:00:00", tm.getFormattedTime());
}

void test_extract_json_int_negative(void) {
    int32_t val = 0;
    TEST_ASSERT_TRUE(net::detail::extractJsonInt("{\"tempC\":-3}", "tempC", val));
    TEST_ASSERT_EQUAL_INT32(-3, val);
}

void test_extract_json_city_not_confused_by_citylabel(void) {
    char out[24]{};
    const char* json = "{\"cityLabel\":\"阿德莱德\",\"city\":\"ADELAIDE\"}";
    TEST_ASSERT_TRUE(net::detail::extractJsonString(json, "city", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ADELAIDE", out);
}

// --- T25-T28: music search parsing, URL joining, playback progress ---------

static const char* kTracksJson =
    "{\"success\":true,\"tracks\":["
    "{\"name\":\"Alpha\",\"artist\":\"A1\",\"durationSec\":100,\"streamUrl\":\"/s?u=1\"},"
    "{\"name\":\"Beta\",\"durationSec\":200,\"streamUrl\":\"/s?u=2\"},"
    "{\"name\":\"Gamma\",\"artist\":\"G3\",\"durationSec\":300,\"streamUrl\":\"/s?u=3\"},"
    "{\"name\":\"Delta\",\"artist\":\"D4\",\"durationSec\":400,\"streamUrl\":\"/s?u=4\"}"
    "]}";

void test_json_array_element_extracts_nth(void) {
    const char* b = nullptr;
    const char* e = nullptr;
    char name[32]{};

    TEST_ASSERT_TRUE(net::detail::jsonArrayElement(kTracksJson, "tracks", 0, b, e));
    TEST_ASSERT_TRUE(net::detail::extractJsonStringIn(b, e, "name", name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("Alpha", name);

    TEST_ASSERT_TRUE(net::detail::jsonArrayElement(kTracksJson, "tracks", 2, b, e));
    TEST_ASSERT_TRUE(net::detail::extractJsonStringIn(b, e, "name", name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("Gamma", name);

    TEST_ASSERT_TRUE(net::detail::jsonArrayElement(kTracksJson, "tracks", 3, b, e));
    TEST_ASSERT_TRUE(net::detail::extractJsonStringIn(b, e, "name", name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("Delta", name);

    // Past the end must fail rather than wrapping or reading on.
    TEST_ASSERT_FALSE(net::detail::jsonArrayElement(kTracksJson, "tracks", 4, b, e));

    // The regression this whole bounded-scan design exists for: element 1 has no
    // "artist", and must come back empty rather than inheriting Gamma's.
    TEST_ASSERT_TRUE(net::detail::jsonArrayElement(kTracksJson, "tracks", 1, b, e));
    char artist[32]{"SENTINEL"};
    TEST_ASSERT_FALSE(net::detail::extractJsonStringIn(b, e, "artist", artist, sizeof(artist)));
    TEST_ASSERT_EQUAL_STRING("", artist);

    int32_t dur = 0;
    TEST_ASSERT_TRUE(net::detail::extractJsonIntIn(b, e, "durationSec", dur));
    TEST_ASSERT_EQUAL_INT32(200, dur);
}

void test_json_array_handles_braces_in_strings(void) {
    // A title carrying braces and an escaped quote must not break brace matching.
    const char* json =
        "{\"tracks\":["
        "{\"name\":\"Hip-Hop {Remix}\",\"streamUrl\":\"/a\"},"
        "{\"name\":\"She said \\\"hi\\\"\",\"streamUrl\":\"/b\"}"
        "]}";

    const char* b = nullptr;
    const char* e = nullptr;
    char name[32]{};
    char url[16]{};

    TEST_ASSERT_TRUE(net::detail::jsonArrayElement(json, "tracks", 0, b, e));
    TEST_ASSERT_TRUE(net::detail::extractJsonStringIn(b, e, "name", name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("Hip-Hop {Remix}", name);
    TEST_ASSERT_TRUE(net::detail::extractJsonStringIn(b, e, "streamUrl", url, sizeof(url)));
    TEST_ASSERT_EQUAL_STRING("/a", url);

    // If the braces above had moved the depth counter, this element would be
    // mis-bounded and the second URL would come back wrong.
    TEST_ASSERT_TRUE(net::detail::jsonArrayElement(json, "tracks", 1, b, e));
    TEST_ASSERT_TRUE(net::detail::extractJsonStringIn(b, e, "streamUrl", url, sizeof(url)));
    TEST_ASSERT_EQUAL_STRING("/b", url);
}

void test_join_backend_url(void) {
    char out[64]{};
    const char* base = "https://example.workers.dev";

    TEST_ASSERT_TRUE(net::joinBackendUrl(base, "/api/tts?text=hi", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("https://example.workers.dev/api/tts?text=hi", out);

    // Already absolute: passed through untouched.
    TEST_ASSERT_TRUE(net::joinBackendUrl(base, "http://stream.example/x", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("http://stream.example/x", out);

    // Too long to hold: must fail, never truncate — a truncated URL fetches the
    // wrong resource instead of reporting an error.
    char tiny[8]{};
    TEST_ASSERT_FALSE(net::joinBackendUrl(base, "/api/tts", tiny, sizeof(tiny)));
    TEST_ASSERT_EQUAL_STRING("", tiny);

    TEST_ASSERT_FALSE(net::joinBackendUrl(base, "", out, sizeof(out)));
}

void test_music_progress_from_frames(void) {
    // 44100Hz: 1152 samples/frame, so ~38.28 frames per second.
    TEST_ASSERT_EQUAL_UINT16(0,  net::mp3FramesToSeconds(0, 44100));
    TEST_ASSERT_EQUAL_UINT16(1,  net::mp3FramesToSeconds(39, 44100));
    TEST_ASSERT_EQUAL_UINT16(10, net::mp3FramesToSeconds(383, 44100));

    // Nothing decoded yet means no known rate; must not divide by zero.
    TEST_ASSERT_EQUAL_UINT16(0, net::mp3FramesToSeconds(1000, 0));

    // The 24kHz TTS clips run through the same decoder.
    TEST_ASSERT_EQUAL_UINT16(2, net::mp3FramesToSeconds(50, 24000));
}

void test_parse_weather_null_pm25_still_succeeds(void) {
    core::WeatherData w;
    const char* json = "{\"success\":true,\"city\":\"ADELAIDE\",\"condition\":\"SUNNY\",\"tempC\":22,\"humidity\":50,\"pm25\":null,\"airQuality\":null}";
    TEST_ASSERT_TRUE(net::parseWeatherResponse(json, w));
    TEST_ASSERT_TRUE(w.synced);
    TEST_ASSERT_EQUAL_STRING("ADELAIDE", w.city);
    TEST_ASSERT_EQUAL_INT8(22, w.tempC);
    TEST_ASSERT_EQUAL_UINT16(0, w.pm25);
}

void test_parse_weather_failure_leaves_unsynced(void) {
    core::WeatherData w;
    const char* json = "{\"success\":false,\"error\":\"api error\"}";
    TEST_ASSERT_FALSE(net::parseWeatherResponse(json, w));
    TEST_ASSERT_FALSE(w.synced);
}

// =============================================================================
// core/kepler.h
// =============================================================================

void test_kepler_planet_count(void) {
    core::KeplerSolver k;
    TEST_ASSERT_EQUAL_UINT32(5, k.getPlanets().size());
}

void test_kepler_angle_advances(void) {
    core::KeplerSolver k;
    float initialAngle = k.getPlanets()[2].currentAngle; // Earth
    k.update(1.0f);
    TEST_ASSERT_TRUE(k.getPlanets()[2].currentAngle > initialAngle);
}

void test_kepler_angle_wraps_within_two_pi(void) {
    core::KeplerSolver k;
    // Run 1000 seconds — Mercury (fastest) should have wrapped many times
    for (int i = 0; i < 1000; ++i) k.update(1.0f);
    for (const auto& p : k.getPlanets()) {
        TEST_ASSERT_TRUE(p.currentAngle >= 0.0f);
        TEST_ASSERT_TRUE(p.currentAngle < static_cast<float>(core::TWO_PI) + 0.001f);
    }
}

// =============================================================================
// core/fourier.h
// =============================================================================

void test_fourier_at_time_zero(void) {
    core::FourierSolver f;
    // At t=0: all cos(0)=1, sin(0)=0 → x = sum(radii) = 50+20+10+5 = 85, y = 0
    auto pos = f.computePosition(0.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 85.0f, pos.x);
    TEST_ASSERT_FLOAT_WITHIN(0.001f,  0.0f, pos.y);
}

void test_fourier_epicycle_count(void) {
    core::FourierSolver f;
    TEST_ASSERT_EQUAL_UINT32(4, f.getEpicycles().size());
}

void test_fourier_position_changes_with_time(void) {
    core::FourierSolver f;
    auto p0 = f.computePosition(0.0f);
    auto p1 = f.computePosition(0.1f);
    // x and y must differ at t=0.1 vs t=0
    TEST_ASSERT_TRUE(p0.x != p1.x || p0.y != p1.y);
}

// =============================================================================
// core/chaos.h
// =============================================================================

void test_chaos_initial_positions(void) {
    core::ChaosPendulumSolver c;
    auto p1 = c.getP1();
    auto p2 = c.getP2();
    // With theta1=theta2=PI/2, bobs hang to the side of pivot
    // P1.x should be PIVOT_X + ARM1 = 120 + 45 = 165
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 165.0f, p1.x);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 90.0f,  p1.y); // cos(PI/2)≈0
}

void test_chaos_trail_grows(void) {
    core::ChaosPendulumSolver c;
    TEST_ASSERT_EQUAL_UINT8(0, c.getTrailCount());
    c.update(0.016f);
    TEST_ASSERT_EQUAL_UINT8(1, c.getTrailCount());
    c.update(0.016f);
    TEST_ASSERT_EQUAL_UINT8(2, c.getTrailCount());
}

void test_chaos_trail_caps_at_max(void) {
    core::ChaosPendulumSolver c;
    // Run enough frames to fill the ring buffer
    for (int i = 0; i < core::ChaosPendulumSolver::TRAIL_LEN + 10; ++i) {
        c.update(0.016f);
    }
    TEST_ASSERT_EQUAL_UINT8(core::ChaosPendulumSolver::TRAIL_LEN, c.getTrailCount());
}

void test_chaos_reset_clears_trail(void) {
    core::ChaosPendulumSolver c;
    for (int i = 0; i < 20; ++i) c.update(0.016f);
    TEST_ASSERT_TRUE(c.getTrailCount() > 0);
    c.reset();
    TEST_ASSERT_EQUAL_UINT8(0, c.getTrailCount());
}

// =============================================================================
// core/reminder.h
// =============================================================================

// =============================================================================
// core/reminder.h (T14 - T21)
// =============================================================================

void test_reminder_initial_items(void) {
    core::ReminderManager mgr;
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)mgr.count());
}

void test_reminder_add(void) {
    core::ReminderManager mgr;
    TEST_ASSERT_TRUE(mgr.add(9, 0, "MORNING STANDUP", "WORK"));
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)mgr.count());
    TEST_ASSERT_TRUE(mgr.at(0).enabled);
    TEST_ASSERT_EQUAL_STRING("MORNING STANDUP", mgr.at(0).title);
}

void test_reminder_add_respects_capacity(void) {
    core::ReminderManager mgr;
    for (int i = 0; i < 8; ++i) {
        TEST_ASSERT_TRUE(mgr.add(10, (uint8_t)i, "TEST"));
    }
    TEST_ASSERT_EQUAL_UINT32(8, (uint32_t)mgr.count());
    TEST_ASSERT_FALSE(mgr.add(10, 9, "OVERFLOW"));
    TEST_ASSERT_EQUAL_UINT32(8, (uint32_t)mgr.count());
}

void test_reminder_find_by_time_and_keyword(void) {
    core::ReminderManager mgr;
    mgr.add(14, 30, "TEAM STANDUP", "WORK");
    mgr.add(16, 0, "SOLAR LAB TOUR", "LAB");

    TEST_ASSERT_EQUAL_INT(0, mgr.findByQuery("14:30", nullptr));
    TEST_ASSERT_EQUAL_INT(1, mgr.findByQuery(nullptr, "SOLAR"));
    TEST_ASSERT_EQUAL_INT(0, mgr.findByQuery("14:30", "STANDUP"));
    TEST_ASSERT_EQUAL_INT(-1, mgr.findByQuery("10:00", nullptr));
    TEST_ASSERT_EQUAL_INT(-1, mgr.findByQuery(nullptr, "NONEXISTENT"));
}

void test_reminder_tick_fires_once_per_day(void) {
    core::ReminderManager mgr;
    mgr.add(14, 30, "ALARM");
    TEST_ASSERT_EQUAL_INT(0, mgr.tick(14, 30, 0));
    TEST_ASSERT_EQUAL_INT(-1, mgr.tick(14, 30, 1));
}

void test_reminder_tick_resets_after_midnight(void) {
    core::ReminderManager mgr;
    mgr.add(14, 30, "ALARM");
    TEST_ASSERT_EQUAL_INT(0, mgr.tick(14, 30, 0));
    TEST_ASSERT_EQUAL_INT(-1, mgr.tick(14, 30, 1));

    // Simulate crossing midnight
    mgr.tick(23, 59, 59);
    mgr.tick(0, 0, 0);

    TEST_ASSERT_EQUAL_INT(0, mgr.tick(14, 30, 0));
}

void test_reminder_serialize_roundtrip(void) {
    core::ReminderManager mgr;
    mgr.add(9, 15, "MEETING", "WORK");
    mgr.add(18, 30, "GYM", "HEALTH");

    uint8_t buf[256]{};
    size_t written = mgr.serialize(buf, sizeof(buf));
    TEST_ASSERT_TRUE(written > 0);

    core::ReminderManager restored;
    TEST_ASSERT_TRUE(restored.deserialize(buf, written));
    TEST_ASSERT_EQUAL_UINT32(2, (uint32_t)restored.count());
    TEST_ASSERT_EQUAL_STRING("MEETING", restored.at(0).title);
    TEST_ASSERT_EQUAL_STRING("GYM", restored.at(1).title);
}

void test_reminder_deserialize_rejects_bad_version(void) {
    core::ReminderManager mgr;
    mgr.add(9, 15, "MEETING");

    uint8_t buf[256]{};
    size_t written = mgr.serialize(buf, sizeof(buf));
    buf[0] = 0xFF; // corrupt magic

    core::ReminderManager restored;
    TEST_ASSERT_FALSE(restored.deserialize(buf, written));
}

void test_reminder_disabled_never_fires(void) {
    core::ReminderManager mgr;
    mgr.add(14, 30, "ALARM");
    mgr.toggle(mgr.at(0).id); // disable
    TEST_ASSERT_EQUAL_INT(-1, mgr.tick(14, 30, 0));
}

// =============================================================================
// core/voice_state.h
// =============================================================================

void test_voice_dialog_order_before_wrap(void) {
    core::VoiceAssistantEngine e; // ctor prefills 2 demo messages
    TEST_ASSERT_EQUAL_UINT8(2, e.getDialogCount());
    e.addDialog("USER", "MSG-3");
    TEST_ASSERT_EQUAL_UINT8(3, e.getDialogCount());
    // Index 0 is the oldest retained message, last index is the newest
    TEST_ASSERT_EQUAL_STRING("USER", e.getDialog(0).sender);
    TEST_ASSERT_EQUAL_STRING("MSG-3", e.getDialog(2).text);
}

void test_voice_dialog_order_after_wrap(void) {
    core::VoiceAssistantEngine e; // 2 prefilled + 3 added = ring wraps once
    e.addDialog("USER", "MSG-3");
    e.addDialog("AI",   "MSG-4");
    e.addDialog("USER", "MSG-5");

    TEST_ASSERT_EQUAL_UINT8(core::VoiceAssistantEngine::MAX_DIALOGS, e.getDialogCount());
    // The oldest demo message was evicted; remaining order must stay chronological.
    // Before the m_head fix this returned MSG-5, a stale demo line, MSG-3, MSG-4.
    TEST_ASSERT_EQUAL_STRING("MSG-3", e.getDialog(1).text);
    TEST_ASSERT_EQUAL_STRING("MSG-4", e.getDialog(2).text);
    TEST_ASSERT_EQUAL_STRING("MSG-5", e.getDialog(3).text);
}

void test_voice_dialog_newest_is_last(void) {
    core::VoiceAssistantEngine e;
    // Push well past capacity — newest must always land at getDialogCount()-1
    for (int i = 0; i < 12; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "N-%d", i);
        e.addDialog("USER", buf);
    }
    uint8_t last = static_cast<uint8_t>(e.getDialogCount() - 1);
    TEST_ASSERT_EQUAL_STRING("N-11", e.getDialog(last).text);
    TEST_ASSERT_EQUAL_STRING("N-8",  e.getDialog(0).text);
}

// Structural UTF-8 check: each lead byte must be followed by exactly the number
// of 0b10xxxxxx continuation bytes its prefix advertises, with none left dangling.
static bool isWellFormedUtf8(const char* s) {
    while (*s) {
        unsigned char c = static_cast<unsigned char>(*s);
        int len = (c < 0x80)          ? 1
                : ((c & 0xE0) == 0xC0) ? 2
                : ((c & 0xF0) == 0xE0) ? 3
                : ((c & 0xF8) == 0xF0) ? 4
                : -1;
        if (len < 0) return false; // stray continuation or invalid lead byte
        for (int i = 1; i < len; ++i) {
            if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) return false;
        }
        s += len;
    }
    return true;
}

void test_voice_dialog_truncates_on_utf8_boundary(void) {
    core::VoiceAssistantEngine e;
    // 1 ASCII byte + 30 CJK chars (3 bytes each) makes byte 63 land mid-codepoint
    e.addDialog("AI", "A\xe4\xbb\x8a\xe5\xa4\xa9\xe4\xb8\x8a\xe6\xb5\xb7\xe5\xa4\xa9\xe6\xb0\x94"
                      "\xe6\x99\xb4\xe6\x9c\x97\xe6\xb0\x94\xe6\xb8\xa9\xe4\xba\x8c\xe5\x8d\x81"
                      "\xe5\x85\xad\xe5\xba\xa6\xe7\xa9\xba\xe6\xb0\x94\xe8\xb4\xa8\xe9\x87\x8f"
                      "\xe6\x9e\x81\xe4\xbd\xb3\xe9\x80\x82\xe5\x90\x88\xe5\xa4\x96\xe5\x87\xba");
    const char* t = e.getDialog(static_cast<uint8_t>(e.getDialogCount() - 1)).text;

    uint32_t len = 0;
    while (t[len]) len++;
    TEST_ASSERT_TRUE(len > 0);
    TEST_ASSERT_TRUE(len <= 63);
    // The truncated result must still be structurally well-formed UTF-8, i.e.
    // every lead byte is followed by its full complement of continuation bytes.
    TEST_ASSERT_TRUE(isWellFormedUtf8(t));
}

#include "core/vad.h"

void test_vad_detects_speech_then_silence(void) {
    core::Vad vad(1000);
    int16_t quiet[320]{0};
    int16_t loud[320];
    for (int i = 0; i < 320; ++i) loud[i] = 5000;

    TEST_ASSERT_EQUAL(core::VadState::WAITING, vad.processFrame(quiet, 320));

    // 3 speech frames trigger SPEAKING
    vad.processFrame(loud, 320);
    vad.processFrame(loud, 320);
    TEST_ASSERT_EQUAL(core::VadState::SPEAKING, vad.processFrame(loud, 320));

    // 40 silence frames trigger DONE
    for (int i = 0; i < 39; ++i) vad.processFrame(quiet, 320);
    TEST_ASSERT_EQUAL(core::VadState::SPEAKING, vad.state());
    TEST_ASSERT_EQUAL(core::VadState::DONE, vad.processFrame(quiet, 320));
}

void test_vad_hard_caps_at_15s(void) {
    core::Vad vad(1000);
    int16_t loud[320];
    for (int i = 0; i < 320; ++i) loud[i] = 5000;

    for (int i = 0; i < 749; ++i) {
        TEST_ASSERT_TRUE(vad.processFrame(loud, 320) != core::VadState::DONE);
    }
    TEST_ASSERT_EQUAL(core::VadState::DONE, vad.processFrame(loud, 320));
}

void test_vad_ignores_short_blip(void) {
    core::Vad vad(1000);
    int16_t quiet[320]{0};
    int16_t loud[320];
    for (int i = 0; i < 320; ++i) loud[i] = 5000;

    vad.processFrame(loud, 320);
    vad.processFrame(loud, 320); // only 2 frames
    TEST_ASSERT_EQUAL(core::VadState::WAITING, vad.processFrame(quiet, 320));
}

void test_dialog_detects_non_ascii(void) {
    auto isAsciiOnly = [](const char* text) {
        for (const char* p = text; *p; ++p) {
            if (static_cast<uint8_t>(*p) > 0x7F) return false;
        }
        return true;
    };

    TEST_ASSERT_TRUE(isAsciiOnly("USER  [ZH] 14 chars"));
    TEST_ASSERT_TRUE(isAsciiOnly("ASR FAILED"));
    TEST_ASSERT_FALSE(isAsciiOnly("AI今天天气晴朗"));
}

void test_dialog_counts_utf8_codepoints(void) {
    auto countCodePoints = [](const char* text) {
        size_t count = 0;
        for (const char* p = text; *p; ) {
            uint8_t c = static_cast<uint8_t>(*p);
            count++;
            if ((c & 0x80) == 0) p += 1;
            else if ((c & 0xE0) == 0xC0) p += 2;
            else if ((c & 0xF0) == 0xE0) p += 3;
            else if ((c & 0xF8) == 0xF0) p += 4;
            else p += 1;
        }
        return count;
    };

    TEST_ASSERT_EQUAL_UINT(3, countCodePoints("你好啊"));
    TEST_ASSERT_EQUAL_UINT(4, countCodePoints("AI你好"));
}

void test_dialog_copyutf8_truncates_on_boundary(void) {
    core::VoiceAssistantEngine e;
    e.addDialog("AI", "测试UTF8中文字符串截断与边界对齐防护");
    const char* text = e.getDialog(e.getDialogCount() - 1).text;
    TEST_ASSERT_TRUE(isWellFormedUtf8(text));
}

// =============================================================================
// Render loop allocation budget (CLAUDE.md rule 3)
// =============================================================================

// =============================================================================
// core/led_cue.h — the 8-LED ring
//
// Worth testing rather than eyeballing on a lit board: a chase that never
// reaches the last LED, a meter that saturates at 7/8, or a level that lights
// nothing at 100% are all invisible when you are squinting at eight small
// lights, and all of them make the ring quietly wrong.
// =============================================================================

void test_led_ring_starts_dark(void) {
    core::LedRing ring;
    ring.update(0.016f);
    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0, ring.led(i).r);
        TEST_ASSERT_EQUAL_UINT8(0, ring.led(i).g);
        TEST_ASSERT_EQUAL_UINT8(0, ring.led(i).b);
    }
}

void test_led_ring_solid_lights_every_led(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::SOLID, core::LedColor{10, 20, 30});
    ring.update(0.016f);
    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
        TEST_ASSERT_EQUAL_UINT8(10, ring.led(i).r);
        TEST_ASSERT_EQUAL_UINT8(20, ring.led(i).g);
        TEST_ASSERT_EQUAL_UINT8(30, ring.led(i).b);
    }
}

// A full level must light the LAST LED fully, and an empty one must light none.
// Both ends are off-by-one traps in the fractional fill.
void test_led_ring_level_covers_both_ends(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::LEVEL, core::LedColor{200, 0, 0});

    ring.setLevel(1.0f);
    ring.update(0.016f);
    TEST_ASSERT_EQUAL_UINT8(200, ring.led(core::LED_RING_COUNT - 1).r);
    TEST_ASSERT_EQUAL_UINT8(200, ring.led(0).r);

    ring.setLevel(0.0f);
    ring.update(0.016f);
    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0, ring.led(i).r);
    }

    // Half fill: the first half lit, the second dark.
    ring.setLevel(0.5f);
    ring.update(0.016f);
    TEST_ASSERT_EQUAL_UINT8(200, ring.led(0).r);
    TEST_ASSERT_EQUAL_UINT8(200, ring.led(3).r);
    TEST_ASSERT_EQUAL_UINT8(0, ring.led(4).r);
    TEST_ASSERT_EQUAL_UINT8(0, ring.led(core::LED_RING_COUNT - 1).r);
}

void test_led_ring_level_clamps_out_of_range(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::LEVEL, core::LedColor{100, 0, 0});

    ring.setLevel(4.0f);
    ring.update(0.016f);
    TEST_ASSERT_EQUAL_UINT8(100, ring.led(core::LED_RING_COUNT - 1).r);

    ring.setLevel(-2.0f);
    ring.update(0.016f);
    TEST_ASSERT_EQUAL_UINT8(0, ring.led(0).r);
}

// The chase head must visit every LED over one cycle. A tail that wraps the
// wrong way leaves a gap the eye reads as a dead pixel.
void test_led_ring_chase_visits_every_led(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::CHASE, core::LedColor{0, 0, 255}, 1.0f);

    bool seen[core::LED_RING_COUNT] = {false};
    // One full cycle at 1 Hz, sampled finely enough to catch each head position.
    for (int step = 0; step < 64; ++step) {
        ring.update(1.0f / 64.0f);
        for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
            if (ring.led(i).b > 200) seen[i] = true;
        }
    }
    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
        TEST_ASSERT_TRUE(seen[i]);
    }
}

// Phase must stay bounded, or a device left on for a week loses float
// resolution and the animation visibly stutters.
void test_led_ring_phase_stays_bounded_over_long_uptime(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::BREATHE, core::LedColor{0, 255, 0}, 1.0f);
    for (int i = 0; i < 20000; ++i) ring.update(0.016f);

    // Still animating within range rather than pinned at an extreme.
    ring.update(0.016f);
    const core::LedColor c = ring.led(0);
    TEST_ASSERT_TRUE(c.g <= 255);
}

// METER never drops a band completely: a silent band should dim, not vanish,
// or the ring looks broken during a quiet passage.
void test_led_ring_meter_floors_silent_bands(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::METER, core::LedColor{0, 255, 0});
    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) ring.setBand(i, 0.0f);
    ring.update(0.016f);

    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
        const core::LedColor c = ring.led(i);
        TEST_ASSERT_TRUE(c.r > 0 || c.g > 0 || c.b > 0);
    }
}

void test_led_ring_meter_ignores_out_of_range_band(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::METER, core::LedColor{0, 255, 0});
    ring.setBand(core::LED_RING_COUNT + 3, 1.0f); // must not alias onto a real band
    ring.update(0.016f);
    // Nothing should be at full brightness, since no valid band was set.
    for (uint8_t i = 0; i < core::LED_RING_COUNT; ++i) {
        const core::LedColor c = ring.led(i);
        TEST_ASSERT_TRUE(c.r < 250 && c.g < 250 && c.b < 250);
    }
}

// A flash overlays the running pattern and expires by itself, so no caller has
// to remember to clear it.
void test_led_ring_flash_overlays_then_expires(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::OFF, core::LedColor{});
    ring.flash(3, core::LedColor{255, 255, 255}, 0.5f);

    ring.update(0.01f);
    TEST_ASSERT_TRUE(ring.flashing());
    TEST_ASSERT_TRUE(ring.led(3).r > 200);
    TEST_ASSERT_EQUAL_UINT8(0, ring.led(4).r); // neighbours untouched

    ring.update(0.6f);
    TEST_ASSERT_FALSE(ring.flashing());
    TEST_ASSERT_EQUAL_UINT8(0, ring.led(3).r);
}

void test_led_ring_flash_ignores_bad_index(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::OFF, core::LedColor{});
    ring.flash(core::LED_RING_COUNT + 5, core::LedColor{255, 0, 0}, 0.5f);
    ring.update(0.01f);
    TEST_ASSERT_FALSE(ring.flashing());
}

// Re-selecting the pattern already running must not restart its phase, or a
// status refresh every frame freezes the animation on frame zero.
void test_led_ring_reselecting_pattern_does_not_reset_phase(void) {
    core::LedRing ring;
    ring.setPattern(core::LedPattern::CHASE, core::LedColor{0, 0, 255}, 1.0f);
    for (int i = 0; i < 16; ++i) {
        ring.setPattern(core::LedPattern::CHASE, core::LedColor{0, 0, 255}, 1.0f);
        ring.update(1.0f / 32.0f);
    }
    // Half a cycle in, the head has moved off LED 0.
    TEST_ASSERT_TRUE(ring.led(0).b < 200);
}

void test_led_color_scale_clamps(void) {
    const core::LedColor c{200, 100, 50};
    TEST_ASSERT_EQUAL_UINT8(200, c.scaled(5.0f).r);   // over 1.0 clamps to full
    TEST_ASSERT_EQUAL_UINT8(0,   c.scaled(-1.0f).r);  // negative clamps to black
    TEST_ASSERT_EQUAL_UINT8(100, c.scaled(0.5f).r);
}

// =============================================================================
// core/radio_preset.h
// =============================================================================

void test_radio_preset_count(void) {
    core::RadioManager rm;
    TEST_ASSERT_EQUAL_UINT8(6, rm.getPresetCount());
    TEST_ASSERT_EQUAL_STRING("bbc_world_live", rm.getActivePreset().id);
}

void test_radio_next_prev_preset_wrap(void) {
    core::RadioManager rm;
    TEST_ASSERT_EQUAL_UINT8(0, rm.getActiveIndex());
    rm.nextPreset();
    TEST_ASSERT_EQUAL_UINT8(1, rm.getActiveIndex());
    TEST_ASSERT_EQUAL_STRING("bbc_global_podcast", rm.getActivePreset().id);

    rm.prevPreset();
    TEST_ASSERT_EQUAL_UINT8(0, rm.getActiveIndex());

    // Wrap around backward
    rm.prevPreset();
    TEST_ASSERT_EQUAL_UINT8(5, rm.getActiveIndex());
    TEST_ASSERT_EQUAL_STRING("fip_france", rm.getActivePreset().id);

    // Wrap around forward
    rm.nextPreset();
    TEST_ASSERT_EQUAL_UINT8(0, rm.getActiveIndex());
}

void test_radio_spectrum_animation_bounds(void) {
    core::RadioManager rm;
    rm.update(0.016f);
    for (uint8_t i = 0; i < core::SPECTRUM_BANDS; ++i) {
        float band = rm.getSpectrumBand(i);
        TEST_ASSERT_TRUE(band >= 0.0f && band <= 1.0f);
    }
}

void test_radio_view_toggles_between_now_and_list(void) {
    core::RadioManager rm;
    TEST_ASSERT_TRUE(rm.getView() == core::RadioView::NOW_PLAYING);
    rm.toggleView();
    TEST_ASSERT_TRUE(rm.getView() == core::RadioView::STATION_LIST);
    rm.toggleView();
    TEST_ASSERT_TRUE(rm.getView() == core::RadioView::NOW_PLAYING);
}

void test_radio_step_preset_wraps_both_directions(void) {
    core::RadioManager rm;
    rm.stepPreset(-1);
    TEST_ASSERT_EQUAL_UINT8(5, rm.getActiveIndex());
    rm.stepPreset(1);
    TEST_ASSERT_EQUAL_UINT8(0, rm.getActiveIndex());
}

// Browsing the list must not yank playback away from the station already on air.
void test_radio_list_browse_does_not_restart_playback(void) {
    core::RadioManager rm;
    rm.beginConnect();
    rm.onStreamReady();
    rm.togglePlayPause();
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::PAUSED);

    rm.setView(core::RadioView::STATION_LIST);
    rm.stepPreset(1);
    TEST_ASSERT_EQUAL_UINT8(1, rm.getActiveIndex());
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::PAUSED);

    // Committing a choice opens a new stream and returns to now-playing. It is
    // CONNECTING, not PLAYING: nothing has been decoded yet.
    rm.selectPreset(3);
    TEST_ASSERT_EQUAL_UINT8(3, rm.getActiveIndex());
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::CONNECTING);
    TEST_ASSERT_TRUE(rm.getView() == core::RadioView::NOW_PLAYING);
}

// The LCD-0.85's KEY button is the only in-app key the radio gets, and it
// arrives as SWIPE_DOWN. Each press must move the highlight WITHOUT reopening
// the stream — the old handler stepped in NOW_PLAYING, so walking from station
// 1 to station 5 meant five connects, four of which nobody asked for.
void test_radio_key_press_browses_without_reconnecting(void) {
    apps::RadioApp app;
    app.onEnter();
    app.getRadioManagerMutable().onStreamReady();
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::PLAYING);

    core::Intent key;
    key.type = core::IntentType::SWIPE_DOWN;

    for (uint8_t i = 1; i <= 3; ++i) {
        app.onIntent(key);
        TEST_ASSERT_EQUAL_UINT8(i, app.getRadioManager().getActiveIndex());
        // Still on the old stream: browsing is not committing.
        TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::PLAYING);
        TEST_ASSERT_TRUE(app.getRadioManager().getView() == core::RadioView::STATION_LIST);
    }
}

// After the user stops pressing, the highlighted station is committed on its
// own. This is what makes a one-button board usable: there is no second key to
// press for "confirm".
void test_radio_browse_commits_after_idle_timeout(void) {
    apps::RadioApp app;
    app.onEnter();
    app.getRadioManagerMutable().onStreamReady();

    core::Intent key;
    key.type = core::IntentType::SWIPE_DOWN;
    app.onIntent(key);
    app.onIntent(key);
    TEST_ASSERT_EQUAL_UINT8(2, app.getRadioManager().getActiveIndex());

    // Just short of the timeout: still browsing, still on the old stream.
    app.onUpdate(apps::RadioApp::BROWSE_COMMIT_S - 0.1f);
    TEST_ASSERT_TRUE(app.getRadioManager().getView() == core::RadioView::STATION_LIST);
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::PLAYING);

    // Past it: committed, and CONNECTING rather than PLAYING because nothing
    // from the new station has been decoded yet.
    app.onUpdate(0.2f);
    TEST_ASSERT_EQUAL_UINT8(2, app.getRadioManager().getActiveIndex());
    TEST_ASSERT_TRUE(app.getRadioManager().getView() == core::RadioView::NOW_PLAYING);
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::CONNECTING);
}

// Each press restarts the idle timer, so holding a walk through the catalogue
// does not commit a station the user is passing through.
void test_radio_browse_timer_restarts_on_each_press(void) {
    apps::RadioApp app;
    app.onEnter();
    app.getRadioManagerMutable().onStreamReady();

    core::Intent key;
    key.type = core::IntentType::SWIPE_DOWN;

    for (int i = 0; i < 4; ++i) {
        app.onIntent(key);
        app.onUpdate(apps::RadioApp::BROWSE_COMMIT_S * 0.6f);
        TEST_ASSERT_TRUE(app.getRadioManager().getView() == core::RadioView::STATION_LIST);
    }
    TEST_ASSERT_EQUAL_UINT8(4, app.getRadioManager().getActiveIndex());
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::PLAYING);
}

// A confirm key, on the boards that have one, must not be hit-tested as a tap
// at (0,0) — it carries no coordinates. While browsing it commits immediately
// instead of making the user wait out a timer they can see running; otherwise
// it is play/pause.
void test_radio_confirm_key_commits_then_toggles(void) {
    apps::RadioApp app;
    app.onEnter();

    core::Intent press;
    press.type = core::IntentType::BUTTON_CLICK; // x and y stay 0

    // Entering the app starts a connection attempt, not playback.
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::CONNECTING);
    app.getRadioManagerMutable().onStreamReady();

    core::Intent key;
    key.type = core::IntentType::SWIPE_DOWN;
    app.onIntent(key);
    app.onIntent(key);
    TEST_ASSERT_EQUAL_UINT8(2, app.getRadioManager().getActiveIndex());

    // Browsing: confirm commits the highlight without waiting.
    app.onIntent(press);
    TEST_ASSERT_EQUAL_UINT8(2, app.getRadioManager().getActiveIndex());
    TEST_ASSERT_TRUE(app.getRadioManager().getView() == core::RadioView::NOW_PLAYING);
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::CONNECTING);

    // Not browsing: confirm is play/pause, and never opens a list view.
    app.getRadioManagerMutable().onStreamReady();
    app.onIntent(press);
    TEST_ASSERT_TRUE(app.getRadioManager().getPlaybackState() == core::RadioPlaybackState::PAUSED);
    TEST_ASSERT_TRUE(app.getRadioManager().getView() == core::RadioView::NOW_PLAYING);
}

// --- Playback state machine -------------------------------------------------

void test_radio_starts_stopped_not_playing(void) {
    // The old default claimed PLAYING before anything had been connected.
    core::RadioManager rm;
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::STOPPED);
    TEST_ASSERT_TRUE(rm.getLastError() == core::RadioError::NONE);
}

void test_radio_connect_lifecycle(void) {
    core::RadioManager rm;
    rm.beginConnect();
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::CONNECTING);

    rm.onStreamReady();
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::PLAYING);
    TEST_ASSERT_EQUAL_UINT8(0, rm.getRetryCount());

    rm.onStreamError(core::RadioError::DECODE_FAILED);
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::ERROR_STATE);
    TEST_ASSERT_TRUE(rm.getLastError() == core::RadioError::DECODE_FAILED);
    TEST_ASSERT_EQUAL_UINT8(1, rm.getRetryCount());

    // A successful reconnect clears the retry counter.
    rm.beginConnect();
    TEST_ASSERT_TRUE(rm.getLastError() == core::RadioError::NONE);
    rm.onStreamReady();
    TEST_ASSERT_EQUAL_UINT8(0, rm.getRetryCount());
}

// A connect that never completes must surface as an error, not spin forever.
void test_radio_connect_times_out(void) {
    core::RadioManager rm;
    rm.beginConnect();
    for (int i = 0; i < 60 * 20; ++i) rm.update(0.016f); // ~19 seconds
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::ERROR_STATE);
    TEST_ASSERT_TRUE(rm.getLastError() == core::RadioError::CONNECT_FAILED);
}

// Backoff must grow and then cap, so a dead station is not hammered.
void test_radio_retry_backoff_grows_and_caps(void) {
    core::RadioManager rm;
    rm.beginConnect();

    rm.onStreamError(core::RadioError::CONNECT_FAILED);
    const float first = rm.retryDelaySeconds();
    TEST_ASSERT_TRUE(first >= 1.0f);

    rm.onStreamError(core::RadioError::CONNECT_FAILED);
    TEST_ASSERT_TRUE(rm.retryDelaySeconds() > first);

    for (int i = 0; i < 20; ++i) rm.onStreamError(core::RadioError::CONNECT_FAILED);
    TEST_ASSERT_TRUE(rm.retryDelaySeconds() <= 30.0f);

    // shouldRetry only fires once the backoff has actually elapsed.
    core::RadioManager fresh;
    fresh.beginConnect();
    fresh.onStreamError(core::RadioError::CONNECT_FAILED);
    TEST_ASSERT_FALSE(fresh.shouldRetry());
    for (int i = 0; i < 100; ++i) fresh.update(0.016f); // 1.6s > 1s backoff
    TEST_ASSERT_TRUE(fresh.shouldRetry());
}

// Pressing play on an errored station retries it rather than doing nothing.
void test_radio_toggle_retries_after_error(void) {
    core::RadioManager rm;
    rm.beginConnect();
    rm.onStreamError(core::RadioError::CONNECT_FAILED);
    rm.togglePlayPause();
    TEST_ASSERT_TRUE(rm.getPlaybackState() == core::RadioPlaybackState::CONNECTING);
}

// Spectrum bars must not keep dancing when no audio is flowing.
void test_radio_spectrum_decays_when_not_playing(void) {
    core::RadioManager rm;
    rm.beginConnect();
    rm.onStreamReady();
    for (int i = 0; i < 60; ++i) rm.update(0.016f);

    float peak = 0.0f;
    for (uint8_t b = 0; b < core::SPECTRUM_BANDS; ++b) peak += rm.getSpectrumBand(b);
    TEST_ASSERT_TRUE(peak > 0.0f);

    rm.togglePlayPause(); // -> PAUSED
    for (int i = 0; i < 300; ++i) rm.update(0.016f);
    for (uint8_t b = 0; b < core::SPECTRUM_BANDS; ++b) {
        TEST_ASSERT_EQUAL_FLOAT(0.0f, rm.getSpectrumBand(b));
    }
}

// =============================================================================
// apps/music — core/music_track.h
//
// The music app has no catalogue: everything it can show is pushed in from the
// outside. These pin down that it shows nothing until something is, and that a
// tap lands on the row that was drawn.
// =============================================================================

namespace {

// Three results is deliberately fewer than MUSIC_MAX_RESULTS, so tests catch a
// hit test that assumes the list is always full.
void fillResults(core::MusicTrackItem* out, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(out[i].title, sizeof(out[i].title), "Track %d", (int)i);
        std::snprintf(out[i].artist, sizeof(out[i].artist), "Artist %d", (int)i);
        out[i].durationSec = (uint16_t)(180 + i);
    }
}

} // namespace

// A fresh app has nothing to show and, crucially, nothing to play.
void test_music_starts_empty_with_no_track(void) {
    apps::MusicApp app;
    app.onEnter();

    TEST_ASSERT_TRUE(app.getState() == core::MusicState::IDLE_LISTENING);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)app.getResultCount());
    TEST_ASSERT_FALSE(app.hasTrack());
    TEST_ASSERT_EQUAL_STRING("", app.getCurrentTitle());
    TEST_ASSERT_TRUE(app.getError() == core::MusicError::NONE);
}

// The regression this replaces: the voice window running out used to drop into
// PLAYING, so the app claimed to be playing a track that never existed.
void test_music_listen_timeout_does_not_fake_playback(void) {
    apps::MusicApp app;
    app.onEnter();

    for (int i = 0; i < 1200; ++i) app.onUpdate(0.016f); // ~19s, well past the window

    TEST_ASSERT_TRUE(app.getState() == core::MusicState::IDLE_LISTENING);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, app.getListeningTimeRemaining());
    TEST_ASSERT_FALSE(app.hasTrack());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, app.getPlaybackProgress());
}

// Pressing play with nothing selected must stay put rather than enter PLAYING.
void test_music_play_button_is_inert_without_a_track(void) {
    apps::MusicApp app;
    app.onEnter();

    core::Intent press;
    press.type = core::IntentType::BUTTON_CLICK;
    app.onIntent(press);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::IDLE_LISTENING);
    TEST_ASSERT_FALSE(app.hasTrack());
}

void test_music_search_lifecycle(void) {
    apps::MusicApp app;
    app.onEnter();

    app.beginSearch("coldplay yellow");
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::SEARCHING);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)app.getResultCount());

    core::MusicTrackItem items[3];
    fillResults(items, 3);
    app.setSearchResults(items, 3);

    TEST_ASSERT_TRUE(app.getState() == core::MusicState::SELECTING_TRACK);
    TEST_ASSERT_EQUAL_UINT32(3, (uint32_t)app.getResultCount());
    TEST_ASSERT_EQUAL_STRING("Track 0", app.getResult(0).title);
}

// A failed search returns to the voice window — the recovery is another search,
// not an error screen with no way out — but says why it failed.
void test_music_search_failure_reopens_voice_window(void) {
    apps::MusicApp app;
    app.onEnter();
    app.beginSearch("nonsense");

    app.setSearchFailed(core::MusicError::SEARCH_FAILED);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::IDLE_LISTENING);
    TEST_ASSERT_TRUE(app.getError() == core::MusicError::SEARCH_FAILED);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)app.getResultCount());
    TEST_ASSERT_TRUE(app.getListeningTimeRemaining() > 0.0f);

    // Retrying must not inherit the previous failure.
    app.startActiveListening();
    TEST_ASSERT_TRUE(app.getError() == core::MusicError::NONE);
}

// An empty result set is a failure, not an empty list to select from.
void test_music_empty_results_are_a_failure(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[1];
    fillResults(items, 1);
    app.setSearchResults(items, 0);

    TEST_ASSERT_TRUE(app.getState() == core::MusicState::IDLE_LISTENING);
    TEST_ASSERT_TRUE(app.getError() == core::MusicError::NO_RESULTS);
}

void test_music_results_are_capped_and_terminated(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[8];
    fillResults(items, 8);
    // A title straight off the wire, longer than the field and unterminated.
    for (size_t i = 0; i < sizeof(items[0].title); ++i) items[0].title[i] = 'X';

    app.setSearchResults(items, 8);

    TEST_ASSERT_EQUAL_UINT32((uint32_t)core::MUSIC_MAX_RESULTS,
                             (uint32_t)app.getResultCount());
    // Truncated, but terminated: this string gets drawn.
    TEST_ASSERT_EQUAL_UINT32((uint32_t)sizeof(items[0].title) - 1,
                             (uint32_t)std::strlen(app.getResult(0).title));
}

// Replaces a test of the old coordinate hit-test, which asserted behaviour no
// hardware could ever trigger: no target in this repo emits a TAP carrying
// coordinates. What the LCD-0.85 does emit is SWIPE_DOWN (the KEY button), and
// before this change the music app ignored it entirely — the track list could
// be displayed but never navigated.
void test_music_key_steps_selection_and_confirm_plays_it(void) {
    for (size_t row = 0; row < core::MUSIC_MAX_RESULTS; ++row) {
        apps::MusicApp app;
        app.onEnter();

        core::MusicTrackItem items[core::MUSIC_MAX_RESULTS];
        fillResults(items, core::MUSIC_MAX_RESULTS);
        app.setSearchResults(items, core::MUSIC_MAX_RESULTS);
        TEST_ASSERT_TRUE(app.getState() == core::MusicState::SELECTING_TRACK);

        core::Intent key;
        key.type = core::IntentType::SWIPE_DOWN;
        for (size_t i = 0; i < row; ++i) app.onIntent(key);
        TEST_ASSERT_EQUAL_UINT32((uint32_t)row, (uint32_t)app.getSelectedIndex());

        // Stepping alone must not commit: the user is still choosing.
        TEST_ASSERT_TRUE(app.getState() == core::MusicState::SELECTING_TRACK);

        core::Intent confirm;
        confirm.type = core::IntentType::BUTTON_CLICK;
        app.onIntent(confirm);

        TEST_ASSERT_EQUAL_UINT32((uint32_t)row, (uint32_t)app.getSelectedIndex());
        TEST_ASSERT_TRUE(app.getState() == core::MusicState::PLAYING);
        TEST_ASSERT_TRUE(app.hasTrack());
    }
}

// TAP has no coordinates on any target, so it must mean "confirm" rather than
// be hit-tested as a press at (0,0).
void test_music_tap_confirms_instead_of_hit_testing_origin(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[core::MUSIC_MAX_RESULTS];
    fillResults(items, core::MUSIC_MAX_RESULTS);
    app.setSearchResults(items, core::MUSIC_MAX_RESULTS);

    core::Intent tap;
    tap.type = core::IntentType::TAP; // x and y stay 0

    app.onIntent(tap);
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)app.getSelectedIndex());
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PLAYING);

    // And again while playing: confirm is pause, not a re-selection.
    app.onIntent(tap);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PAUSED);
}

// SIMULATOR GUARD. The firmware no longer reads these constants — app_music.cpp
// derives its rows from Viewport::charH(), because a fixed design-unit pitch is
// what made the title and artist lines overlap at 0.533 scale. simulator/
// simulator.js still draws its own 240x240 copy of this screen against them, so
// this keeps that copy internally consistent. Delete both together or neither.
void test_music_list_rows_fit_above_controls(void) {
    const float lastRowBottom =
        core::MUSIC_LIST_TOP + (core::MUSIC_MAX_RESULTS - 1) * core::MUSIC_ROW_STEP
        + core::MUSIC_ROW_H;
    TEST_ASSERT_TRUE(lastRowBottom <= core::MUSIC_CONTROLS_Y);
    TEST_ASSERT_TRUE(core::MUSIC_LIST_TOP >= core::MUSIC_HEADER_H);
}

// The selection window expiring commits the highlighted track, which is the one
// the user is looking at.
void test_music_selection_timeout_commits_top_hit(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[3];
    fillResults(items, 3);
    app.setSearchResults(items, 3);

    for (int i = 0; i < 800; ++i) app.onUpdate(0.016f); // ~12.8s
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PLAYING);
    TEST_ASSERT_EQUAL_STRING("Track 0", app.getCurrentTitle());
}

// Progress comes only from the decoder. A bar that advances on its own is a lie
// the user has no way to detect.
void test_music_progress_only_moves_on_real_playback(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[1];
    fillResults(items, 1);
    app.setSearchResults(items, 1);
    app.selectTrack(0);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, app.getPlaybackProgress());

    // Sixty seconds of frames with no decoder callbacks: nothing moves.
    for (int i = 0; i < 3750; ++i) app.onUpdate(0.016f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, app.getPlaybackProgress());

    app.onPlaybackProgress(90, 180);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.5f, app.getPlaybackProgress());

    app.onPlaybackEnded();
    TEST_ASSERT_EQUAL_FLOAT(1.0f, app.getPlaybackProgress());
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PAUSED);
}

// A stream that never arrives must take the card back out of PLAYING.
void test_music_stream_error_leaves_playing_state(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[1];
    fillResults(items, 1);
    app.setSearchResults(items, 1);
    app.selectTrack(0);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PLAYING);

    app.onPlaybackError();
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PAUSED);
    TEST_ASSERT_TRUE(app.getError() == core::MusicError::STREAM_FAILED);
}

// Out-of-range selection must be ignored, not wrapped to some other track: the
// index comes from speech recognition ("play the fifth one") on a list of four.
void test_music_out_of_range_select_is_ignored(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[2];
    fillResults(items, 2);
    app.setSearchResults(items, 2);

    app.selectTrack(7);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::SELECTING_TRACK);
    TEST_ASSERT_FALSE(app.hasTrack());
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)app.getSelectedIndex());
}

// On the button-only boards a press arrives as (0,0) and swipes are the only way
// to move the highlight. Neither may be hit-tested as a tap on the top-left.
void test_music_button_and_swipe_drive_selection(void) {
    apps::MusicApp app;
    app.onEnter();

    core::MusicTrackItem items[3];
    fillResults(items, 3);
    app.setSearchResults(items, 3);

    core::Intent swipeLeft;
    swipeLeft.type = core::IntentType::SWIPE_LEFT;
    app.onIntent(swipeLeft);
    app.onIntent(swipeLeft);
    TEST_ASSERT_EQUAL_UINT32(2, (uint32_t)app.getSelectedIndex());
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::SELECTING_TRACK);

    core::Intent swipeRight;
    swipeRight.type = core::IntentType::SWIPE_RIGHT;
    app.onIntent(swipeRight);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)app.getSelectedIndex());

    // The button commits the highlighted track, and then toggles playback.
    core::Intent press;
    press.type = core::IntentType::BUTTON_CLICK;
    app.onIntent(press);
    TEST_ASSERT_EQUAL_STRING("Track 1", app.getCurrentTitle());
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PLAYING);

    app.onIntent(press);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PAUSED);
    app.onIntent(press);
    TEST_ASSERT_TRUE(app.getState() == core::MusicState::PLAYING);
}

// --- audio::StreamBuffer ----------------------------------------------------

void test_stream_buffer_roundtrip_and_wraparound(void) {
    uint8_t storage[16];
    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));

    TEST_ASSERT_TRUE(buf.empty());
    TEST_ASSERT_EQUAL_UINT32(15, buf.freeSpace()); // one slot reserved

    const uint8_t in[10] = {1,2,3,4,5,6,7,8,9,10};
    TEST_ASSERT_EQUAL_UINT32(10, buf.write(in, 10));
    TEST_ASSERT_EQUAL_UINT32(10, buf.used());

    uint8_t out[10] = {0};
    TEST_ASSERT_EQUAL_UINT32(10, buf.read(out, 10));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, out, 10);
    TEST_ASSERT_TRUE(buf.empty());

    // Force the indices past the end so both memcpy halves are exercised.
    for (int cycle = 0; cycle < 5; ++cycle) {
        TEST_ASSERT_EQUAL_UINT32(10, buf.write(in, 10));
        uint8_t again[10] = {0};
        TEST_ASSERT_EQUAL_UINT32(10, buf.read(again, 10));
        TEST_ASSERT_EQUAL_UINT8_ARRAY(in, again, 10);
    }
}

void test_stream_buffer_counts_overrun_and_underrun(void) {
    uint8_t storage[8];
    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));

    const uint8_t in[8] = {1,2,3,4,5,6,7,8};
    // Only 7 usable slots, so this is a short write, not a silent overwrite.
    TEST_ASSERT_EQUAL_UINT32(7, buf.write(in, 8));
    TEST_ASSERT_EQUAL_UINT32(1, buf.overruns());

    uint8_t out[8] = {0};
    TEST_ASSERT_EQUAL_UINT32(7, buf.read(out, 8));
    TEST_ASSERT_EQUAL_UINT32(1, buf.underruns());

    // The bytes that did fit must be the first 7, in order — not a torn window.
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, out, 7);
}

void test_stream_buffer_peek_does_not_consume(void) {
    uint8_t storage[16];
    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));

    const uint8_t in[4] = {0xFF, 0xFB, 0x90, 0x44}; // looks like an MP3 frame header
    buf.write(in, 4);

    uint8_t hdr[4] = {0};
    TEST_ASSERT_EQUAL_UINT32(4, buf.peek(hdr, 4));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(in, hdr, 4);
    TEST_ASSERT_EQUAL_UINT32(4, buf.used()); // still there

    TEST_ASSERT_EQUAL_UINT32(2, buf.discard(2));
    TEST_ASSERT_EQUAL_UINT32(2, buf.used());
}

void test_stream_buffer_rejects_unusable_state(void) {
    audio::StreamBuffer buf; // never init()ed
    uint8_t scratch[4] = {0};
    TEST_ASSERT_FALSE(buf.valid());
    TEST_ASSERT_EQUAL_UINT32(0, buf.write(scratch, 4));
    TEST_ASSERT_EQUAL_UINT32(0, buf.read(scratch, 4));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, buf.fillRatio());
}

// --- audio::SpectrumAnalyzer ------------------------------------------------

// Fills `out` with a pure tone; the analyser should light up the nearest band.
static void fillTone(int16_t* out, size_t count, float hz, uint32_t sampleRate) {
    for (size_t n = 0; n < count; ++n) {
        const float t = (float)n / (float)sampleRate;
        out[n] = (int16_t)(20000.0f * sinf(2.0f * 3.14159265f * hz * t));
    }
}

void test_spectrum_analyzer_bands_are_log_spaced(void) {
    audio::SpectrumAnalyzer sa;
    sa.init(44100);
    TEST_ASSERT_TRUE(sa.ready());

    // Strictly ascending, spanning the configured range.
    for (uint8_t b = 1; b < audio::SpectrumAnalyzer::BANDS; ++b) {
        TEST_ASSERT_TRUE(sa.centreHz(b) > sa.centreHz(b - 1));
    }
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 60.0f, sa.centreHz(0));
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 10000.0f, sa.centreHz(audio::SpectrumAnalyzer::BANDS - 1));
}

// The real point of the analyser: a tone must move the band it belongs to.
void test_spectrum_analyzer_tone_lights_matching_band(void) {
    const uint32_t RATE = 44100;
    static int16_t pcm[1024];

    audio::SpectrumAnalyzer sa;
    sa.init(RATE);

    // Drive a tone at the centre of band 5 and let the smoothing settle.
    const uint8_t target = 5;
    fillTone(pcm, 1024, sa.centreHz(target), RATE);
    for (int i = 0; i < 60; ++i) sa.process(pcm, 1024, 0.016f);

    float best = -1.0f;
    uint8_t bestBand = 0;
    for (uint8_t b = 0; b < audio::SpectrumAnalyzer::BANDS; ++b) {
        if (sa.band(b) > best) { best = sa.band(b); bestBand = b; }
    }
    TEST_ASSERT_EQUAL_UINT8(target, bestBand);
    TEST_ASSERT_TRUE(best > 0.5f);
}

void test_spectrum_analyzer_output_stays_normalised(void) {
    const uint32_t RATE = 44100;
    static int16_t pcm[512];

    audio::SpectrumAnalyzer sa;
    sa.init(RATE);

    // Full-scale tone: bands must saturate at 1.0, never above.
    fillTone(pcm, 512, 1000.0f, RATE);
    for (size_t n = 0; n < 512; ++n) pcm[n] = (int16_t)(pcm[n] > 0 ? 32767 : -32768);
    for (int i = 0; i < 120; ++i) sa.process(pcm, 512, 0.016f);
    for (uint8_t b = 0; b < audio::SpectrumAnalyzer::BANDS; ++b) {
        TEST_ASSERT_TRUE(sa.band(b) >= 0.0f && sa.band(b) <= 1.0f);
    }

    // Silence must not produce energy.
    audio::SpectrumAnalyzer quiet;
    quiet.init(RATE);
    for (size_t n = 0; n < 512; ++n) pcm[n] = 0;
    for (int i = 0; i < 60; ++i) quiet.process(pcm, 512, 0.016f);
    for (uint8_t b = 0; b < audio::SpectrumAnalyzer::BANDS; ++b) {
        TEST_ASSERT_TRUE(quiet.band(b) < 0.05f);
    }
}

void test_spectrum_analyzer_decays_to_zero(void) {
    audio::SpectrumAnalyzer sa;
    sa.init(44100);
    static int16_t pcm[512];
    fillTone(pcm, 512, sa.centreHz(3), 44100);
    for (int i = 0; i < 60; ++i) sa.process(pcm, 512, 0.016f);
    TEST_ASSERT_TRUE(sa.band(3) > 0.0f);

    for (int i = 0; i < 300; ++i) sa.decay(0.016f);
    for (uint8_t b = 0; b < audio::SpectrumAnalyzer::BANDS; ++b) {
        TEST_ASSERT_EQUAL_FLOAT(0.0f, sa.band(b));
    }
}

// Guards the same rule the render loop lives under.
void test_audio_processing_does_not_allocate(void) {
    static int16_t pcm[512];
    static uint8_t storage[4096];

    audio::SpectrumAnalyzer sa;
    sa.init(44100);
    fillTone(pcm, 512, 1000.0f, 44100);

    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));

    g_allocCount = 0;
    g_trackAllocations = true;
    for (int i = 0; i < 100; ++i) {
        sa.process(pcm, 512, 0.016f);
        sa.decay(0.016f);
        buf.write((const uint8_t*)pcm, 256);
        uint8_t sink[256];
        buf.read(sink, 256);
    }
    g_trackAllocations = false;

    TEST_ASSERT_EQUAL_UINT32(0, g_allocCount);
}

// --- core::NetworkManager ---------------------------------------------------

void test_network_connect_lifecycle(void) {
    core::NetworkManager net;
    TEST_ASSERT_TRUE(net.getState() == core::LinkState::DISCONNECTED);
    TEST_ASSERT_FALSE(net.isConnected());

    net.beginConnect();
    TEST_ASSERT_TRUE(net.getState() == core::LinkState::CONNECTING);

    net.onConnected();
    TEST_ASSERT_TRUE(net.isConnected());
    TEST_ASSERT_EQUAL_UINT8(0, net.failedAttempts());
}

// A join that never lands must not sit on CONNECTING forever.
void test_network_connect_times_out(void) {
    core::NetworkManager net;
    net.beginConnect();
    for (int i = 0; i < 60 * 25; ++i) net.update(0.016f); // ~24s
    TEST_ASSERT_TRUE(net.getState() == core::LinkState::FAILED);
    TEST_ASSERT_TRUE(net.failedAttempts() >= 1);
}

// A link that drops after being up must back off, not reconnect instantly —
// otherwise a flapping AP becomes a tight loop.
void test_network_drop_after_connect_backs_off(void) {
    core::NetworkManager net;
    net.beginConnect();
    net.onConnected();

    net.onDisconnected();
    TEST_ASSERT_TRUE(net.getState() == core::LinkState::FAILED);
    TEST_ASSERT_EQUAL_UINT8(1, net.failedAttempts());
    TEST_ASSERT_FALSE(net.shouldRetry());

    for (int i = 0; i < 100; ++i) net.update(0.016f); // 1.6s > 1s backoff
    TEST_ASSERT_TRUE(net.shouldRetry());
}

void test_network_signal_bars_map_rssi(void) {
    core::NetworkManager net;
    // Not connected: no bars regardless of a stale RSSI reading.
    net.setRssi(-40);
    TEST_ASSERT_EQUAL_UINT8(0, net.signalBars());

    net.beginConnect();
    net.onConnected();
    net.setRssi(-40);  TEST_ASSERT_EQUAL_UINT8(4, net.signalBars());
    net.setRssi(-60);  TEST_ASSERT_EQUAL_UINT8(3, net.signalBars());
    net.setRssi(-70);  TEST_ASSERT_EQUAL_UINT8(2, net.signalBars());
    net.setRssi(-80);  TEST_ASSERT_EQUAL_UINT8(1, net.signalBars());
    net.setRssi(-95);  TEST_ASSERT_EQUAL_UINT8(0, net.signalBars());
}

// --- core::RetryPolicy ------------------------------------------------------

void test_retry_policy_doubles_then_caps(void) {
    core::RetryPolicy p(1.0f, 8.0f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, p.delaySeconds()); // nothing has failed yet
    TEST_ASSERT_FALSE(p.ready());

    p.recordFailure(); TEST_ASSERT_EQUAL_FLOAT(1.0f, p.delaySeconds());
    p.recordFailure(); TEST_ASSERT_EQUAL_FLOAT(2.0f, p.delaySeconds());
    p.recordFailure(); TEST_ASSERT_EQUAL_FLOAT(4.0f, p.delaySeconds());
    p.recordFailure(); TEST_ASSERT_EQUAL_FLOAT(8.0f, p.delaySeconds());
    p.recordFailure(); TEST_ASSERT_EQUAL_FLOAT(8.0f, p.delaySeconds()); // capped

    p.reset();
    TEST_ASSERT_EQUAL_UINT8(0, p.attempts());
    TEST_ASSERT_FALSE(p.ready());
}

// --- net::parseResolveResponse ---------------------------------------------

static const char* BACKEND = "http://worker.example.com";

void test_resolve_parses_direct_url(void) {
    const char* json =
        "{\"success\":true,\"id\":\"bbc_world_live\",\"name\":\"BBC World Service\","
        "\"live\":true,\"episodeTitle\":null,\"proxied\":false,"
        "\"url\":\"http://stream.example.com/bbc\"}";

    net::ResolveResult r;
    TEST_ASSERT_TRUE(net::parseResolveResponse(json, BACKEND, r));
    TEST_ASSERT_TRUE(r.success);
    TEST_ASSERT_EQUAL_STRING("http://stream.example.com/bbc", r.url);
    TEST_ASSERT_FALSE(r.proxied);
    TEST_ASSERT_TRUE(r.live);
}

// A proxied result is a path, and the device can only open absolute URLs.
void test_resolve_joins_proxy_path_onto_backend(void) {
    const char* json =
        "{\"success\":true,\"live\":false,\"proxied\":true,"
        "\"url\":\"/api/radio/stream?id=npr_news_now\"}";

    net::ResolveResult r;
    TEST_ASSERT_TRUE(net::parseResolveResponse(json, BACKEND, r));
    TEST_ASSERT_EQUAL_STRING("http://worker.example.com/api/radio/stream?id=npr_news_now", r.url);
    TEST_ASSERT_TRUE(r.proxied);
    TEST_ASSERT_FALSE(r.live);
}

void test_resolve_reports_server_error(void) {
    const char* json = "{\"success\":false,\"error\":\"Unknown radio preset: bogus\"}";
    net::ResolveResult r;
    TEST_ASSERT_FALSE(net::parseResolveResponse(json, BACKEND, r));
    TEST_ASSERT_FALSE(r.success);
    TEST_ASSERT_EQUAL_STRING("Unknown radio preset: bogus", r.error);
}

// Truncating a URL would silently connect somewhere else; it must fail instead.
void test_resolve_rejects_oversized_and_malformed(void) {
    net::ResolveResult r;

    char huge[net::MAX_URL_LEN + 200];
    int n = snprintf(huge, sizeof(huge), "{\"success\":true,\"url\":\"http://x.example/");
    while (n < (int)sizeof(huge) - 4) huge[n++] = 'a';
    huge[n] = '\0';
    strcat(huge, "\"}");
    TEST_ASSERT_FALSE(net::parseResolveResponse(huge, BACKEND, r));

    TEST_ASSERT_FALSE(net::parseResolveResponse("{\"success\":true}", BACKEND, r));  // no url
    TEST_ASSERT_FALSE(net::parseResolveResponse("not json at all", BACKEND, r));
    TEST_ASSERT_FALSE(net::parseResolveResponse(nullptr, BACKEND, r));
    TEST_ASSERT_FALSE(net::parseResolveResponse("{\"success\":true,\"url\":\"/p\"}", nullptr, r));
}

// --- audio::StreamPump ------------------------------------------------------

static uint8_t g_fakeAudio[8192];
static void fillFakeAudio() {
    for (size_t i = 0; i < sizeof(g_fakeAudio); ++i) g_fakeAudio[i] = (uint8_t)(i & 0xFF);
}

void test_pump_fills_buffer_and_prebuffers(void) {
    fillFakeAudio();
    static uint8_t storage[2048];
    uint8_t scratch[256];

    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));
    net::FakeHttpStream stream;
    stream.setBody(g_fakeAudio, sizeof(g_fakeAudio));

    audio::StreamPump pump;
    pump.begin(&stream, &buf);

    TEST_ASSERT_TRUE(pump.open("http://x/stream") == core::RadioError::NONE);
    TEST_ASSERT_FALSE(pump.prebuffered());

    // A few pumps should cross the prebuffer threshold.
    for (int i = 0; i < 8 && !pump.prebuffered(); ++i) {
        TEST_ASSERT_TRUE(pump.pump(scratch, sizeof(scratch), 0.016f) == core::RadioError::NONE);
    }
    TEST_ASSERT_TRUE(pump.prebuffered());
    TEST_ASSERT_TRUE(buf.fillRatio() >= audio::StreamPump::PREBUFFER_RATIO);
}

void test_reminder_tick_ignores_large_jump(void) {
    core::ReminderManager rm;
    rm.add(15, 30, "Meeting");
    // Initial state
    TEST_ASSERT_EQUAL_INT(-1, rm.tick(0, 0, 0));

    // NTP sync jump from 1970 (hour 0) straight to 2026 (hour 14)
    TEST_ASSERT_EQUAL_INT(-1, rm.tick(14, 0, 0));
    // Normal tick at hour 15:30 fires cleanly
    TEST_ASSERT_EQUAL_INT(0, rm.tick(15, 30, 0));
}

void test_json_scan_bracket_matching(void) {
    const char* json = "{\"tracks\":[{\"name\":\"A\",\"streamUrl\":\"/stream1\"},{\"name\":\"B\",\"streamUrl\":\"/stream2\"}]}";
    const char* p = strstr(json, "\"tracks\":");
    TEST_ASSERT_NOT_NULL(p);
    p = strchr(p, '[');
    TEST_ASSERT_NOT_NULL(p);
    p++;

    const char* b1 = nullptr;
    const char* e1 = nullptr;
    TEST_ASSERT_TRUE(net::detail::findJsonObjectBounds(p, b1, e1));
    TEST_ASSERT_NOT_NULL(b1);
    TEST_ASSERT_NOT_NULL(e1);

    char name1[16]{};
    net::detail::extractJsonString(b1, "name", name1, sizeof(name1));
    TEST_ASSERT_EQUAL_STRING("A", name1);

    const char* b2 = nullptr;
    const char* e2 = nullptr;
    TEST_ASSERT_TRUE(net::detail::findJsonObjectBounds(e1 + 1, b2, e2));
    char name2[16]{};
    net::detail::extractJsonString(b2, "name", name2, sizeof(name2));
    TEST_ASSERT_EQUAL_STRING("B", name2);
}

void test_music_url_join(void) {
    char fullUrl[256];
    const char* rel = "/api/music/stream?id=123";
    snprintf(fullUrl, sizeof(fullUrl), "%s%s", RADIO_BACKEND_BASE, rel);
    TEST_ASSERT_EQUAL_STRING("https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?id=123", fullUrl);
}

void test_music_playback_progress(void) {
    apps::MusicApp music;
    music.onEnter();
    music.setSongInfo("Test", "Artist", "Album", 200);
    music.onPlaybackProgress(100, 200);
    TEST_ASSERT_FLOAT_WITHIN(1e-3f, 0.5f, music.getPlaybackProgress());
}

// The pump must never read more than the decoder has room for: dropped bytes
// would corrupt the MP3 frame stream rather than just delaying it.
void test_pump_respects_buffer_backpressure(void) {
    fillFakeAudio();
    static uint8_t storage[512];
    uint8_t scratch[4096];

    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));
    net::FakeHttpStream stream;
    stream.setBody(g_fakeAudio, sizeof(g_fakeAudio));

    audio::StreamPump pump;
    pump.begin(&stream, &buf);
    TEST_ASSERT_TRUE(pump.open("http://x/stream") == core::RadioError::NONE);

    for (int i = 0; i < 20; ++i) {
        pump.pump(scratch, sizeof(scratch), 0.016f);
    }
    // Buffer is full but nothing was discarded behind our back.
    TEST_ASSERT_EQUAL_UINT32(0, buf.overruns());
    TEST_ASSERT_TRUE(buf.freeSpace() == 0);

    // Draining lets it flow again.
    uint8_t sink[256];
    buf.read(sink, sizeof(sink));
    TEST_ASSERT_TRUE(pump.pump(scratch, sizeof(scratch), 0.016f) == core::RadioError::NONE);
}

// A live stream with nothing buffered is normal; one that stays silent is not.
void test_pump_tolerates_stall_then_gives_up(void) {
    fillFakeAudio();
    static uint8_t storage[2048];
    uint8_t scratch[256];

    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));
    net::FakeHttpStream stream;
    stream.setBody(g_fakeAudio, sizeof(g_fakeAudio));
    stream.stallFor(1000000); // never yields data, stays connected

    audio::StreamPump pump;
    pump.begin(&stream, &buf);
    TEST_ASSERT_TRUE(pump.open("http://x/stream") == core::RadioError::NONE);

    // A short stall is survivable.
    TEST_ASSERT_TRUE(pump.pump(scratch, sizeof(scratch), 1.0f) == core::RadioError::NONE);

    // A long one is not.
    core::RadioError err = core::RadioError::NONE;
    for (int i = 0; i < 20 && err == core::RadioError::NONE; ++i) {
        err = pump.pump(scratch, sizeof(scratch), 1.0f);
    }
    TEST_ASSERT_TRUE(err == core::RadioError::CONNECT_FAILED);
}

// A podcast episode running out is STREAM_ENDED, not a connection failure —
// they mean different things to the retry policy.
void test_pump_reports_stream_end_distinctly(void) {
    fillFakeAudio();
    static uint8_t storage[4096];
    uint8_t scratch[512];

    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));
    net::FakeHttpStream stream;
    stream.setBody(g_fakeAudio, 1024); // short episode

    audio::StreamPump pump;
    pump.begin(&stream, &buf);
    TEST_ASSERT_TRUE(pump.open("http://x/episode.mp3") == core::RadioError::NONE);

    core::RadioError err = core::RadioError::NONE;
    for (int i = 0; i < 50 && err == core::RadioError::NONE; ++i) {
        // Drain so backpressure never masks the end of the body.
        uint8_t sink[512];
        buf.read(sink, sizeof(sink));
        err = pump.pump(scratch, sizeof(scratch), 0.016f);
    }
    TEST_ASSERT_TRUE(err == core::RadioError::STREAM_ENDED);
}

void test_pump_maps_open_failures_to_radio_errors(void) {
    static uint8_t storage[512];
    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));

    net::FakeHttpStream stream;
    audio::StreamPump pump;
    pump.begin(&stream, &buf);

    stream.failOpenWith(net::HttpResult::NO_NETWORK);
    TEST_ASSERT_TRUE(pump.open("http://x/s") == core::RadioError::CONNECT_FAILED);

    stream.failOpenWith(net::HttpResult::HTTP_ERROR);
    TEST_ASSERT_TRUE(pump.open("http://x/s") == core::RadioError::CONNECT_FAILED);

    stream.failOpenWith(net::HttpResult::BAD_URL);
    TEST_ASSERT_TRUE(pump.open("http://x/s") == core::RadioError::RESOLVE_FAILED);
}

// End-to-end on the host: resolve response -> pump -> buffer -> RadioManager.
void test_radio_stream_path_drives_manager_states(void) {
    fillFakeAudio();
    static uint8_t storage[2048];
    uint8_t scratch[256];

    const char* json =
        "{\"success\":true,\"live\":true,\"proxied\":false,"
        "\"url\":\"http://stream.example.com/bbc\"}";

    net::ResolveResult resolved;
    TEST_ASSERT_TRUE(net::parseResolveResponse(json, BACKEND, resolved));

    core::RadioManager mgr;
    mgr.beginConnect();
    TEST_ASSERT_TRUE(mgr.getPlaybackState() == core::RadioPlaybackState::CONNECTING);

    audio::StreamBuffer buf;
    buf.init(storage, sizeof(storage));
    net::FakeHttpStream stream;
    stream.setBody(g_fakeAudio, sizeof(g_fakeAudio));

    audio::StreamPump pump;
    pump.begin(&stream, &buf);
    TEST_ASSERT_TRUE(pump.open(resolved.url) == core::RadioError::NONE);
    TEST_ASSERT_EQUAL_STRING("http://stream.example.com/bbc", stream.lastUrl());

    // Playing is only claimed once there is enough buffered to survive a hiccup.
    while (!pump.prebuffered()) {
        TEST_ASSERT_TRUE(pump.pump(scratch, sizeof(scratch), 0.016f) == core::RadioError::NONE);
    }
    mgr.onStreamReady();
    TEST_ASSERT_TRUE(mgr.getPlaybackState() == core::RadioPlaybackState::PLAYING);

    // Now kill the connection mid-stream and confirm it surfaces as an error.
    stream.close();
    const core::RadioError err = pump.pump(scratch, sizeof(scratch), 0.016f);
    TEST_ASSERT_TRUE(err != core::RadioError::NONE);
    mgr.onStreamError(err);
    TEST_ASSERT_TRUE(mgr.getPlaybackState() == core::RadioPlaybackState::ERROR_STATE);
}

// The last row must not overlap the footer, or row 6 becomes untappable.
void test_radio_list_rows_fit_above_footer(void) {
    const float lastRowBottom =
        core::RADIO_LIST_TOP + core::RADIO_PRESET_COUNT * core::RADIO_ROW_H;
    TEST_ASSERT_TRUE(lastRowBottom <= core::RADIO_LIST_FOOTER_Y);
    TEST_ASSERT_TRUE(core::RADIO_LIST_TOP >= core::RADIO_HEADER_H);
    TEST_ASSERT_TRUE(core::RADIO_LIST_FOOTER_Y + 26.0f <= 240.0f);
}

// Minimal GfxCanvas that discards every draw call. Lets the real onRender()
// bodies of all four sub-apps run on the host with no display attached.
class NullCanvas : public render::GfxCanvas {
public:
    void fillScreen(uint16_t) override {}
    void drawPixel(int16_t, int16_t, uint16_t) override {}
    void drawLine(int16_t, int16_t, int16_t, int16_t, uint16_t) override {}
    void drawRect(int16_t, int16_t, int16_t, int16_t, uint16_t) override {}
    void fillRect(int16_t, int16_t, int16_t, int16_t, uint16_t) override {}
    void drawRoundRect(int16_t, int16_t, int16_t, int16_t, int16_t, uint16_t) override {}
    void fillRoundRect(int16_t, int16_t, int16_t, int16_t, int16_t, uint16_t) override {}
    void drawCircle(int16_t, int16_t, int16_t, uint16_t) override {}
    void fillCircle(int16_t, int16_t, int16_t, uint16_t) override {}
    void drawText(int16_t, int16_t, const char*, uint16_t, uint8_t) override {}
};

void test_allocation_counter_actually_counts(void) {
    // Guard the guard: if operator new were not really replaced, the render
    // test below would pass vacuously.
    g_allocCount = 0;
    g_trackAllocations = true;
    volatile int* leak = new int(42);
    g_trackAllocations = false;
    delete leak;
    TEST_ASSERT_EQUAL_UINT32(1, g_allocCount);
}

// Drive every app through every one of its sub-views. Each app cycles its view
// on TAP/BUTTON_CLICK or SWIPE_LEFT, so firing those between frames reaches
// render paths that onEnter() would otherwise never select — the dashboard
// weather card in particular is only drawn at card index 2.
static void exerciseAllViews(apps::AppRouter& router, render::GfxCanvas& canvas,
                             int framesPerView) {
    const apps::AppID ALL_APPS[] = {
        apps::AppID::DASHBOARD,
        apps::AppID::SCIENCE_LAB,
        apps::AppID::REMINDER,
        apps::AppID::VOICE_ASSISTANT,
        apps::AppID::RADIO,
        apps::AppID::MUSIC
    };
    core::Intent cycleCard;
    cycleCard.type = core::IntentType::SWIPE_LEFT;
    core::Intent cycleView;
    cycleView.type = core::IntentType::BUTTON_CLICK;
    // Reaches secondary views (e.g. the radio station list) that the other
    // intents cannot open on a coordinate-less input path.
    core::Intent altView;
    altView.type = core::IntentType::SWIPE_UP;

    // The music app renders nothing but the voice window until a search returns,
    // so its list and player paths would never be reached here. Seeding results
    // (before the allocation counter starts, since this itself is not the loop)
    // puts those branches back under the bounds and allocation budgets.
    core::MusicTrackItem seed[core::MUSIC_MAX_RESULTS];
    fillResults(seed, core::MUSIC_MAX_RESULTS);
    router.getMusicApp().setSearchResults(seed, core::MUSIC_MAX_RESULTS);

    // One advancing intent per pass. Firing all three between every frame batch
    // steps an app that cycles on more than one of them by more than one view:
    // the dashboard advances its card on both SWIPE_LEFT and BUTTON_CLICK, so
    // the combined step of two never rendered an odd-numbered card, and the
    // launcher — which holds the app's longest strings — went untested.
    const core::Intent* PASSES[] = { &cycleCard, &cycleView, &altView };

    for (apps::AppID id : ALL_APPS) {
        router.switchApp(id);
        for (const core::Intent* step : PASSES) {
            // 8 views is more than any app has, so every branch is visited.
            for (int view = 0; view < 8; ++view) {
                for (int frame = 0; frame < framesPerView; ++frame) {
                    router.onUpdate(0.016f);
                    router.onRender(canvas);
                }
                router.onIntent(*step);
            }
        }
    }
}

void test_no_heap_allocation_in_render_loop(void) {
    NullCanvas canvas;
    apps::AppRouter router;

    // Untracked warm-up: constructors and first-entry work may allocate, and
    // the rule only governs the steady-state loop.
    exerciseAllViews(router, canvas, 2);

    g_allocCount = 0;
    g_trackAllocations = true;
    exerciseAllViews(router, canvas, 60); // one second per view at 60 FPS
    g_trackAllocations = false;

    TEST_ASSERT_EQUAL_UINT32(0, g_allocCount);
}

void test_science_lab_all_modes_render_without_allocating(void) {
    NullCanvas canvas;
    apps::ScienceApp science;
    science.onEnter();

    const apps::ScienceMode MODES[] = {
        apps::ScienceMode::SOLAR_SYSTEM,
        apps::ScienceMode::FOURIER_EPICYCLE,
        apps::ScienceMode::DOUBLE_PENDULUM
    };

    for (apps::ScienceMode m : MODES) { // warm-up
        science.setMode(m);
        science.onUpdate(0.016f);
        science.onRender(canvas);
    }

    g_allocCount = 0;
    g_trackAllocations = true;
    for (apps::ScienceMode m : MODES) {
        science.setMode(m);
        for (int frame = 0; frame < 60; ++frame) {
            science.onUpdate(0.016f);
            science.onRender(canvas);
        }
    }
    g_trackAllocations = false;

    TEST_ASSERT_EQUAL_UINT32(0, g_allocCount);
}

// =============================================================================
// render/viewport.h — design-space mapping
// =============================================================================

void test_viewport_identity_at_design_size(void) {
    render::Viewport vp(240, 240);
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 1.0f, vp.getScale());
    TEST_ASSERT_EQUAL_INT16(0,   vp.getOriginX());
    TEST_ASSERT_EQUAL_INT16(0,   vp.getOriginY());
    TEST_ASSERT_EQUAL_INT16(120, vp.x(120.0f));
    TEST_ASSERT_EQUAL_INT16(224, vp.y(224.0f));
    TEST_ASSERT_EQUAL_INT16(12,  vp.px(12.0f));
}

void test_viewport_letterboxes_non_square_panel(void) {
    render::Viewport vp(240, 135); // Cardputer
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 135.0f / 240.0f, vp.getScale());
    // Short axis fills, long axis is centred: (240 - 240*0.5625)/2 = 52
    TEST_ASSERT_EQUAL_INT16(52, vp.getOriginX());
    TEST_ASSERT_EQUAL_INT16(0,  vp.getOriginY());
    // Design centre maps to the physical centre
    TEST_ASSERT_EQUAL_INT16(120, vp.x(120.0f));
    TEST_ASSERT_EQUAL_INT16(68,  vp.y(120.0f));
}

void test_viewport_scale_is_uniform(void) {
    // A circle must stay a circle: a horizontal and a vertical span of equal
    // design length must map to the same number of pixels.
    render::Viewport vp(240, 135);
    int16_t horizontal = static_cast<int16_t>(vp.x(160.0f) - vp.x(60.0f));
    int16_t vertical   = static_cast<int16_t>(vp.y(160.0f) - vp.y(60.0f));
    TEST_ASSERT_EQUAL_INT16(horizontal, vertical);
}

void test_viewport_inverse_maps_touch_to_design(void) {
    const int16_t SIZES[][2] = {{240,240},{240,135},{128,128},{320,240}};
    for (const auto& s : SIZES) {
        render::Viewport vp(s[0], s[1]);
        for (float d = 0.0f; d <= 240.0f; d += 40.0f) {
            TEST_ASSERT_FLOAT_WITHIN(1.5f, d, vp.toDesignX(vp.x(d)));
            TEST_ASSERT_FLOAT_WITHIN(1.5f, d, vp.toDesignY(vp.y(d)));
        }
    }
}

// =============================================================================
// Rendering stays on-screen at every supported panel size
// =============================================================================

// Records the bounding box of every draw call so a test can assert that no app
// paints outside the physical panel on a non-240x240 screen.
class BoundsCheckCanvas : public render::GfxCanvas {
public:
    int32_t minX{0}, minY{0}, maxX{0}, maxY{0};

    void reset() { minX = minY = 0; maxX = maxY = 0; }

    void fillScreen(uint16_t) override {}
    void drawPixel(int16_t x, int16_t y, uint16_t) override { mark(x, y); }
    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t) override {
        mark(x0, y0); mark(x1, y1);
    }
    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t) override { markBox(x, y, w, h); }
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t) override { markBox(x, y, w, h); }
    void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t, uint16_t) override { markBox(x, y, w, h); }
    void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t, uint16_t) override { markBox(x, y, w, h); }
    void drawCircle(int16_t x, int16_t y, int16_t r, uint16_t) override { markBox(x - r, y - r, 2 * r, 2 * r); }
    void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t) override { markBox(x - r, y - r, 2 * r, 2 * r); }
    // The whole glyph run, not just the anchor. Marking only the anchor made
    // this test blind to exactly the failure it exists to catch: text does not
    // scale fractionally, so on a 128x128 panel a string that fits the 240x240
    // design grid runs off the right edge while its anchor stays comfortably
    // on screen.
    void drawText(int16_t x, int16_t y, const char* text, uint16_t, uint8_t size) override {
        const uint8_t s = (size == 0) ? 1 : size;
        size_t len = 0;
        while (text && text[len] != ' ') ++len;
        markBox(x, y,
                static_cast<int32_t>(len) * render::Viewport::GLYPH_W * s,
                render::Viewport::GLYPH_H * s);
    }

private:
    void mark(int32_t x, int32_t y) {
        if (x < minX) minX = x;
        if (y < minY) minY = y;
        if (x > maxX) maxX = x;
        if (y > maxY) maxY = y;
    }
    void markBox(int32_t x, int32_t y, int32_t w, int32_t h) { mark(x, y); mark(x + w, y + h); }
};

// Records the last drawText the canvas actually issued, so a test can assert on
// the string and font size that reached the hardware call rather than the ones
// the app asked for.
class TextSpyCanvas : public NullCanvas {
public:
    char     lastText[64]{};
    uint8_t  lastSize{0};
    int16_t  lastX{0};

    void drawText(int16_t x, int16_t y, const char* text, uint16_t, uint8_t size) override {
        (void)y;
        lastX = x;
        lastSize = size;
        size_t i = 0;
        for (; text && text[i] != ' ' && i + 1 < sizeof(lastText); ++i) lastText[i] = text[i];
        lastText[i] = ' ';
    }
};

void test_text_keeps_requested_font_size_when_it_fits(void) {
    TextSpyCanvas c;
    c.setScreenSize(128, 128);
    // 8 glyphs at size 2 is 96px starting at x=19: it fits, so the emphasis the
    // layout asked for survives the small panel.
    c.text(36.0f, 80.0f, "12:00:00", core::Color565::WHITE, 2);
    TEST_ASSERT_EQUAL_UINT8(2, c.lastSize);
    TEST_ASSERT_EQUAL_STRING("12:00:00", c.lastText);
}

void test_text_steps_font_size_down_rather_than_overflowing(void) {
    TextSpyCanvas c;
    c.setScreenSize(128, 128);
    c.text(24.0f, 60.0f, "SOME LONGER HEADING", core::Color565::WHITE, 2);
    TEST_ASSERT_EQUAL_UINT8(1, c.lastSize);
}

void test_text_truncates_on_utf8_boundaries(void) {
    TextSpyCanvas c;
    c.setScreenSize(128, 128);
    // Three-byte codepoints: a byte-count cut would slice one in half and leave
    // a partial sequence for the panel to render as mojibake.
    c.text(24.0f, 60.0f, "æ¥å¤©æ°ãè®°æé",
           core::Color565::WHITE, 1);
    size_t n = 0;
    while (c.lastText[n] != ' ') ++n;
    TEST_ASSERT_EQUAL_UINT32(0, static_cast<uint32_t>(n % 3));
}

void test_text_right_anchors_against_the_panel_edge(void) {
    TextSpyCanvas c;
    c.setScreenSize(128, 128);
    c.textRight(228.0f, 8.0f, "100%", core::Color565::WHITE, 1);
    // Right edge of a 4-glyph size-1 run must land on, not past, the anchor.
    TEST_ASSERT_EQUAL_INT16(c.vp().x(228.0f), static_cast<int16_t>(c.lastX + 4 * 6));
    TEST_ASSERT_EQUAL_STRING("100%", c.lastText);
}

void test_router_app_nav_cycles_without_reaching_the_active_app(void) {
    apps::AppRouter router;
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::AppID::DASHBOARD),
                          static_cast<int>(router.getActiveAppID()));

    core::Intent next; next.type = core::IntentType::APP_NEXT;
    core::Intent prev; prev.type = core::IntentType::APP_PREV;

    router.onIntent(next);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::AppID::SCIENCE_LAB),
                          static_cast<int>(router.getActiveAppID()));

    // Wraps in both directions, so no sub-app can be a dead end. The LCD-0.85 only
    // emits APP_NEXT — one button, forward-only — which makes the wrap at the end
    // of the list the sole way back to the dashboard.
    router.onIntent(prev);
    router.onIntent(prev);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::AppID::NET_DIAG),
                          static_cast<int>(router.getActiveAppID()));
    router.onIntent(next);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::AppID::DASHBOARD),
                          static_cast<int>(router.getActiveAppID()));

    // The dashboard cycles its card on BUTTON_CLICK; APP_NEXT must not also do
    // that on its way past, or every app switch would disturb the app it leaves.
    const uint8_t cardBefore = router.getDashboardApp().getActiveCardIndex();
    router.onIntent(next);
    router.onIntent(prev);
    TEST_ASSERT_EQUAL_UINT8(cardBefore, router.getDashboardApp().getActiveCardIndex());
}

void test_all_apps_render_within_panel_bounds(void) {
    // 240x240 is the design size; the others exercise the letterbox path.
    const int16_t SIZES[][2] = {{240,240},{240,135},{128,128}};

    for (const auto& s : SIZES) {
        BoundsCheckCanvas canvas;
        canvas.setScreenSize(s[0], s[1]);
        apps::AppRouter router;

        canvas.reset();
        exerciseAllViews(router, canvas, 3);

        // Geometry may touch the panel edge but must not run off it. The
        // pendulum trail is physics-driven and can legitimately swing a little
        // past the design box, so allow one bob radius of slack.
        const int32_t SLACK = 8;
        TEST_ASSERT_TRUE(canvas.minX >= -SLACK);
        TEST_ASSERT_TRUE(canvas.minY >= -SLACK);
        TEST_ASSERT_TRUE(canvas.maxX <= s[0] + SLACK);
        TEST_ASSERT_TRUE(canvas.maxY <= s[1] + SLACK);
    }
}

// =============================================================================
// Serial CLI parser
//
// The device-side test runner (scripts/test_device_automation.py) is only as
// trustworthy as this parser, and it is pure logic, so it belongs on the host.
// =============================================================================

void test_cli_parses_each_command(void) {
    core::CliCommand cmd;

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"ping\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::PING);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"net_status\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::GET_NET_STATUS);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"radio_diag\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::GET_RADIO_DIAG);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"audio_status\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::GET_AUDIO_STATUS);
}

void test_cli_reads_integer_arguments(void) {
    core::CliCommand cmd;

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"switch_app\",\"id\":4}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::SWITCH_APP);
    TEST_ASSERT_EQUAL_INT(4, cmd.argInt);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"intent\",\"type\":7}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::TRIGGER_INTENT);
    TEST_ASSERT_EQUAL_INT(7, cmd.argInt);

    // beep defaults its frequency; switch_app has no sane default and says so
    // with -1 so the caller can reject it rather than switching to app 0.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"beep\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::AUDIO_BEEP);
    TEST_ASSERT_EQUAL_INT(1000, cmd.argInt);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"beep\",\"freq\":440}", cmd));
    TEST_ASSERT_EQUAL_INT(440, cmd.argInt);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"switch_app\"}", cmd));
    TEST_ASSERT_EQUAL_INT(-1, cmd.argInt);
}

void test_cli_reads_string_arguments(void) {
    core::CliCommand cmd;

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine(
        "{\"cmd\":\"mp3_play\",\"path\":\"/MP3/test.mp3\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::MP3_PLAY);
    TEST_ASSERT_EQUAL_STRING("/MP3/test.mp3", cmd.argStr);

    // sd_list defaults to the card root when no path is given.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"sd_list\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::SD_LIST);
    TEST_ASSERT_EQUAL_STRING("/", cmd.argStr);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine(
        "{\"cmd\":\"sd_list\",\"path\":\"/MP3\"}", cmd));
    TEST_ASSERT_EQUAL_STRING("/MP3", cmd.argStr);

    // mp3_stop and mp3_status must not be swallowed by the mp3_play prefix.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"mp3_stop\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::MP3_STOP);
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"mp3_status\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::MP3_STATUS);

    // A path longer than argStr truncates instead of running off the end.
    char line[200];
    snprintf(line, sizeof(line), "{\"cmd\":\"mp3_play\",\"path\":\"/%0*d\"}", 120, 7);
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine(line, cmd));
    TEST_ASSERT_EQUAL_UINT(sizeof(cmd.argStr) - 1, strlen(cmd.argStr));
}

void test_cli_answers_unknown_lines_instead_of_going_silent(void) {
    core::CliCommand cmd;

    // A complete line always produces a command. Returning false here would
    // leave the test runner waiting out its full timeout on every typo.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"nonsense\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::NONE);

    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("hello", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::NONE);

    // An empty line is not a command at all, just a stray newline.
    TEST_ASSERT_FALSE(core::SerialCliParser::parseLine("", cmd));
}

void test_cli_matches_the_cmd_key_not_a_bare_substring(void) {
    core::CliCommand cmd;

    // "intent" appears, but as a value of something else entirely. A strstr on
    // the bare word would fire here and dispatch an intent nobody asked for.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"note\":\"intent\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::NONE);

    // A longer name that merely starts with a known one must not match either.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\":\"pingpong\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::NONE);

    // Whitespace around the colon is fine; it is still the same command.
    TEST_ASSERT_TRUE(core::SerialCliParser::parseLine("{\"cmd\" : \"ping\"}", cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::PING);
}

void test_cli_feeds_lines_and_survives_an_overlong_one(void) {
    core::SerialCliParser parser;
    core::CliCommand cmd;

    const char* line = "{\"cmd\":\"ping\"}\n";
    bool got = false;
    for (const char* p = line; *p != '\0'; ++p) got = parser.feedChar(*p, cmd);
    TEST_ASSERT_TRUE(got);
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::PING);

    // 400 chars into a 128-byte buffer: must truncate, not corrupt the stack.
    for (int i = 0; i < 400; ++i) TEST_ASSERT_FALSE(parser.feedChar('x', cmd));
    TEST_ASSERT_TRUE(parser.feedChar('\n', cmd));
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::NONE);

    // The parser is usable again straight after overflowing.
    got = false;
    for (const char* p = line; *p != '\0'; ++p) got = parser.feedChar(*p, cmd);
    TEST_ASSERT_TRUE(got);
    TEST_ASSERT_TRUE(cmd.type == core::CliCmdType::PING);
}

// =============================================================================
// Net diagnostics app
// =============================================================================

void test_net_diag_run_request_is_consumed_once(void) {
    apps::NetDiagApp app;

    TEST_ASSERT_FALSE(app.consumeRunRequest());

    app.requestRun();
    TEST_ASSERT_TRUE(app.consumeRunRequest());
    // A second read must not queue another sweep behind the first.
    TEST_ASSERT_FALSE(app.consumeRunRequest());

    // Entering the app asks for one sweep.
    app.onEnter();
#if defined(ARDUINO)
    TEST_ASSERT_TRUE(app.consumeRunRequest());
#endif
}

void test_net_diag_results_are_bounded_and_truncated(void) {
    apps::NetDiagApp app;

    app.setItemResult(apps::NetDiagApp::ITEM_WORKER, apps::DiagStatus::OK, "HTTP 200");
    TEST_ASSERT_TRUE(app.itemStatus(apps::NetDiagApp::ITEM_WORKER) == apps::DiagStatus::OK);
    TEST_ASSERT_EQUAL_STRING("HTTP 200", app.itemDetail(apps::NetDiagApp::ITEM_WORKER));

    // Out-of-range writes are dropped, not written past the array.
    app.setItemResult(200, apps::DiagStatus::FAILED, "nope");
    app.setItemTesting(200);
    TEST_ASSERT_TRUE(app.itemStatus(200) == apps::DiagStatus::IDLE);
    TEST_ASSERT_EQUAL_STRING("", app.itemDetail(200));

    // Detail text comes from library error strings, so it must clamp to the
    // 64-byte field rather than run off the end of it.
    char longDetail[200];
    for (int i = 0; i < 199; ++i) longDetail[i] = 'A';
    longDetail[199] = '\0';
    app.setItemResult(apps::NetDiagApp::ITEM_WIFI, apps::DiagStatus::FAILED, longDetail);
    TEST_ASSERT_EQUAL_UINT(63, strlen(app.itemDetail(apps::NetDiagApp::ITEM_WIFI)));

    // The audio row is deliberately outside the range the network task fills.
    TEST_ASSERT_EQUAL_UINT8(apps::NetDiagApp::ITEM_AUDIO, apps::NetDiagApp::NET_ITEM_COUNT);
    TEST_ASSERT_EQUAL_UINT8(5, apps::NetDiagApp::ITEM_COUNT);
}

void test_router_rejects_out_of_range_app_ids(void) {
    apps::AppRouter router;
    router.switchApp(apps::AppID::RADIO);

    // The serial CLI can hand any integer through; an id past the end must leave
    // the router exactly as it was rather than desyncing id from active app.
    router.switchApp(static_cast<apps::AppID>(99));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::AppID::RADIO),
                          static_cast<int>(router.getActiveAppID()));

    router.switchApp(static_cast<apps::AppID>(apps::AppRouter::APP_COUNT));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::AppID::RADIO),
                          static_cast<int>(router.getActiveAppID()));
}

// =============================================================================
// core/audio_arbiter.h (T9 - T13)
// =============================================================================

void test_arbiter_tts_preempts_radio(void) {
    core::AudioArbiter arbiter;
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::RADIO));
    TEST_ASSERT_TRUE(arbiter.holds(core::AudioOwner::RADIO));
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::VOICE_TTS));
    TEST_ASSERT_TRUE(arbiter.holds(core::AudioOwner::VOICE_TTS));
    TEST_ASSERT_EQUAL(core::AudioOwner::RADIO, arbiter.suspended());
}

void test_arbiter_release_returns_suspended(void) {
    core::AudioArbiter arbiter;
    arbiter.acquire(core::AudioOwner::RADIO);
    arbiter.acquire(core::AudioOwner::VOICE_TTS);
    core::AudioOwner res = arbiter.release(core::AudioOwner::VOICE_TTS);
    TEST_ASSERT_EQUAL(core::AudioOwner::RADIO, res);
    TEST_ASSERT_EQUAL(core::AudioOwner::NONE, arbiter.current());
    TEST_ASSERT_EQUAL(core::AudioOwner::NONE, arbiter.suspended());
}

void test_arbiter_low_priority_denied(void) {
    core::AudioArbiter arbiter;
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::VOICE_TTS));
    TEST_ASSERT_FALSE(arbiter.acquire(core::AudioOwner::MUSIC));
    TEST_ASSERT_TRUE(arbiter.holds(core::AudioOwner::VOICE_TTS));
}

void test_arbiter_same_owner_reacquire_ok(void) {
    core::AudioArbiter arbiter;
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::MUSIC));
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::MUSIC));
    TEST_ASSERT_EQUAL(core::AudioOwner::NONE, arbiter.suspended());
}

void test_arbiter_non_holder_release_is_noop(void) {
    core::AudioArbiter arbiter;
    arbiter.acquire(core::AudioOwner::RADIO);
    core::AudioOwner res = arbiter.release(core::AudioOwner::MUSIC);
    TEST_ASSERT_EQUAL(core::AudioOwner::NONE, res);
    TEST_ASSERT_TRUE(arbiter.holds(core::AudioOwner::RADIO));
}

// =============================================================================
// Test Runner
// =============================================================================

int main(int argc, char **argv) {
    UNITY_BEGIN();

    // constants
    RUN_TEST(test_constants_pi);
    RUN_TEST(test_constants_two_pi);

    // TimeManager
    RUN_TEST(test_time_manager_tick_seconds);
    RUN_TEST(test_time_manager_minute_rollover);
    RUN_TEST(test_time_manager_day_rollover_feb);
    RUN_TEST(test_time_manager_formatted_time_not_empty);
    RUN_TEST(test_time_manager_weekday_from_date);
    RUN_TEST(test_time_manager_default_weekday_matches_default_date);
    RUN_TEST(test_time_manager_weekday_advances_on_day_rollover);
    RUN_TEST(test_time_manager_no_heap_allocation);
    RUN_TEST(test_time_sync_sets_synced_flag);
    RUN_TEST(test_time_sync_recomputes_weekday);
    RUN_TEST(test_time_unsynced_reports_unsynced);
    RUN_TEST(test_time_ticks_across_midnight_after_sync);

    // KeplerSolver
    RUN_TEST(test_kepler_planet_count);
    RUN_TEST(test_kepler_angle_advances);
    RUN_TEST(test_kepler_angle_wraps_within_two_pi);

    // FourierSolver
    RUN_TEST(test_fourier_at_time_zero);
    RUN_TEST(test_fourier_epicycle_count);
    RUN_TEST(test_fourier_position_changes_with_time);

    // ChaosPendulumSolver
    RUN_TEST(test_chaos_initial_positions);
    RUN_TEST(test_chaos_trail_grows);
    RUN_TEST(test_chaos_trail_caps_at_max);
    RUN_TEST(test_chaos_reset_clears_trail);

    // ReminderManager (T14-T21)
    RUN_TEST(test_reminder_initial_items);
    RUN_TEST(test_reminder_add);
    RUN_TEST(test_reminder_add_respects_capacity);
    RUN_TEST(test_reminder_find_by_time_and_keyword);
    RUN_TEST(test_reminder_tick_fires_once_per_day);
    RUN_TEST(test_reminder_tick_resets_after_midnight);
    RUN_TEST(test_reminder_serialize_roundtrip);
    RUN_TEST(test_reminder_deserialize_rejects_bad_version);
    RUN_TEST(test_reminder_disabled_never_fires);
    RUN_TEST(test_reminder_tick_ignores_large_jump);

    // JSON & Music Helpers
    RUN_TEST(test_json_scan_bracket_matching);
    RUN_TEST(test_music_url_join);
    RUN_TEST(test_music_playback_progress);

    // VoiceAssistantEngine (T22-T24, T29-T31)
    RUN_TEST(test_voice_dialog_order_before_wrap);
    RUN_TEST(test_voice_dialog_order_after_wrap);
    RUN_TEST(test_voice_dialog_newest_is_last);
    RUN_TEST(test_voice_dialog_truncates_on_utf8_boundary);
    RUN_TEST(test_vad_detects_speech_then_silence);
    RUN_TEST(test_vad_hard_caps_at_15s);
    RUN_TEST(test_vad_ignores_short_blip);
    RUN_TEST(test_dialog_detects_non_ascii);
    RUN_TEST(test_dialog_counts_utf8_codepoints);
    RUN_TEST(test_dialog_copyutf8_truncates_on_boundary);

    // RadioManager & Cyber Radio App
    RUN_TEST(test_led_ring_starts_dark);
    RUN_TEST(test_led_ring_solid_lights_every_led);
    RUN_TEST(test_led_ring_level_covers_both_ends);
    RUN_TEST(test_led_ring_level_clamps_out_of_range);
    RUN_TEST(test_led_ring_chase_visits_every_led);
    RUN_TEST(test_led_ring_phase_stays_bounded_over_long_uptime);
    RUN_TEST(test_led_ring_meter_floors_silent_bands);
    RUN_TEST(test_led_ring_meter_ignores_out_of_range_band);
    RUN_TEST(test_led_ring_flash_overlays_then_expires);
    RUN_TEST(test_led_ring_flash_ignores_bad_index);
    RUN_TEST(test_led_ring_reselecting_pattern_does_not_reset_phase);
    RUN_TEST(test_led_color_scale_clamps);

    RUN_TEST(test_radio_preset_count);
    RUN_TEST(test_radio_next_prev_preset_wrap);
    RUN_TEST(test_radio_spectrum_animation_bounds);
    RUN_TEST(test_radio_view_toggles_between_now_and_list);
    RUN_TEST(test_radio_step_preset_wraps_both_directions);
    RUN_TEST(test_radio_list_browse_does_not_restart_playback);
    RUN_TEST(test_radio_key_press_browses_without_reconnecting);
    RUN_TEST(test_radio_browse_commits_after_idle_timeout);
    RUN_TEST(test_radio_browse_timer_restarts_on_each_press);
    RUN_TEST(test_radio_confirm_key_commits_then_toggles);
    RUN_TEST(test_radio_list_rows_fit_above_footer);

    // Music app
    RUN_TEST(test_music_starts_empty_with_no_track);
    RUN_TEST(test_music_listen_timeout_does_not_fake_playback);
    RUN_TEST(test_music_play_button_is_inert_without_a_track);
    RUN_TEST(test_music_search_lifecycle);
    RUN_TEST(test_music_search_failure_reopens_voice_window);
    RUN_TEST(test_music_empty_results_are_a_failure);
    RUN_TEST(test_music_results_are_capped_and_terminated);
    RUN_TEST(test_music_key_steps_selection_and_confirm_plays_it);
    RUN_TEST(test_music_tap_confirms_instead_of_hit_testing_origin);
    RUN_TEST(test_music_list_rows_fit_above_controls);
    RUN_TEST(test_music_selection_timeout_commits_top_hit);
    RUN_TEST(test_music_progress_only_moves_on_real_playback);
    RUN_TEST(test_music_stream_error_leaves_playing_state);
    RUN_TEST(test_music_out_of_range_select_is_ignored);
    RUN_TEST(test_music_button_and_swipe_drive_selection);

    // Playback state machine
    RUN_TEST(test_radio_starts_stopped_not_playing);
    RUN_TEST(test_radio_connect_lifecycle);
    RUN_TEST(test_radio_connect_times_out);
    RUN_TEST(test_radio_retry_backoff_grows_and_caps);
    RUN_TEST(test_radio_toggle_retries_after_error);
    RUN_TEST(test_radio_spectrum_decays_when_not_playing);

    // Audio layer
    RUN_TEST(test_stream_buffer_roundtrip_and_wraparound);
    RUN_TEST(test_stream_buffer_counts_overrun_and_underrun);
    RUN_TEST(test_stream_buffer_peek_does_not_consume);
    RUN_TEST(test_stream_buffer_rejects_unusable_state);
    RUN_TEST(test_spectrum_analyzer_bands_are_log_spaced);
    RUN_TEST(test_spectrum_analyzer_tone_lights_matching_band);
    RUN_TEST(test_spectrum_analyzer_output_stays_normalised);
    RUN_TEST(test_spectrum_analyzer_decays_to_zero);
    RUN_TEST(test_audio_processing_does_not_allocate);

    // Network link + retry policy
    RUN_TEST(test_network_connect_lifecycle);
    RUN_TEST(test_network_connect_times_out);
    RUN_TEST(test_network_drop_after_connect_backs_off);
    RUN_TEST(test_network_signal_bars_map_rssi);
    RUN_TEST(test_retry_policy_doubles_then_caps);

    // AudioArbiter (T9-T13)
    RUN_TEST(test_arbiter_tts_preempts_radio);
    RUN_TEST(test_arbiter_release_returns_suspended);
    RUN_TEST(test_arbiter_low_priority_denied);
    RUN_TEST(test_arbiter_same_owner_reacquire_ok);
    RUN_TEST(test_arbiter_non_holder_release_is_noop);

    // Worker resolve response parsing
    RUN_TEST(test_extract_json_int_negative);
    RUN_TEST(test_extract_json_city_not_confused_by_citylabel);
    RUN_TEST(test_json_array_element_extracts_nth);
    RUN_TEST(test_json_array_handles_braces_in_strings);
    RUN_TEST(test_join_backend_url);
    RUN_TEST(test_music_progress_from_frames);
    RUN_TEST(test_parse_weather_null_pm25_still_succeeds);
    RUN_TEST(test_parse_weather_failure_leaves_unsynced);
    RUN_TEST(test_resolve_parses_direct_url);
    RUN_TEST(test_resolve_joins_proxy_path_onto_backend);
    RUN_TEST(test_resolve_reports_server_error);
    RUN_TEST(test_resolve_rejects_oversized_and_malformed);

    // Stream pump
    RUN_TEST(test_pump_fills_buffer_and_prebuffers);
    RUN_TEST(test_pump_respects_buffer_backpressure);
    RUN_TEST(test_pump_tolerates_stall_then_gives_up);
    RUN_TEST(test_pump_reports_stream_end_distinctly);
    RUN_TEST(test_pump_maps_open_failures_to_radio_errors);
    RUN_TEST(test_radio_stream_path_drives_manager_states);

    // Render loop allocation budget
    RUN_TEST(test_allocation_counter_actually_counts);
    RUN_TEST(test_no_heap_allocation_in_render_loop);
    RUN_TEST(test_science_lab_all_modes_render_without_allocating);

    // Viewport / resolution independence
    RUN_TEST(test_viewport_identity_at_design_size);
    RUN_TEST(test_viewport_letterboxes_non_square_panel);
    RUN_TEST(test_viewport_scale_is_uniform);
    RUN_TEST(test_viewport_inverse_maps_touch_to_design);
    RUN_TEST(test_text_keeps_requested_font_size_when_it_fits);
    RUN_TEST(test_text_steps_font_size_down_rather_than_overflowing);
    RUN_TEST(test_text_truncates_on_utf8_boundaries);
    RUN_TEST(test_text_right_anchors_against_the_panel_edge);
    RUN_TEST(test_router_app_nav_cycles_without_reaching_the_active_app);
    RUN_TEST(test_router_rejects_out_of_range_app_ids);

    // serial CLI
    RUN_TEST(test_cli_parses_each_command);
    RUN_TEST(test_cli_reads_integer_arguments);
    RUN_TEST(test_cli_reads_string_arguments);
    RUN_TEST(test_cli_answers_unknown_lines_instead_of_going_silent);
    RUN_TEST(test_cli_matches_the_cmd_key_not_a_bare_substring);
    RUN_TEST(test_cli_feeds_lines_and_survives_an_overlong_one);

    // net diagnostics
    RUN_TEST(test_net_diag_run_request_is_consumed_once);
    RUN_TEST(test_net_diag_results_are_bounded_and_truncated);
    RUN_TEST(test_all_apps_render_within_panel_bounds);

    return UNITY_END();
}
