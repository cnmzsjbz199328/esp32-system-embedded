// Layout probe — renders every sub-app view at a given panel size on the host
// and reports which draws leave the panel or land on top of each other.
//
// Why this exists: `pio run -e native` builds a CLI that prints four lines and
// exits, and simulator/index.html is a separate JavaScript reimplementation of
// the UI that hardcodes 240x240 and never executes render::Viewport or any
// sub-app's onRender(). Neither one can tell you what the C++ layout actually
// does on a 128x128 panel. This does, because it drives the real onRender().
//
//   pio run -e probe && .pio/build/probe/program 128 128
//
// Text is the interesting case. drawText takes an integer font multiplier, so
// glyphs cannot scale fractionally: at 128x128 geometry shrinks by 0.533 while
// every glyph stays 6x8 px per size unit, and strings that fit comfortably on
// the 240x240 design grid run off the edge.
//
// There are THREE failure modes here, and only reporting the first two is worse
// than useless — it hands you a clean bill of health for a panel that visibly
// garbles text:
//
//   1. overflow    — a string runs past the panel edge
//   2. truncation  — GfxCanvas cut a string to keep it on the panel
//   3. COLLISION   — two strings that both fit land on the same pixels
//
// (3) is the one that bit this project. Clipping is per-string and blind to
// what was already painted, so a header badge and a right-aligned affordance
// can each "fit" and still render as one unreadable smear. Collisions are
// checked per frame, using fillScreen() (every app opens its frame with
// drawCyberBackground) as the frame boundary.

#include "apps/app_router.h"
#include "core/music_track.h"
#include "render/gfx_canvas.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// LovyanGFX's and M5GFX's default font are both a 6x8 cell per size unit
// (5x7 glyph plus one column/row of spacing), so this matches what the panel
// will actually paint.
constexpr int GLYPH_W = 6;
constexpr int GLYPH_H = 8;

struct TextHit {
    std::string text;
    int x, y, w, h, size;
    int overflowRight, overflowBottom, overflowLeft, overflowTop;
};

struct Truncation {
    std::string app, text;
    size_t shown;
};

// Two strings painted in the same frame whose glyph boxes intersect.
struct Collision {
    std::string app, a, b;
    int overlapW, overlapH;
    int ax, ay, bx, by;
};

class ProbeCanvas : public render::GfxCanvas {
public:
    ProbeCanvas(int w, int h) : m_w(w), m_h(h), m_fb(static_cast<size_t>(w) * h, 0) {}

    void beginApp(const char* name) { endFrame(); m_app = name; }

    // Every app opens its frame with drawCyberBackground(), which fills the
    // screen. That makes this the one reliable frame boundary available without
    // teaching AppRouter about the probe.
    void fillScreen(uint16_t c) override {
        endFrame();
        std::fill(m_fb.begin(), m_fb.end(), c);
    }

