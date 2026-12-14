#include "dictation.h"
#include "navigation.h"
// Pure C++ Apple Siri Remote (BLE HID) -> Linux uinput daemon for Stream.
// Supports swipe-to-D-pad (default), optional --pointer mode, short/long Home press,
// push-to-talk dictation, and --inspect diagnostics without raw voice data.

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
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/file.h>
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

bool isAppleRemote(int fd, const char *address) {
    hidraw_devinfo info{};
    if (ioctl(fd, HIDIOCGRAWINFO, &info) < 0 || info.bustype != BUS_BLUETOOTH)
        return false;
    const auto vendor = static_cast<uint16_t>(info.vendor);
    const bool apple = (vendor == 0x05ac || vendor == 0x004c) && info.product == 0x026d;
    if (!apple && (vendor || info.product))
        return false;
    char uniq[64] = {};
    const bool pinned = address && *address;
    // Skip unrelated peripherals before querying any report descriptors.
    if (pinned && (ioctl(fd, HIDIOCGRAWUNIQ(sizeof(uniq) - 1), uniq) <= 0 || strcasecmp(uniq, address)))
        return false;
    if (apple)
        return true;
    char name[256] = {};
    if (ioctl(fd, HIDIOCGRAWNAME(sizeof(name) - 1), name) <= 0)
        return false;
    int size = 0;
    hidraw_report_descriptor desc{};
    if (ioctl(fd, HIDIOCGRDESCSIZE, &size) < 0 || size <= 0 || size > HID_MAX_DESCRIPTOR_SIZE)
        return false;
    desc.size = size;
    return ioctl(fd, HIDIOCGRDESC, &desc) == 0 && desc.size == static_cast<unsigned>(size)
        && gen1::matchesHogRemote(name, address, uniq, desc.value, desc.size);
}

int connectRemote(const char *address) {
    DIR *dir = opendir("/dev");
    if (!dir)
        return -1;
    int remote = -1;
    while (dirent *ent = readdir(dir)) {
        const char *name = ent->d_name;
        if (std::strncmp(name, "hidraw", 6) || !name[6] || name[6 + std::strspn(name + 6, "0123456789")])
            continue;
        // Match and enable on the same descriptor. Device numbers can be
        // reused immediately when a Bluetooth HID device disconnects.
        int fd = openat(dirfd(dir), name, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0)
            continue;
        if (!isAppleRemote(fd, address)) {
            close(fd);
            continue;
        }
        // BlueZ HoG forwards this HID feature report to GATT. Reissue it on
        // each reconnect even if the hidraw number stays the same.
        uint8_t enable[] = {gen1::FeatureId, gen1::EnableReports};
        int written;
        do {
            written = ioctl(fd, HIDIOCSFEATURE(sizeof(enable)), enable);
        } while (written < 0 && errno == EINTR && g_running);
        if (written != static_cast<int>(sizeof(enable))) {
            std::fprintf(stderr, "Siri Remote %s report enable failed: %s\n", name,
                         written < 0 ? std::strerror(errno) : "short write");
            close(fd);
            continue;
        }
        std::fprintf(stderr, "Siri Remote %s reports enabled\n", name);
        remote = fd;
        break;
    }
    closedir(dir);
    return remote;
}

