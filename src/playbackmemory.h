#pragma once

#include <cstdlib>
#include <cstring>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace device {
// Recreating libmpv workers can leave hundreds of MiB in separate glibc
// arenas after the last player closes. Limit this process before Qt starts
// worker threads. Keep user overrides and child process environments intact.
inline void configurePlaybackMemory() {
#if defined(__GLIBC__) && defined(M_ARENA_MAX)
    const char *tunables = std::getenv("GLIBC_TUNABLES");
    if (std::getenv("MALLOC_ARENA_MAX") || std::getenv("MALLOC_ARENA_TEST") ||
        (tunables && (std::strstr(tunables, "glibc.malloc.arena_max=") ||
                      std::strstr(tunables, "glibc.malloc.arena_test=")))) return;
    mallopt(M_ARENA_MAX, 2);
#endif
}
} // namespace device
