#pragma once

#include "gen1.h"
#include <opus/opus.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

// Decode only the remote's own packets during the user's button press.
// A failed or short report must never activate another microphone.
class Dictation {
    const bool localOnly;
    static constexpr int rate = 16000;
    static constexpr int frameSamples = rate / 50;
    static constexpr int maxFrames = 90 * 50;
    OpusDecoder *decoder = nullptr;
    std::vector<int16_t> samples;
    int sequence = -1;
    bool held = false;
    bool invalid = false;

    void discard(const char *why) {
        std::fprintf(stderr, "Siri dictation discarded: %s\n", why);
        invalid = true;
        samples.clear();
    }

    bool decode(const uint8_t *data, int size) {
        int16_t pcm[frameSamples];
        if (opus_decode(decoder, data, size, pcm, frameSamples, 0) != frameSamples)
            return false;
        samples.insert(samples.end(), pcm, pcm + frameSamples);
        return true;
    }

    void feed(const uint8_t *b, size_t n) {
        // A three-byte report marks the end of an audio stream. BlueZ may
        // deliver only 21 bytes of a full report when the ATT MTU is 23.
        if (invalid || n == 3)
            return;
        if (n < 9 || !b[7] || n < 8u + b[7]) {
            discard("incomplete Opus packet from Bluetooth HID (check negotiated MTU)");
            return;
        }
        if (b[7] > 94 || opus_packet_get_nb_channels(b + 8) != 1 ||
            opus_packet_get_nb_samples(b + 8, b[7], rate) != frameSamples) {
            discard("unexpected Opus frame format");
            return;
        }
        const int seq = b[5] | (b[6] << 8);
        if (seq == sequence)
            return;
        if (seq >= maxFrames || seq < sequence || seq > sequence + 5) {
            discard("sequence gap or 90-second limit");
            return;
        }
        // Opus packet loss concealment for up to four missing frames.
        for (int missing = sequence + 1; sequence >= 0 && missing < seq; ++missing) {
            if (!decode(nullptr, 0)) {
                discard("could not conceal audio gap");
                return;
            }
        }
        if (!decode(b + 8, b[7])) {
            discard("invalid Opus packet");
            return;
        }
        sequence = seq;
    }

    bool writeWav(FILE *out) const {
        const uint32_t bytes = samples.size() * sizeof(int16_t);
        // Both supported targets are little endian.
        uint8_t header[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',
            16,0,0,0,1,0,1,0,128,62,0,0,0,125,0,0,2,0,16,0,'d','a','t','a'};
        const uint32_t riff = bytes + 36;
        std::memcpy(header + 4, &riff, 4);
        std::memcpy(header + 40, &bytes, 4);
        return fwrite(header, 1, sizeof header, out) == sizeof header
            && fwrite(samples.data(), 1, bytes, out) == bytes;
    }

    bool transcribe(const char *path) const {
        const pid_t child = fork();
        if (!child) {
            // Never put the transcript or the CLI response in the journal.
            if (!freopen("/dev/null", "w", stdout) || !freopen("/dev/null", "w", stderr))
                _exit(126);
            const char *cli = localOnly ? "voice-local" : "superwhisper";
            execlp(cli, cli, "transcribe", path, "--insert", nullptr);
            _exit(127);
        }
        if (child < 0)
            return false;
        using Clock = std::chrono::steady_clock;
        const auto deadline = Clock::now() + std::chrono::minutes(3);
        while (Clock::now() < deadline) {
            int status = 0;
            const auto rc = waitpid(child, &status, WNOHANG);
            if (rc == child)
                return WIFEXITED(status) && WEXITSTATUS(status) == 0;
            if (rc < 0 && errno != EINTR)
                return false;
            usleep(50000);
        }
        kill(child, SIGKILL);
        while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        return false;
    }

    // Run in a short-lived worker. A user service can open a private WAV in
    // XDG_RUNTIME_DIR. Unlink it after success, an error or a CLI timeout.
    bool deliver() const {
        signal(SIGCHLD, SIG_DFL);
        const char *dir = std::getenv("XDG_RUNTIME_DIR");
        struct stat st{};
        if (!dir || *dir != '/' || getuid() == 0 || lstat(dir, &st) || !S_ISDIR(st.st_mode)
            || st.st_uid != getuid() || (st.st_mode & 0077))
            return false;
        std::string path = std::string(dir) + "/siri-XXXXXX.wav";
        const int fd = mkstemps(path.data(), 4);
        if (fd < 0)
            return false;
        FILE *file = fdopen(fd, "wb");
        bool ok = false;
        if (file) {
            ok = writeWav(file);
            ok = fclose(file) == 0 && ok;
        } else {
            close(fd);
        }
        if (ok)
            ok = transcribe(path.c_str());
        return unlink(path.c_str()) == 0 && ok;
    }

public:
    explicit Dictation(bool local = false) : localOnly(local) {}
    Dictation(const Dictation &) = delete;
    Dictation &operator=(const Dictation &) = delete;
    ~Dictation() { if (decoder) opus_decoder_destroy(decoder); }

    // Returns the worker pid only when a complete dictation is submitted.
    pid_t report(const uint8_t *b, size_t n) {
        if (!gen1::input(b, n))
            return 0;
        const bool pressed = b[2] & gen1::Siri;
        if (pressed && !held) {
            if (!decoder)
                decoder = opus_decoder_create(rate, 1, nullptr);
            invalid = !decoder || opus_decoder_ctl(decoder, OPUS_RESET_STATE) != OPUS_OK;
            sequence = -1;
            samples.clear();
        }
        const bool released = held && !pressed;
        held = pressed;
        if (pressed && b[1] == gen1::Audio)
            feed(b, n);
        if (!released || invalid || samples.size() < rate / 10)
            return 0;
        const pid_t worker = fork();
        if (!worker) {
            if (deliver())
                _exit(0);
            std::fprintf(stderr, "Superwhisper transcription failed. Check the user service and runtime directory.\n");
            _exit(1);
        }
        if (worker < 0)
            perror("Siri transcription worker");
        samples.clear();
        return worker;
    }
};
