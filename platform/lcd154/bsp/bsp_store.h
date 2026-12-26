#pragma once

#include <cstddef>
#include <cstdint>

#if defined(ARDUINO)
#include <Preferences.h>

inline bool bsp_store_put(const char* key, const void* data, size_t len) {
    if (!key || !data || len == 0) return false;
    Preferences prefs;
    if (!prefs.begin("sys_app", false)) return false;
    size_t written = prefs.putBytes(key, data, len);
    prefs.end();
    return written == len;
}

inline size_t bsp_store_get(const char* key, void* data, size_t maxLen) {
    if (!key || !data || maxLen == 0) return 0;
    Preferences prefs;
    if (!prefs.begin("sys_app", true)) return 0;
    size_t readLen = prefs.getBytes(key, data, maxLen);
    prefs.end();
    return readLen;
}

inline bool bsp_store_erase(const char* key) {
    if (!key) return false;
    Preferences prefs;
    if (!prefs.begin("sys_app", false)) return false;
    bool res = prefs.remove(key);
    prefs.end();
    return res;
}

#else

inline bool bsp_store_put(const char* key, const void* data, size_t len) {
    (void)key; (void)data; (void)len;
    return true;
}

inline size_t bsp_store_get(const char* key, void* data, size_t maxLen) {
    (void)key; (void)data; (void)maxLen;
    return 0;
}

inline bool bsp_store_erase(const char* key) {
    (void)key;
    return true;
}

#endif