    void drawPixel(int16_t x, int16_t y, uint16_t c) override { put(x, y, c); }

    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t c) override {
        int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
        int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            put(x0, y0, c);
            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 = static_cast<int16_t>(x0 + sx); }
            if (e2 <= dx) { err += dx; y0 = static_cast<int16_t>(y0 + sy); }
        }
    }

    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override {
        drawLine(x, y, static_cast<int16_t>(x + w - 1), y, c);
        drawLine(x, static_cast<int16_t>(y + h - 1), static_cast<int16_t>(x + w - 1), static_cast<int16_t>(y + h - 1), c);
        drawLine(x, y, x, static_cast<int16_t>(y + h - 1), c);
        drawLine(static_cast<int16_t>(x + w - 1), y, static_cast<int16_t>(x + w - 1), static_cast<int16_t>(y + h - 1), c);
    }

    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override {
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i) put(x + i, y + j, c);
    }

    void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t, uint16_t c) override { drawRect(x, y, w, h, c); }
    void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t, uint16_t c) override { fillRect(x, y, w, h, c); }

    void drawCircle(int16_t cx, int16_t cy, int16_t r, uint16_t c) override {
        int x = r, y = 0, err = 1 - r;
        while (x >= y) {
            const int pts[8][2] = {{x,y},{y,x},{-y,x},{-x,y},{-x,-y},{-y,-x},{y,-x},{x,-y}};
            for (auto& p : pts) put(cx + p[0], cy + p[1], c);
            ++y;
            if (err < 0) err += 2 * y + 1;
            else { --x; err += 2 * (y - x) + 1; }
        }
    }

    void fillCircle(int16_t cx, int16_t cy, int16_t r, uint16_t c) override {
        for (int j = -r; j <= r; ++j)
            for (int i = -r; i <= r; ++i)
                if (i * i + j * j <= r * r) put(cx + i, cy + j, c);
    }

    // Glyphs are painted as filled cells rather than real letterforms: the
    // question this tool answers is where text lands and how much room it takes,
    // and a faithful bitmap font would only add a data table to maintain.
    void drawText(int16_t x, int16_t y, const char* text, uint16_t c, uint8_t size) override {
        if (!text) return;
        const int len = static_cast<int>(std::strlen(text));
        if (len == 0) return;
        const int s = (size == 0) ? 1 : size;
        const int w = len * GLYPH_W * s;
        const int h = GLYPH_H * s;

        for (int i = 0; i < len; ++i) {
            const int gx = x + i * GLYPH_W * s;
            fillRect(static_cast<int16_t>(gx), y,
                     static_cast<int16_t>(GLYPH_W * s - 1), static_cast<int16_t>(h - 1), c);
        }

        TextHit hit{text, x, y, w, h, s,
                    std::max(0, x + w - m_w), std::max(0, y + h - m_h),
                    std::max(0, -x), std::max(0, -y)};
        if (hit.overflowRight || hit.overflowBottom || hit.overflowLeft || hit.overflowTop) {
            record(hit);
        }
        m_frame.push_back(hit);
    }

    // Runs the collision pass over the strings painted since the last boundary.
    // Public so main() can close the final frame, which no fillScreen follows.
    void endFrame() {
        for (size_t i = 0; i < m_frame.size(); ++i) {
            for (size_t j = i + 1; j < m_frame.size(); ++j) {
                const TextHit& a = m_frame[i];
                const TextHit& b = m_frame[j];
                const int ox = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
                const int oy = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
                if (ox > 0 && oy > 0) {
                    recordCollision(Collision{m_app, a.text, b.text, ox, oy, a.x, a.y, b.x, b.y});
                }
            }
        }
        m_frame.clear();
    }

    const std::vector<std::pair<std::string, TextHit>>& hits() const { return m_hits; }
    const std::vector<Truncation>& truncations() const { return m_trunc; }
    const std::vector<Collision>& collisions() const { return m_collisions; }

    bool writePPM(const char* path) const {
        FILE* f = std::fopen(path, "wb");
        if (!f) return false;
        std::fprintf(f, "P6\n%d %d\n255\n", m_w, m_h);
        for (uint16_t px : m_fb) {
            const unsigned char rgb[3] = {
                static_cast<unsigned char>(((px >> 11) & 0x1F) * 255 / 31),
                static_cast<unsigned char>(((px >> 5) & 0x3F) * 255 / 63),
                static_cast<unsigned char>((px & 0x1F) * 255 / 31)
            };
            std::fwrite(rgb, 1, 3, f);
        }
        std::fclose(f);
        return true;
    }

protected:
    // GfxCanvas cut a label to keep it on the panel. Clipping is the safety net;
    // this list is the actual work item.
    void onTextTruncated(const char* full, size_t shownChars) override {
        for (auto& t : m_trunc) {
            if (t.app == m_app && t.text == full) {
                if (shownChars < t.shown) t.shown = shownChars;
                return;
            }
        }
        m_trunc.push_back(Truncation{m_app, full, shownChars});
    }

