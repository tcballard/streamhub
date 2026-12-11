// Pure C++ Apple Siri Remote (BLE HID) -> Linux uinput daemon.
// Zero external dependencies beyond Linux kernel headers (<linux/hidraw.h>, <linux/uinput.h>).

#include <cerrno>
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
#include <vector>

namespace {

volatile sig_atomic_t g_running = 1;

void handleSignal(int) { g_running = 0; }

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
            std::fprintf(stderr, "omarchy-siri-remote: attached %s (%s)\n", path.c_str(), name.c_str());
            found = path;
            break;
        }
    }
    closedir(dir);
    return found;
}

int createUinputDevice() {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        std::perror("omarchy-siri-remote: open(/dev/uinput)");
        return -1;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);

    const int keys[] = {
        KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
        KEY_ENTER, KEY_ESC, KEY_SPACE,
        KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE,
        KEY_HOME, KEY_F,
    };
    for (int k : keys)
        ioctl(fd, UI_SET_KEYBIT, k);

    uinput_setup setup{};
    setup.id.bustype = BUS_BLUETOOTH;
    setup.id.vendor = 0x05ac;
    setup.id.product = 0x0266;
    std::snprintf(setup.name, UINPUT_MAX_NAME_SIZE, "Omarchy Siri Remote");

    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        std::perror("omarchy-siri-remote: uinput setup");
        close(fd);
        return -1;
    }
    return fd;
}

void emitKey(int ufd, int code, int value) {
    input_event ev{};
    ev.type = EV_KEY;
    ev.code = static_cast<uint16_t>(code);
    ev.value = value;
    (void)write(ufd, &ev, sizeof(ev));

    input_event syn{};
    syn.type = EV_SYN;
    syn.code = SYN_REPORT;
    syn.value = 0;
    (void)write(ufd, &syn, sizeof(syn));
}

void tapKey(int ufd, int code) {
    emitKey(ufd, code, 1);
    emitKey(ufd, code, 0);
}

} // namespace

int main(int argc, char *argv[]) {
    bool inspect = false;
    std::string voiceCmd;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--inspect") == 0) {
            inspect = true;
        } else if (std::strcmp(argv[i], "--voice-cmd") == 0 && i + 1 < argc) {
            voiceCmd = argv[++i];
        }
    }

    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);

    int ufd = inspect ? -1 : createUinputDevice();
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
        while (g_running) {
            pollfd pfd{hfd, POLLIN, 0};
            const int pr = poll(&pfd, 1, 500);
            if (pr < 0) {
                if (errno == EINTR)
                    continue;
                break;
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

            // Standard Siri Remote button report (report ID 0x01 or 0x02, bitmask in byte 1).
            if (n >= 2 && (buf[0] == 0x01 || buf[0] == 0x02)) {
                const uint8_t mask = buf[1];
                const uint8_t pressed = static_cast<uint8_t>(mask & ~prevMask);
                prevMask = mask;

                if (pressed & 0x01) tapKey(ufd, KEY_ESC);        // Menu / Back
                if (pressed & 0x02) tapKey(ufd, KEY_HOME);       // TV / Home
                if (pressed & 0x04) tapKey(ufd, KEY_SPACE);      // Play / Pause
                if (pressed & 0x08) tapKey(ufd, KEY_VOLUMEUP);   // Vol +
                if (pressed & 0x10) tapKey(ufd, KEY_VOLUMEDOWN); // Vol -
                if (pressed & 0x20) tapKey(ufd, KEY_ENTER);      // Select
                if ((pressed & 0x40) && !voiceCmd.empty()) {
                    if (fork() == 0) {
                        execl("/bin/sh", "sh", "-c", voiceCmd.c_str(), nullptr);
                        _exit(127);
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
