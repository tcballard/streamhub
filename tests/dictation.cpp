#include "../remote/dictation.h"
#include "../remote/navigation.h"
#include <cmath>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

#define CHECK(test) do { \
    if (!(test)) { std::fprintf(stderr, "Check failed at %s:%d: %s\n", __FILE__, __LINE__, #test); return 1; } \
} while (false)

namespace {

// This binary is also a stub CLI. The worker's PATH contains only the stub.
int stub(int argc, char **argv) {
    CHECK(argc == 4);
    CHECK(std::strcmp(argv[1], "transcribe") == 0 && std::strcmp(argv[3], "--insert") == 0);
    const fs::path wav(argv[2]);
    CHECK(wav.parent_path() == std::getenv("XDG_RUNTIME_DIR") && wav.extension() == ".wav");
    struct stat st{};
    CHECK(stat(argv[2], &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(st.st_size == 44 + 20 * 640);
    FILE *f = fopen(argv[2], "rb");
    CHECK(f);
    uint8_t header[44];
    CHECK(fread(header, 1, sizeof header, f) == sizeof header);
    CHECK(!std::memcmp(header, "RIFF", 4) && !std::memcmp(header + 8, "WAVEfmt ", 8));
    CHECK(header[20] == 1 && header[22] == 1 && header[24] == 128 && header[25] == 62 && header[34] == 16);
    CHECK(!std::memcmp(header + 36, "data", 4));
    uint32_t bytes;
    std::memcpy(&bytes, header + 40, sizeof bytes);
    CHECK(bytes == 20 * 640);
    int16_t pcm[20 * 320];
    CHECK(fread(pcm, sizeof(int16_t), 20 * 320, f) == 20 * 320);
    CHECK(fclose(f) == 0);
    int peak = 0;
    for (int16_t sample : pcm)
        peak = std::max(peak, std::abs(int(sample)));
    CHECK(peak > 500);
    return std::getenv("TEST_STUB_FAIL") ? 1 : 0;
}

bool workerExited(pid_t child, int expected) {
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
        && WEXITSTATUS(status) == expected;
}

struct Runtime {
    fs::path path;
    ~Runtime() { fs::remove_all(path); }
};

struct Keys {
    std::vector<int> keys;
    int dx = 0, dy = 0;
    bool switched = false;
    bool overview() const { return switched; }
    void tap(int key) { keys.push_back(key); }
    void move(int x, int y) { dx += x; dy += y; }
    void control(bool tv) { tap(tv ? KEY_F15 : KEY_C); }
    void voice() { tap(KEY_VOICECOMMAND); }
    bool take(std::initializer_list<int> expected) {
        const bool match = keys == std::vector<int>(expected);
        keys.clear();
        return match;
    }
};

int tvGestures() {
    Navigation tv{true, false};
    Keys output;
    auto button = [&](int64_t at, uint8_t bits) {
        const uint8_t input[] = {0xfc, 0, bits};
        tv.report(input, sizeof input, at, output);
    };
    auto touch = [&](int64_t at, int x, int y, uint8_t state = 4, uint8_t bits = 0) {
        uint8_t input[14] = {0xfc, 1, bits, 0x32};
        unsigned sx = (x * 8) & 0xfff, sy = (-y * 8) & 0xfff;
        input[7] = sx;
        input[8] = (sx >> 8) | (sy << 4);
        input[9] = sy >> 4;
        input[13] = state;
        tv.report(input, sizeof input, at, output);
    };
    CHECK(tv.timeout(0) > 1000);
    button(0, 1); button(60, 0);
    CHECK(tv.timeout(60) == Navigation::doubleMs);
    tv.tick(339, output);
    CHECK(output.take({}));
    tv.tick(340, output);
    CHECK(output.take({KEY_F13}));
    button(400, 1); button(450, 0); button(570, 1); button(600, 0);
    tv.tick(1000, output);
    CHECK(output.take({KEY_F14}));
    button(1100, 1); tv.tick(1800, output); tv.tick(1910, output); button(2030, 0);
    CHECK(output.take({KEY_F15}));
    button(2100, 32); button(2180, 0);
    CHECK(output.take({KEY_ESC}));
    button(2200, 8); button(2240, 8); button(2290, 0);
    CHECK(output.take({KEY_PLAYPAUSE}));
    button(2300, 2); tv.tick(2720, output); button(2810, 0);
    button(2820, 4); tv.tick(5000, output); button(5010, 0);
    CHECK(output.take({KEY_PROG1, KEY_PROG1, KEY_PROG2}));
    button(5050, 16);
    const uint8_t audio[21] = {0xfc, 0x10, 0x10};
    tv.report(audio, sizeof audio, 5060, output);
    button(5070, 0);
    CHECK(output.take({}));
    touch(5100, -130, 12, 3); touch(5110, -129, 11); touch(5130, -90, 12);
    touch(5150, -50, 12); touch(5190, -45, 15, 7);
    CHECK(output.take({KEY_RIGHT}));
    touch(5300, -80, 15); touch(5310, -130, 12); touch(5320, -130, 12, 0);
    touch(5500, -130, 12); touch(5510, -133, -36); touch(5520, -133, -36, 6);
    touch(5700, -132, -36); touch(5710, -130, 12); touch(5720, -130, 12, 0);
    CHECK(output.take({KEY_LEFT, KEY_UP, KEY_DOWN}));
    touch(5900, -120, 12, 3, 128); touch(5910, -70, 12, 4, 128);
    touch(5920, -70, 12, 4, 0); touch(5930, -70, 12, 4, 128); button(5960, 0);
    CHECK(output.take({KEY_ENTER}));
    button(6100, 32); tv.tick(6800, output); button(6850, 0);
    CHECK(tv.pointer && output.take({KEY_F16}));
    touch(6900, -125, 12, 3); touch(6910, -100, 6);
    CHECK(output.dx == 50 && output.dy == -12);
    touch(7200, -20, -11); // stale contact cannot jump across the screen
    CHECK(output.dx == 50 && output.dy == -12);
    button(7300, 128); button(7330, 0);
    button(7510, 32); button(8290, 0);
    CHECK(!tv.pointer && output.take({BTN_LEFT, KEY_F17}));
    button(8400, 1); button(8480, 0);
    tv = Navigation{true, tv.pointer}; // reconnect clears delayed actions
    tv.tick(9100, output);
    CHECK(output.take({}));
    tv = Navigation{false, false};
    button(9200, 1); button(9300, 0); button(9400, 1); button(10150, 0);
    CHECK(output.take({KEY_HOMEPAGE, KEY_C}));
    tv = Navigation{true, false};
    output.switched = true;
    button(11000,128);
    CHECK(output.take({}) && tv.timeout(11000) == Navigation::holdMs);
    button(11090,0);
    CHECK(output.take({KEY_ENTER}));
    button(11400,128);
    tv.tick(12100,output);
    tv.tick(12400,output);
    button(12430,0);
    CHECK(output.take({KEY_COMPOSE}));
    button(12600,128);
    output.switched = false;
    button(12680,0);
    CHECK(output.take({}));
    button(13000,128);
    CHECK(output.take({KEY_ENTER})); // regular clicks still act on press
    output.switched = true;
    button(13900,0);
    CHECK(output.take({}));
    button(14100,128);
    tv = Navigation{true, false};
    tv.tick(15000,output);
    CHECK(output.take({}));

    output.switched = false;
    // Lifting ends the gesture immediately, even if the next swipe is fast.
    touch(15100,0,0); touch(15140,40,0); touch(15145,0,0,0);
    touch(15180,0,0); touch(15220,-40,0); touch(15230,0,0,7);
    CHECK(output.take({KEY_RIGHT,KEY_LEFT}));
    // A longer motion on one contact must not cross a second step threshold.
    touch(15500,0,0); touch(15535,35,0); touch(15635,50,0);
    touch(15705,65,0); touch(15720,0,0,0);
    CHECK(output.take({KEY_RIGHT}));
    // Physical pressure can coincide with or immediately follow a swipe.
    touch(16000,0,0); touch(16035,35,0);
    button(16040,128); button(16060,0); touch(16070,0,0,0);
    CHECK(output.take({KEY_RIGHT}));
    touch(16200,0,0); touch(16230,0,-40,4,128); touch(16250,0,-40,0,0);
    CHECK(output.take({KEY_UP}));
    button(16400,128); button(16430,0);
    CHECK(output.take({KEY_ENTER}));
    // Quiet contact reports sustain a hold. Returning to center, lifting,
    // a stale contact and disconnect all stop repeating.
    touch(16500,0,0); touch(16520,0,36);
    for (int at=16600; at<=16800; at+=100) touch(at,0,38);
    CHECK(output.take({KEY_DOWN}));
    touch(16870,0,39); touch(16970,0,37); touch(17000,0,36);
    CHECK(output.take({KEY_DOWN,KEY_DOWN}));
    for (int at=17050; at<=17550; at+=100) touch(at,0,0);
    CHECK(output.take({}));
    touch(17600,0,-33); touch(17610,0,0,0);
    CHECK(output.take({KEY_UP}));
    touch(17700,0,0); touch(17720,55,0);
    tv.tick(18350,output); touch(18400,55,0);
    CHECK(output.take({KEY_RIGHT}));
    tv = Navigation{true,false};
    tv.tick(19000,output);
    CHECK(output.take({}));
    // Mechanical bounce before lift is still part of the same swipe.
    touch(19100,0,0); touch(19125,40,0,4,128);
    touch(19140,40,0); touch(19155,42,0,4,128); touch(19170,0,0,0);
    CHECK(output.take({KEY_RIGHT}));
    touch(19250,10,0,3); touch(19270,12,0,4,128); touch(19290,0,0,0);
    CHECK(output.take({KEY_ENTER}));
    // A stale swipe does not block a new click after the remote slept.
    touch(19500,0,0); touch(19540,-50,0);
    button(20100,128); button(20140,0);
    CHECK(output.take({KEY_LEFT,KEY_ENTER}));
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    if (argc > 1)
        return stub(argc, argv);

    CHECK(tvGestures() == 0);
    constexpr uint8_t descriptor[] = {0x85, 0xfc, 0x81, 0x02, 0x85, 0xf0, 0xb1, 0x02};
    constexpr uint8_t mouse[] = {0x85, 1, 0x81, 0x02, 0x85, 2, 0xb1, 0x02};
    CHECK(gen1::matchesDescriptor(descriptor, sizeof descriptor));
    CHECK(!gen1::matchesDescriptor(descriptor, sizeof descriptor - 1));
    CHECK(!gen1::matchesDescriptor(mouse, sizeof mouse));
    const uint8_t ack[] = {0xfc, 0xe0, 0x22, 0x60, 2};
    CHECK(!gen1::input(ack, sizeof ack));
    CHECK(!gen1::down(2) && gen1::down(3) && gen1::down(4) && !gen1::down(5));

    char temp[] = "/tmp/streamhub-siri-test-XXXXXX";
    CHECK(mkdtemp(temp));
    Runtime dir{temp};
    // User-mode QEMU cannot exec another ARM ELF without a host binfmt handler.
    // The emulation test supplies a private wrapper for this same test binary.
    const auto *wrapper = std::getenv("STREAMHUB_TEST_EMULATOR");
    fs::create_symlink(wrapper ? fs::path(wrapper) : fs::read_symlink("/proc/self/exe"),
                       dir.path / "superwhisper");
    CHECK(setenv("PATH", temp, 1) == 0);
    CHECK(setenv("XDG_RUNTIME_DIR", temp, 1) == 0);
    unsetenv("TEST_STUB_FAIL");

    int error = 0;
    std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder(
        opus_encoder_create(16000, 1, OPUS_APPLICATION_AUDIO, &error), opus_encoder_destroy);
    CHECK(encoder && !error);
    CHECK(opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(32000)) == OPUS_OK);
    CHECK(opus_encoder_ctl(encoder.get(), OPUS_SET_VBR(0)) == OPUS_OK);
    int16_t tone[320];
    for (int i = 0; i < 320; ++i)
        tone[i] = int16_t(6000 * std::sin(i * 0.15));
    uint8_t frame[102] = {0xfc, 0x10, 0x10};
    uint8_t release[] = {0xfc, 0, 0};
    Dictation normal;
    Dictation guarded(true);
    // A short MTU, an excessive gap, and duplicate/reordered packets must
    // never yield a partial transcription. A fresh press recovers.
    for (int pass = 0; pass < 6; ++pass) {
        // The guarded path must fail when only the unguarded CLI is
        // available. It may submit only once the helper is present.
        auto &mic = pass >= 4 ? guarded : normal;
        if (pass == 4)
            unsetenv("TEST_STUB_FAIL");
        if (pass == 5)
            fs::rename(dir.path / "superwhisper", dir.path / "voice-local");
        for (int i = 0; i < 20; ++i) {
            frame[5] = i;
            const int size = opus_encode(encoder.get(), tone, 320, frame + 8, 94);
            CHECK(size > 13 && size <= 94);
            frame[7] = size;
            if (pass == 1 && i >= 7 && i <= 12)
                continue;
            if (pass >= 2 && i == 10)
                continue; // one minor gap is concealed
            CHECK(mic.report(frame, pass == 0 && i == 10 ? 21 : sizeof frame) == 0);
            if (i == 5)
                CHECK(mic.report(frame, sizeof frame) == 0); // ignore duplicates
        }
        if (pass == 3)
            CHECK(setenv("TEST_STUB_FAIL", "1", 1) == 0);
        pid_t child = mic.report(release, sizeof release);
        if (pass < 2)
            CHECK(child == 0);
        else
            CHECK(workerExited(child, pass == 3 || pass == 4 || !getuid() ? 1 : 0));
        CHECK(mic.report(release, sizeof release) == 0);
        CHECK(std::distance(fs::directory_iterator(dir.path), fs::directory_iterator{}) == 1);
    }
    // Opus tail reports can continue for a second after release. Ignore them.
    frame[2] = 0;
    for (int i = 0; i < 30; ++i)
        CHECK(guarded.report(frame, sizeof frame) == 0);
    return 0;
}