private:
    void put(int x, int y, uint16_t c) {
        if (x < 0 || y < 0 || x >= m_w || y >= m_h) return;
        m_fb[static_cast<size_t>(y) * m_w + x] = c;
    }

    // One row per distinct string, keeping the worst offender: these render
    // every frame, and 60 identical rows would bury the other findings.
    void record(const TextHit& hit) {
        const std::string key = m_app + "|" + hit.text;
        for (auto& e : m_hits) {
            if (e.first == key) {
                if (hit.overflowRight + hit.overflowBottom >
                    e.second.overflowRight + e.second.overflowBottom) e.second = hit;
                return;
            }
        }
        m_hits.emplace_back(key, hit);
    }

    // One row per distinct pair, for the same reason as record(): a collision in
    // a static header repeats on all 96 frames of that app's sweep.
    void recordCollision(const Collision& c) {
        const std::string key = c.app + "|" + c.a + "|" + c.b;
        for (const auto& k : m_collisionKeys) {
            if (k == key) return;
        }
        m_collisionKeys.push_back(key);
        m_collisions.push_back(c);
    }

    int m_w, m_h;
    std::vector<uint16_t> m_fb;
    std::string m_app{"?"};
    std::vector<std::pair<std::string, TextHit>> m_hits;
    std::vector<Truncation> m_trunc;
    std::vector<TextHit> m_frame;          // strings painted in the current frame
    std::vector<Collision> m_collisions;
    std::vector<std::string> m_collisionKeys;
};

const char* appName(apps::AppID id) {
    switch (id) {
        case apps::AppID::DASHBOARD:       return "dashboard";
        case apps::AppID::SCIENCE_LAB:     return "science";
        case apps::AppID::REMINDER:        return "reminder";
        case apps::AppID::VOICE_ASSISTANT: return "voice";
        case apps::AppID::RADIO:           return "radio";
        case apps::AppID::MUSIC:           return "music";
    }
    return "?";
}

} // namespace

