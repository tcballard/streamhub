#pragma once
#include <mpv/client.h>

// Keep GX6450 on a single-pass 8-bit path. Exercise the same options in arm_decode.
struct MpvOption { const char *name; const char *value; };
// Keep the read-ahead window independent of the rewind budget. Otherwise
// mpv can give most of the unused forward allowance to already-viewed data.
inline constexpr MpvOption cacheOptions[] = {
    {"cache", "yes"},
    {"cache-secs", "45"},
    {"demuxer-donate-buffer", "no"},
};
inline constexpr MpvOption smallArmOptions[] = {
    {"profile", "fast"},
    {"gpu-dumb-mode", "yes"},
    {"fbo-format", "rgba8"},
    {"dither-depth", "no"},
    {"scale", "bilinear"},
    {"dscale", "bilinear"},
    {"cscale", "bilinear"},
    {"framedrop", "vo"},
    {"vd-lavc-threads", "2"},
    {"vd-lavc-fast", "yes"},
    {"vd-lavc-skiploopfilter", "nonref"},
    {"demuxer-max-bytes", "24M"},
    {"demuxer-max-back-bytes", "8M"},
};
