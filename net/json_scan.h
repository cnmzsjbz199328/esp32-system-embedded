#ifndef NET_JSON_SCAN_H
#define NET_JSON_SCAN_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include "net/http_stream.h"

// Bounded scanning for the one nested shape the device has to read: the `tracks`
// array from /api/music/search. Deliberately not a JSON parser — it does brace
// matching and quote/escape tracking, which is exactly enough for a known schema
// and nothing more.
//
// Everything here is allocation-free and host-testable, so the parsing can be
// pinned down by unit tests instead of by staring at a device serial log.

namespace net {
namespace detail {

// Bounds of the next brace-balanced object at or after `start`.
// `outEnd` points AT the closing brace, so the element is [outBegin, outEnd].
inline bool findJsonObjectBounds(const char* start, const char*& outBegin, const char*& outEnd) {
    if (!start) return false;
    const char* p = strchr(start, '{');
    if (!p) return false;

    outBegin = p;
    int depth = 0;
    bool inQuote = false;

    for (; *p != '\0'; ++p) {
        if (*p == '"' && (p == outBegin || *(p - 1) != '\\')) {
            inQuote = !inQuote;
        } else if (!inQuote) {
            // Braces inside a string ("Hip-Hop {Remix}") must not move the depth,
            // which is why quote state is tracked at all.
            if (*p == '{') depth++;
            else if (*p == '}') {
                depth--;
                if (depth == 0) {
                    outEnd = p;
                    return true;
                }
            }
        }
    }
    return false;
}

// Locates the `index`-th object of the array at `"key":[ ... ]`.
// Returns false once the array runs out, so callers can just walk indices up.
inline bool jsonArrayElement(const char* json, const char* key, size_t index,
                             const char*& outBegin, const char*& outEnd) {
    if (!json || !key) return false;

    char pattern[40];
    const int written = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (written <= 0 || (size_t)written >= sizeof(pattern)) return false;

    const char* at = strstr(json, pattern);
    if (!at) return false;
    at += written;
    while (*at == ' ' || *at == ':') ++at;
    if (*at != '[') return false;

    // Find the array's own closing bracket first, so the element walk below
    // cannot run off into whatever follows the array in the document.
    const char* arrayEnd = nullptr;
    {
        int depth = 0;
        bool inQuote = false;
        for (const char* p = at; *p != '\0'; ++p) {
            if (*p == '"' && (p == at || *(p - 1) != '\\')) inQuote = !inQuote;
            else if (!inQuote) {
                if (*p == '[') depth++;
                else if (*p == ']') { depth--; if (depth == 0) { arrayEnd = p; break; } }
            }
        }
        if (arrayEnd == nullptr) return false; // unterminated array
    }

    const char* cursor = at + 1;
    for (size_t i = 0; ; ++i) {
        const char* b = nullptr;
        const char* e = nullptr;
        if (!findJsonObjectBounds(cursor, b, e)) return false;
        if (b > arrayEnd) return false; // past the end of this array
        if (i == index) { outBegin = b; outEnd = e; return true; }
        cursor = e + 1;
    }
}

// Finds `"key"` strictly inside [begin, end]. Returns the character after the
// key's colon, or nullptr. This is what keeps a field missing from one array
// element from being satisfied by the next element's copy of it.
inline const char* jsonFindKeyIn(const char* begin, const char* end, const char* key) {
    if (!begin || !end || !key || end < begin) return nullptr;

    char pattern[40];
    const int written = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (written <= 0 || (size_t)written >= sizeof(pattern)) return nullptr;
    const size_t patLen = (size_t)written;

    for (const char* p = begin; p + patLen <= end + 1; ++p) {
        if (strncmp(p, pattern, patLen) != 0) continue;
        const char* at = p + patLen;
        while (at <= end && (*at == ' ' || *at == ':')) ++at;
        if (at > end) return nullptr;
        return at;
    }
    return nullptr;
}

// Bounded string extraction. Truncates rather than overflowing; returns false if
// the key is absent within the bounds or its value is not a string.
inline bool extractJsonStringIn(const char* begin, const char* end, const char* key,
                                char* out, size_t outSize) {
    if (!out || outSize == 0) return false;
    out[0] = '\0';

    const char* at = jsonFindKeyIn(begin, end, key);
    if (!at || *at != '"') return false;
    ++at;

    size_t n = 0;
    while (at <= end && *at != '"') {
        if (*at == '\\' && at + 1 <= end) ++at;
        if (n + 1 >= outSize) break; // truncate, do not overflow
        out[n++] = *at++;
    }
    out[n] = '\0';
    return n > 0;
}

inline bool extractJsonIntIn(const char* begin, const char* end, const char* key,
                             int32_t& out) {
    const char* at = jsonFindKeyIn(begin, end, key);
    if (!at) return false;
    if (*at != '-' && (*at < '0' || *at > '9')) return false; // null, or a string
    out = (int32_t)strtol(at, nullptr, 10);
    return true;
}

} // namespace detail

// Joins a Worker-relative path onto the backend base. An already-absolute URL is
// passed through unchanged, so callers do not have to know which they were
// handed — the Worker returns both shapes depending on the endpoint.
inline bool joinBackendUrl(const char* base, const char* pathOrUrl,
                           char* out, size_t outSize) {
    if (!pathOrUrl || !out || outSize == 0) return false;
    out[0] = '\0';
    if (pathOrUrl[0] == '\0') return false;

    if (pathOrUrl[0] != '/') {
        const size_t n = strlen(pathOrUrl);
        if (n + 1 > outSize) return false;
        memcpy(out, pathOrUrl, n + 1);
        return true;
    }

    if (!base) return false;
    const size_t baseLen = strlen(base);
    const size_t pathLen = strlen(pathOrUrl);
    // Truncating a URL is worse than failing: it would silently fetch the wrong
    // thing. Fail and let the caller report it.
    if (baseLen + pathLen + 1 > outSize) return false;
    memcpy(out, base, baseLen);
    memcpy(out + baseLen, pathOrUrl, pathLen + 1);
    return true;
}

// Seconds played, from the decoder's frame count. 1152 samples per frame is the
// MPEG-1 Layer III figure; a zero sample rate means nothing has decoded yet.
inline uint16_t mp3FramesToSeconds(uint32_t frames, uint32_t sampleRate) {
    if (sampleRate == 0) return 0;
    return (uint16_t)((uint64_t)frames * 1152ULL / sampleRate);
}

} // namespace net

#endif // NET_JSON_SCAN_H
