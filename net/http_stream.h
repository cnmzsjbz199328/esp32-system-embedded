#ifndef NET_HTTP_STREAM_H
#define NET_HTTP_STREAM_H

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include "core/weather_data.h"

namespace net {

// Longest URL we will hold. The Worker guarantees anything it hands back for
// direct playback fits in this (MAX_DIRECT_URL_LEN in server/src/index.js);
// anything longer comes back as a short /api/radio/stream proxy path instead.
constexpr size_t MAX_URL_LEN = 512;

enum class HttpResult : uint8_t {
    OK = 0,
    NO_NETWORK,
    BAD_URL,
    CONNECT_FAILED,
    HTTP_ERROR,     // reached the server, got a non-2xx status
    READ_FAILED,
    ENDED           // stream closed cleanly (a podcast episode finishing)
};

// A long-lived HTTP GET whose body is pulled incrementally. Deliberately not a
// fetch-the-whole-body API: a live radio stream has no end, and the whole point
// is to read it a chunk at a time into the ring buffer.
//
// Implementations live in net/net_esp32.h (Arduino) and net/net_null.h (host).
class HttpStream {
public:
    virtual ~HttpStream() = default;

    // Opens the URL and leaves the body ready to read.
    virtual HttpResult open(const char* url) = 0;

    // Pulls up to `len` bytes. Returns bytes read; 0 means "nothing available
    // right now", which for a live stream is normal and not an error. Check
    // `lastResult()` to tell a stall apart from a closed connection.
    virtual size_t read(uint8_t* dst, size_t len) = 0;

    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual HttpResult lastResult() const = 0;

    // Content-Length when the server sent one, 0 for an endless live stream.
    virtual uint32_t contentLength() const { return 0; }
};

// --- Resolver response parsing ---------------------------------------------
// The Worker answers /api/radio/resolve with a small flat JSON object. Rather
// than pull in a JSON library for one known shape, scan for the fields we need.
// Bounded and allocation-free, so it can run on the device as-is.

struct ResolveResult {
    bool     success{false};
    char     url[MAX_URL_LEN]{};
    bool     proxied{false};
    bool     live{false};
    char     error[64]{};
};

namespace detail {

// Finds `"key":"value"` and copies value into out. Returns false if absent or if
// the value would not fit, which the caller must treat as a failure rather than
// silently playing a truncated URL.
inline bool extractJsonString(const char* json, const char* key,
                              char* out, size_t outSize) {
    if (json == nullptr || key == nullptr || out == nullptr || outSize == 0) return false;

    char pattern[40];
    const int written = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (written <= 0 || (size_t)written >= sizeof(pattern)) return false;

    const char* at = strstr(json, pattern);
    if (at == nullptr) return false;

    at += written;
    while (*at == ' ' || *at == ':') ++at;
    if (*at != '"') return false; // null, or not a string value
    ++at;

    size_t n = 0;
    while (*at != '\0' && *at != '"') {
        // Unescape only what the Worker can actually emit in a URL.
        if (*at == '\\' && *(at + 1) != '\0') ++at;
        if (n + 1 >= outSize) return false; // would truncate
        out[n++] = *at++;
    }
    if (*at != '"') return false; // unterminated
    out[n] = '\0';
    return true;
}

inline bool extractJsonBool(const char* json, const char* key, bool& out) {
    if (json == nullptr || key == nullptr) return false;

    char pattern[40];
    const int written = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (written <= 0 || (size_t)written >= sizeof(pattern)) return false;

    const char* at = strstr(json, pattern);
    if (at == nullptr) return false;

    at += written;
    while (*at == ' ' || *at == ':') ++at;
    if (strncmp(at, "true", 4) == 0)  { out = true;  return true; }
    if (strncmp(at, "false", 5) == 0) { out = false; return true; }
    return false;
}

inline bool extractJsonInt(const char* json, const char* key, int32_t& out) {
    if (json == nullptr || key == nullptr) return false;

    char pattern[40];
    const int written = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (written <= 0 || (size_t)written >= sizeof(pattern)) return false;

    const char* at = strstr(json, pattern);
    if (at == nullptr) return false;

    at += written;
    while (*at == ' ' || *at == ':') ++at;
    if (*at == '\0' || *at == 'n') return false; // null or end

    char* endPtr = nullptr;
    long val = strtol(at, &endPtr, 10);
    if (endPtr == at) return false;

    out = static_cast<int32_t>(val);
    return true;
}

} // namespace detail

// Parses Weather JSON from /api/weather endpoint into core::WeatherData
inline bool parseWeatherResponse(const char* json, core::WeatherData& out) {
    if (json == nullptr) return false;

    bool success = false;
    if (!detail::extractJsonBool(json, "success", success) || !success) {
        return false;
    }

    core::WeatherData result{};

    detail::extractJsonString(json, "city", result.city, sizeof(result.city));
    detail::extractJsonString(json, "condition", result.condition, sizeof(result.condition));

    int32_t temp = 0;
    if (detail::extractJsonInt(json, "tempC", temp)) {
        result.tempC = static_cast<int8_t>(temp);
    }

    int32_t hum = 0;
    if (detail::extractJsonInt(json, "humidity", hum)) {
        result.humidity = static_cast<uint8_t>(hum);
    }

    int32_t pm = 0;
    if (detail::extractJsonInt(json, "pm25", pm)) {
        result.pm25 = static_cast<uint16_t>(pm);
    }

    detail::extractJsonString(json, "airQuality", result.airQuality, sizeof(result.airQuality));

    result.synced = true;
    out = result;
    return true;
}

// Parses the Worker's /api/radio/resolve response.
//
// A proxied result comes back as a path rather than an absolute URL, so it is
// joined onto the backend base here — the device must never be handed something
// it cannot pass straight to HttpStream::open().
inline bool parseResolveResponse(const char* json, const char* backendBase,
                                 ResolveResult& out) {
    out = ResolveResult{};
    if (json == nullptr) return false;

    bool success = false;
    if (!detail::extractJsonBool(json, "success", success) || !success) {
        detail::extractJsonString(json, "error", out.error, sizeof(out.error));
        return false;
    }

    char rawUrl[MAX_URL_LEN];
    if (!detail::extractJsonString(json, "url", rawUrl, sizeof(rawUrl))) return false;
    if (rawUrl[0] == '\0') return false;

    detail::extractJsonBool(json, "proxied", out.proxied);
    detail::extractJsonBool(json, "live", out.live);

    if (rawUrl[0] == '/') {
        if (backendBase == nullptr) return false;
        const size_t baseLen = strlen(backendBase);
        const size_t pathLen = strlen(rawUrl);
        if (baseLen + pathLen + 1 > sizeof(out.url)) return false;
        memcpy(out.url, backendBase, baseLen);
        memcpy(out.url + baseLen, rawUrl, pathLen + 1);
    } else {
        const size_t urlLen = strlen(rawUrl);
        if (urlLen + 1 > sizeof(out.url)) return false;
        memcpy(out.url, rawUrl, urlLen + 1);
    }

    out.success = true;
    return true;
}

} // namespace net

#endif // NET_HTTP_STREAM_H
