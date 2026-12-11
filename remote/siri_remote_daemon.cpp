// Pure C++ Apple Siri Remote (BLE HID) -> Linux uinput daemon for Stream.
// Supports swipe-to-D-pad (default), optional --pointer mode, short/long Home press,
// hold-Mic voice hook, and --inspect raw HID report dumping.

#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

volatile sig_atomic_t g_running = 1;

void handleSignal(int) { g_running = 0; }

void runDetached(const std::string &cmd) {
    if (cmd.empty())
        return;
    if (fork() == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", cmd.c_str(), nullptr);
        _exit(127);
    }
}

bool isAppleRemote(int fd, std::string &outName) {
    hidraw_devinfo info{};
    if (ioctl(fd, HIDIOCGRAWINFO, &info) < 0)
        return false;
    char name[256] = {};
    if (ioctl(fd, HIDIOCGRAWNAME(sizeof(name)), name) >= 0)
        outName = name;
    const uint16_t vid = static_cast<uint16_t>(info.vendor);
    return (vid == 0x05ac || vid == 0x004c)
           && (outName.find("Siri") != std::string::npos || outName.find("Remote") != std::string::npos);
}

std::string findRemoteHidraw() {
    DIR *dir = opendir("/dev");
    if (!dir)
        return {};
    std::string found;
    while (dirent *ent = readdir(dir)) {
        if (std::strncmp(ent->d_name, "hidraw", 6) != 0)
            continue;
        std::string path = std::string("/dev/") + ent->d_name;
        int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            continue;
        std::string name;
        const bool match = isAppleRemote(fd, name);
        close(fd);
        if (match) {
            std::fprintf(stderr, "stream-siri-remote: attached %s (%s)\n", path.c_str(), name.c_str());
            found = path;
            break;
        }
    }
    closedir(dir);
    return found;
}

int createUinputDevice(bool pointerMode) {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        std::perror("stream-siri-remote: open(/dev/uinput)");
        return -1;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);

    const int keys[] = {
        KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
        KEY_ENTER, KEY_ESC, KEY_SPACE, KEY_PLAYPAUSE,
        KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE,
        KEY_HOMEPAGE, KEY_C, KEY_F,
    };
    for (int k : keys)
        ioctl(fd, UI_SET_KEYBIT, k);

    if (pointerMode) {
        ioctl(fd, UI_SET_EVBIT, EV_REL);
        ioctl(fd, UI_SET_RELBIT, REL_X);
        ioctl(fd, UI_SET_RELBIT, REL_Y);
        ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
    }

    uinput_setup setup{};
    setup.id.bustype = BUS_BLUETOOTH;
    setup.id.vendor = 0x05ac;
    setup.id.product = 0x0266;
    std::snprintf(setup.name, UINPUT_MAX_NAME_SIZE, "Stream Siri Remote");

    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        std::perror("stream-siri-remote: uinput setup");
        close(fd);
        return -1;
    }
    return fd;
}

void emitEvent(int ufd, uint16_t type, uint16_t code, int32_t value) {
    input_event ev{};
    ev.type = type;
    ev.code = code;
    ev.value = value;
    (void)write(ufd, &ev, sizeof(ev));

    input_event syn{};
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    syn.value = 0;
    (void)write(ufd, &syn, sizeof(syn));
}

void tapKey(int ufd, int code) {
    emitEvent(ufd, EV_KEY, static_cast<uint16_t>(code), 1);
    emitEvent(ufd, EV_KEY, static_cast<uint16_t>(code), 0);
}

} // namespace