int main(int argc, char** argv) {
    const int W = (argc > 1) ? std::atoi(argv[1]) : 128;
    const int H = (argc > 2) ? std::atoi(argv[2]) : 128;
    const char* outDir = (argc > 3) ? argv[3] : nullptr;

    ProbeCanvas canvas(W, H);
    canvas.setScreenSize(static_cast<int16_t>(W), static_cast<int16_t>(H));

    apps::AppRouter router;

    // The music app shows only its voice window until a search returns, so its
    // track list and player views are unreachable without seeded results.
    core::MusicTrackItem seed[core::MUSIC_MAX_RESULTS];
    for (size_t i = 0; i < core::MUSIC_MAX_RESULTS; ++i) {
        // Deliberately long, because the buffers are 32 chars and a real search
        // result will use them: the probe should see the worst case the panel
        // can actually be asked to draw.
        std::snprintf(seed[i].title,  sizeof(seed[i].title),  "Neon Skyline Reverie %d", static_cast<int>(i + 1));
        std::snprintf(seed[i].artist, sizeof(seed[i].artist), "The Long Artist Name %d", static_cast<int>(i + 1));
        seed[i].durationSec = static_cast<uint16_t>(210 + i);
    }

    // Seeding has to happen AFTER switchApp, not once up front: switchApp calls
    // onEnter(), which resets the music app to its voice window and drops the
    // results. Seeding before the sweep therefore probed the same listening
    // screen five times and never drew the track list or the player at all —
    // the two views with the longest strings on them.
    auto seedMusic = [&](apps::AppID id) {
        if (id != apps::AppID::MUSIC) return;
        router.getMusicApp().setSearchResults(seed, core::MUSIC_MAX_RESULTS);
    };

    const apps::AppID ALL[] = {
        apps::AppID::DASHBOARD, apps::AppID::SCIENCE_LAB, apps::AppID::REMINDER,
        apps::AppID::VOICE_ASSISTANT, apps::AppID::RADIO, apps::AppID::MUSIC
    };

    // One advancing intent per pass, not all three per step. The dashboard
    // advances its card on both SWIPE_LEFT and BUTTON_CLICK, so firing them
    // together steps the index by two and never renders an odd-numbered card —
    // which is where the launcher, the longest strings in the app, lives.
    const core::IntentType ADVANCE[] = {
        core::IntentType::SWIPE_LEFT,
        core::IntentType::BUTTON_CLICK,
        core::IntentType::SWIPE_UP,
        core::IntentType::SWIPE_RIGHT
    };

    std::printf("panel %dx%d  (design 240x240, scale %.3f)\n\n",
                W, H, canvas.vp().getScale());

    for (apps::AppID id : ALL) {
        router.switchApp(id);
        seedMusic(id);
        canvas.beginApp(appName(id));
        for (core::IntentType advance : ADVANCE) {
            core::Intent step;
            step.type = advance;
            // Re-seed per pass: a pass that commits a track leaves the app in
            // the player, and the next pass would never see the list again.
            seedMusic(id);
            for (int view = 0; view < 8; ++view) {
                for (int frame = 0; frame < 3; ++frame) {
                    router.onUpdate(0.016f);
                    router.onRender(canvas);
                }
                if (outDir && advance == ADVANCE[0] && view < 5) {
                    char path[256];
                    std::snprintf(path, sizeof(path), "%s/%s_%d.ppm", outDir, appName(id), view);
                    canvas.writePPM(path);
                }
                router.onIntent(step);
            }
        }
    }

    canvas.endFrame(); // close the last frame; no fillScreen follows it

    // Collisions first: they are the failure mode that produces visible garbage
    // on the panel while every other check reports success.
    const auto& coll = canvas.collisions();
    if (!coll.empty()) {
        std::printf("%-11s %-24s %-24s %9s  %s\n", "APP", "TEXT A", "TEXT B", "OVERLAP", "AT");
        for (const auto& c : coll) {
            std::printf("%-11s %-24s %-24s %4dx%-4d  a(%d,%d) b(%d,%d)\n",
                        c.app.c_str(), c.a.c_str(), c.b.c_str(),
                        c.overlapW, c.overlapH, c.ax, c.ay, c.bx, c.by);
        }
        std::printf("\n%d overlapping text pairs.\n\n", static_cast<int>(coll.size()));
    }

    // Truncations next: clipping already stopped these from spilling off the
    // panel, so they are invisible to the overflow table below, but a label the
    // user cannot finish reading is still the layout bug that needs fixing.
    const auto& trunc = canvas.truncations();
    if (!trunc.empty()) {
        std::printf("%-11s %-32s %7s  %s\n", "APP", "TEXT", "SHOWN", "RENDERS AS");
        for (const auto& t : trunc) {
            std::printf("%-11s %-32s %3d/%-3d  \"%s\"\n",
                        t.app.c_str(), t.text.c_str(),
                        static_cast<int>(t.shown), static_cast<int>(t.text.size()),
                        t.text.substr(0, t.shown).c_str());
        }
        std::printf("\n%d labels truncated to fit.\n\n", static_cast<int>(trunc.size()));
    }

    const auto& hits = canvas.hits();
    if (hits.empty()) {
        if (trunc.empty() && coll.empty()) std::printf("all text fits, nothing overlaps.\n");
        return (trunc.empty() && coll.empty()) ? 0 : 1;
    }

    std::printf("%-11s %-30s %5s %5s %4s %5s  %s\n",
                "APP", "TEXT", "X", "Y", "SIZE", "W", "OVERFLOW");
    for (const auto& e : hits) {
        const auto& h = e.second;
        const std::string app = e.first.substr(0, e.first.find('|'));
        std::string over;
        if (h.overflowRight)  over += "right+"  + std::to_string(h.overflowRight)  + " ";
        if (h.overflowBottom) over += "bottom+" + std::to_string(h.overflowBottom) + " ";
        if (h.overflowLeft)   over += "left+"   + std::to_string(h.overflowLeft)   + " ";
        if (h.overflowTop)    over += "top+"    + std::to_string(h.overflowTop)    + " ";
        std::printf("%-11s %-30s %5d %5d %4d %5d  %s\n",
                    app.c_str(), h.text.c_str(), h.x, h.y, h.size, h.w, over.c_str());
    }
    std::printf("\n%d strings overflow the panel.\n", static_cast<int>(hits.size()));
    return 1;
}