int createUinputDevice(bool pointerMode) {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        std::perror("stream-siri-remote: open(/dev/uinput)");
        return -1;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);

    const int keys[] = {
        KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
        KEY_ENTER, KEY_ESC, KEY_SPACE, KEY_PLAYPAUSE, KEY_COMPOSE,
        KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE, KEY_PROG1, KEY_PROG2,
        KEY_HOMEPAGE, KEY_C, KEY_F, KEY_F13, KEY_F14, KEY_F15, KEY_F16, KEY_F17,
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

// The virtual keyboard exists even while the Bluetooth remote sleeps.
// Tell TV Check when the matching HID feature write has succeeded. A lock
// is released automatically on daemon exit and contains no input or device ID.
int markConnected() {
    const char *dir = std::getenv("XDG_RUNTIME_DIR");
    if (!dir || *dir != '/') return -1;
    const auto path = std::string(dir) + "/streamhub-siri-remote.connected";
    const int fd = open(path.c_str(), O_CREAT | O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) < 0) {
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

struct Output {
    int fd;
    const std::string &voiceCmd, &homeHoldCmd;
    void tap(int code) { tapKey(fd, code); }
    bool overview() const {
        // The packaged omarchy-overview-changed hook maintains this marker.
        const char *dir = std::getenv("XDG_RUNTIME_DIR");
        return dir && *dir == '/' &&
            access((std::string(dir) + "/omarchy-overview-open").c_str(), F_OK) == 0;
    }
    void move(int dx, int dy) {
        if (dx) emitEvent(fd, EV_REL, REL_X, dx);
        if (dy) emitEvent(fd, EV_REL, REL_Y, dy);
    }
    void control(bool tv) {
        if (!homeHoldCmd.empty()) runDetached(homeHoldCmd);
        else tap(tv ? KEY_F15 : KEY_C);
    }
    void voice() { if (!voiceCmd.empty()) runDetached(voiceCmd); }
};

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

} // namespace

int main(int argc, char *argv[]) {
    bool inspect = false;
    bool dictate = false;
    bool localOnly = false;
    bool pointerMode = false, tv = false;
    std::string voiceCmd;
    std::string homeHoldCmd;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--tv") == 0) {
            tv = true;
        } else if (std::strcmp(argv[i], "--superwhisper-local") == 0) {
            localOnly = true;
            dictate = true;
        } else if (std::strcmp(argv[i], "--superwhisper") == 0) {
            dictate = true;
        } else if (std::strcmp(argv[i], "--inspect") == 0) {
            inspect = true;
        } else if (std::strcmp(argv[i], "--pointer") == 0) {
            pointerMode = true;
        } else if (std::strcmp(argv[i], "--voice-cmd") == 0 && i + 1 < argc) {
            voiceCmd = argv[++i];
        } else if (std::strcmp(argv[i], "--home-hold-cmd") == 0 && i + 1 < argc) {
            homeHoldCmd = argv[++i];
        } else {
            std::fprintf(stderr, "Usage: streamhub-siri-remote [--inspect] [--tv] [--pointer] "
                                 "[--superwhisper-local | --superwhisper | --voice-cmd COMMAND] [--home-hold-cmd COMMAND]\n");
            return std::strcmp(argv[i], "--help") == 0 ? 0 : 2;
        }
    }
    if (tv && (dictate || !voiceCmd.empty())) {
        std::fprintf(stderr, "The TV profile disables voice actions\n");
        return 2;
    }
    if (dictate && !voiceCmd.empty()) {
        std::fprintf(stderr, "Choose only one Siri button action\n");
        return 2;
    }

    signal(SIGCHLD, SIG_IGN);
    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);

    int ufd = inspect ? -1 : createUinputDevice(pointerMode || tv);
    if (!inspect && ufd < 0)
        return 1;

    while (g_running) {
        const int hfd = connectRemote(std::getenv("STREAMHUB_REMOTE_ADDRESS"));
        if (hfd < 0) {
            usleep(350000);
            continue;
        }
        const int connected = (tv && !inspect) ? markConnected() : -1;
        Dictation mic(localOnly);
        Navigation nav{tv, pointerMode};
        Output output{ufd, voiceCmd, homeHoldCmd};
        while (g_running) {
            pollfd pfd{hfd, POLLIN, 0};
            const int pr = poll(&pfd, 1, inspect ? 2000 : nav.timeout(nowMs()));
            if (pr < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }

            if (pr == 0) {
                if (!inspect) nav.tick(nowMs(), output);
                continue;
            }
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
                break;

            uint8_t buf[256] = {};
            const ssize_t n = read(hfd, buf, sizeof(buf));
            if (n <= 0) {
                if (errno == EAGAIN)
                    continue;
                break;
            }

            const bool fc = gen1::input(buf, n);
            if (inspect) {
                if (fc && buf[1] == gen1::Audio)
                    std::fprintf(stderr, "Siri audio report: %zd bytes\n", n);
                else
                    std::fprintf(stderr, "report ID %#x, %zd bytes, buttons %#x\n", buf[0], n,
                                 fc ? gen1::buttons(buf[2]) : 0);
                continue;
            }

            nav.report(buf, n, nowMs(), output);
            if (dictate && fc) mic.report(buf, n);
        }
        pointerMode = nav.pointer;
        if (connected >= 0) close(connected);
        close(hfd);
    }

    if (ufd >= 0) {
        ioctl(ufd, UI_DEV_DESTROY);
        close(ufd);
    }
    return 0;
}