int main(int argc, char *argv[]) {
    bool inspect = false;
    bool pointerMode = false;
    std::string voiceCmd;
    std::string homeHoldCmd;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--inspect") == 0) {
            inspect = true;
        } else if (std::strcmp(argv[i], "--pointer") == 0) {
            pointerMode = true;
        } else if (std::strcmp(argv[i], "--voice-cmd") == 0 && i + 1 < argc) {
            voiceCmd = argv[++i];
        } else if (std::strcmp(argv[i], "--home-hold-cmd") == 0 && i + 1 < argc) {
            homeHoldCmd = argv[++i];
        }
    }

    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);

    int ufd = inspect ? -1 : createUinputDevice(pointerMode);
    if (!inspect && ufd < 0)
        return 1;

    while (g_running) {
        const std::string path = findRemoteHidraw();
        if (path.empty()) {
            sleep(2);
            continue;
        }

        int hfd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (hfd < 0) {
            sleep(2);
            continue;
        }

        uint8_t prevMask = 0;
        bool homeDown = false;
        bool homeHoldFired = false;
        Clock::time_point homePressedAt{};

        // Touchpad swipe state (for Siri Remote multi-touch reports 0x31 / 0xF1).
        bool touchActive = false;
        int touchStartX = 0, touchStartY = 0;
        int touchPrevX = 0, touchPrevY = 0;
        Clock::time_point lastSwipeAt{};

        while (g_running) {
            pollfd pfd{hfd, POLLIN, 0};
            const int pr = poll(&pfd, 1, 100);
            if (pr < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }

            // Detect 800ms long-press on Home button while held.
            if (!inspect && homeDown && !homeHoldFired) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    Clock::now() - homePressedAt).count();
                if (elapsed >= 800) {
                    homeHoldFired = true;
                    if (!homeHoldCmd.empty())
                        runDetached(homeHoldCmd);
                    else
                        tapKey(ufd, KEY_C); // Summon Stream Control Center
                }
            }

            if (pr == 0)
                continue;
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
                break;

            uint8_t buf[64] = {};
            const ssize_t n = read(hfd, buf, sizeof(buf));
            if (n <= 0) {
                if (errno == EAGAIN)
                    continue;
                break;
            }

            if (inspect) {
                std::printf("report(%zd):", n);
                for (ssize_t i = 0; i < n; ++i)
                    std::printf(" %02x", buf[i]);
                std::printf("\n");
                std::fflush(stdout);
                continue;
            }

            // Button reports (ID 0x01 or 0x02, bitmask in byte 1).
            if (n >= 2 && (buf[0] == 0x01 || buf[0] == 0x02)) {
                const uint8_t mask = buf[1];
                const uint8_t pressed = static_cast<uint8_t>(mask & ~prevMask);
                const uint8_t released = static_cast<uint8_t>(prevMask & ~mask);
                prevMask = mask;

                if (pressed & 0x01) tapKey(ufd, KEY_ESC);        // Menu / Back
                if (pressed & 0x02) {                            // Home / TV button down
                    homeDown = true;
                    homeHoldFired = false;
                    homePressedAt = Clock::now();
                }
                if (released & 0x02) {                           // Home / TV button up
                    if (homeDown && !homeHoldFired)
                        tapKey(ufd, KEY_HOMEPAGE);
                    homeDown = false;
                }
                if (pressed & 0x04) tapKey(ufd, KEY_PLAYPAUSE);  // Play / Pause
                if (pressed & 0x08) tapKey(ufd, KEY_VOLUMEUP);   // Vol +
                if (pressed & 0x10) tapKey(ufd, KEY_VOLUMEDOWN); // Vol -
                if (pressed & 0x20) tapKey(ufd, pointerMode ? BTN_LEFT : KEY_ENTER); // Select / Pad click
                if ((pressed & 0x40) && !voiceCmd.empty())       // Mic hold -> Superwhisper hook
                    runDetached(voiceCmd);
            }
            // Touchpad reports (Apple Siri Remote multi-touch report IDs 0x31 / 0xF1).
            else if (n >= 7 && (buf[0] == 0x31 || buf[0] == 0xF1)) {
                const bool fingerDown = (buf[2] != 0 || buf[3] != 0);
                const int x = static_cast<int8_t>(buf[3]);
                const int y = static_cast<int8_t>(buf[4]);

                if (!fingerDown) {
                    touchActive = false;
                } else if (!touchActive) {
                    touchActive = true;
                    touchStartX = touchPrevX = x;
                    touchStartY = touchPrevY = y;
                } else if (pointerMode) {
                    const int dx = (x - touchPrevX) * 2;
                    const int dy = (y - touchPrevY) * 2;
                    touchPrevX = x;
                    touchPrevY = y;
                    if (dx != 0) emitEvent(ufd, EV_REL, REL_X, dx);
                    if (dy != 0) emitEvent(ufd, EV_REL, REL_Y, dy);
                } else {
                    const int dx = x - touchStartX;
                    const int dy = y - touchStartY;
                    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(
                        Clock::now() - lastSwipeAt).count();
                    constexpr int kSwipeThreshold = 24;
                    if (since >= 180 && (std::abs(dx) >= kSwipeThreshold || std::abs(dy) >= kSwipeThreshold)) {
                        if (std::abs(dx) >= std::abs(dy))
                            tapKey(ufd, dx > 0 ? KEY_RIGHT : KEY_LEFT);
                        else
                            tapKey(ufd, dy > 0 ? KEY_DOWN : KEY_UP);
                        touchStartX = x;
                        touchStartY = y;
                        lastSwipeAt = Clock::now();
                    }
                }
            }
        }
        close(hfd);
    }

    if (ufd >= 0) {
        ioctl(ufd, UI_DEV_DESTROY);
        close(ufd);
    }
    return 0;
}
