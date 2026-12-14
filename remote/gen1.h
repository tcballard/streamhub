#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <strings.h>

// First-generation Siri Remote HID over GATT.
// https://github.com/a-funk/open-appleremote/blob/main/docs/PROTOCOL.md
namespace gen1 {
constexpr uint8_t InputId = 0xfc;
constexpr uint8_t FeatureId = 0xf0;
constexpr uint8_t EnableReports = 0xaf;
constexpr uint8_t Audio = 0x10;
constexpr uint8_t Siri = 0x10;

// BlueZ can expose the remote without its vendor/product IDs. Do not issue a
// feature write to an arbitrary BLE peripheral (in particular a mouse).
inline bool matchesDescriptor(const uint8_t *data, size_t size) {
    bool input = false;
    bool feature = false;
    unsigned id = 0;
    for (size_t i = 0; i < size;) {
        const uint8_t tag = data[i++];
        const unsigned len = (tag & 3) == 3 ? 4 : tag & 3;
        if (tag == 0xfe || len > size - i)
            return false;
        if (tag == 0x85)
            id = data[i];
        if (len && (tag & 0xfc) == 0x80 && id == InputId)
            input = true;
        if (len && (tag & 0xfc) == 0xb0 && id == FeatureId)
            feature = true;
        i += len;
    }
    return input && feature;
}

// BlueZ uses the peer's name when known and "bluez-hog-device" otherwise.
// A name alone cannot identify a zero-ID device. A named peer additionally
// needs this TV's exact Bluetooth address and the Gen 1 report descriptor.
inline bool matchesHogRemote(const char *name, const char *address, const char *uniq,
                             const uint8_t *descriptor, size_t size) {
    if (!name || !*name || !descriptor)
        return false;
    if (address && *address) {
        if (!uniq || std::strlen(address) != 17 || strcasecmp(uniq, address))
            return false;
        for (size_t i = 0; i < 17; ++i) {
            if (i % 3 == 2 ? address[i] != ':' : !std::strchr("0123456789ABCDEFabcdef", address[i]))
                return false;
        }
    } else if (std::strcmp(name, "bluez-hog-device")) {
        return false;
    }
    return matchesDescriptor(descriptor, size);
}

// Unknown and pairing-response packets never synthesize key events.
inline bool input(const uint8_t *b, size_t n) {
    if (n < 3 || b[0] != InputId)
        return false;
    switch (b[1]) {
    case 0: return n == 3;
    case 1: return n == 14;
    case 2: return n == 21;
    case Audio: return true;  // retain short packets for truncation diagnostics
    default: return false;
    }
}

// Convert the button byte to the daemon's legacy key mask.
constexpr uint8_t buttons(uint8_t b) {
    return ((b & 32) >> 5) | ((b & 1) << 1) | ((b & 8) >> 1)
         | ((b & 6) << 2) | ((b & 128) >> 2) | ((b & Siri) << 2);
}
constexpr int signed12(int x) { return (x ^ 2048) - 2048; }
constexpr int x(const uint8_t *b) { return signed12(b[7] | ((b[8] & 15) << 8)) / 8; }
constexpr int y(const uint8_t *b) { return -signed12((b[8] >> 4) | (b[9] << 4)) / 8; }
// Reject proximity-only contacts and avoid the noisy lift coordinates.
constexpr bool down(uint8_t state) { return (state & 7) == 3 || (state & 7) == 4; }
static_assert(buttons(0x80) == 32 && buttons(0x20) == 1 && buttons(0x3f) == 95);
static_assert(signed12(4095) == -1 && signed12(2047) == 2047);
} // namespace gen1
