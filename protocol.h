// Soundcore R50i NC (A3959) wire protocol. Pure C++, no Windows headers.
// Ported from SoundcoreAPI.py, which was ported from OpenSCQ30 (GPL-3.0-or-later). See LICENSE.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sc {
using Bytes = std::vector<uint8_t>;

constexpr int BATTERY_MAX = 9;  // R50i NC reports 0-9 steps; adjust for another model if needed
constexpr uint16_t CMD_STATE = 0x0101, CMD_BATTERY = 0x0103, CMD_CHARGING = 0x0104,
                   CMD_SOUND_NOTIFY = 0x0601, CMD_SET_SOUND = 0x0681, CMD_SET_EQ = 0x0283;
constexpr uint16_t CMD_SET_DUAL_CONNECTIONS = 0x0B84, CMD_SET_GAMING_MODE = 0x0187;
constexpr uint16_t CMD_DUAL_CONNECTIONS_LIST = 0x0B01, CMD_DUAL_DISCONNECT = 0x0B81,
                   CMD_DUAL_CONNECT = 0x0B82, CMD_DUAL_FORGET = 0x0B83;
enum { S_AMBIENT, S_LEVELS, S_AMBIENT_COPY, S_NC_MODE, S_WIND, S_SENSITIVITY, S_SCENE };
constexpr uint16_t CUSTOM_EQ_ID = 0xFEFE;

struct DualDevice {
    bool connected = false;
    std::array<uint8_t, 6> address{};
    std::string name;
};

struct DualDevicePacket {
    uint8_t totalPackets = 0, packetIndex = 0;
    std::vector<DualDevice> devices;
};

inline DualDevicePacket parseDualDevicePacket(const Bytes& b) {
    if (b.size() < 2) throw std::runtime_error("Dual connections response is missing its packet counters");
    DualDevicePacket p;
    p.totalPackets = b[0]; p.packetIndex = b[1];
    if (!p.totalPackets || p.totalPackets > 20 || !p.packetIndex || p.packetIndex > p.totalPackets)
        throw std::runtime_error("Dual connections response has invalid packet counters");
    size_t i = 2;
    while (i < b.size()) {
        size_t length = b[i];
        if (length < 8) throw std::runtime_error("Dual connections response has an invalid device record length");
        if (b.size() - i < 8) throw std::runtime_error("Dual connections response has a truncated device record");
        if (b[i + 1] > 1) throw std::runtime_error("Dual connections response has an invalid connection status");
        DualDevice d; d.connected = b[i + 1] == 1;
        std::copy(b.begin() + i + 2, b.begin() + i + 8, d.address.begin());
        size_t available = b.size() - i - 8;
        size_t nameLength = std::min(length - 8, available);
        auto nameEnd = std::find(b.begin() + i + 8, b.begin() + i + 8 + nameLength, 0);
        d.name.assign(b.begin() + i + 8, nameEnd);
        p.devices.push_back(std::move(d));
        i += 8 + nameLength;
    }
    return p;
}

struct Preset { const wchar_t* name; uint16_t id; int b[8]; };  // bands in tenths of a dB
inline const Preset PRESETS[] = {
    {L"SoundCore Signature", 0, {0, 0, 0, 0, 0, 0, 0, 0}},
    {L"Acoustic", 1, {40, 10, 20, 20, 40, 40, 40, 20}},
    {L"Bass Booster", 2, {40, 30, 10, 0, 0, 0, 0, 0}},
    {L"Bass Reducer", 3, {-40, -30, -10, 0, 0, 0, 0, 0}},
    {L"Classical", 4, {30, 30, -20, -20, 0, 20, 30, 40}},
    {L"Podcast", 5, {-30, 20, 40, 40, 30, 20, 0, -20}},
    {L"Dance", 6, {20, -30, -10, 10, 20, 20, 10, -30}},
    {L"Deep", 7, {20, 10, 30, 30, 20, -20, -40, -50}},
    {L"Electronic", 8, {30, 20, -20, 20, 10, 20, 30, 30}},
    {L"Flat", 9, {-20, -20, -10, 0, 0, 0, -20, -20}},
    {L"Hip-Hop", 10, {20, 30, -10, -10, 20, -10, 20, 30}},
    {L"Jazz", 11, {20, 20, -20, -20, 0, 20, 30, 40}},
    {L"Latin", 12, {0, 0, -20, -20, -20, 0, 30, 50}},
    {L"Lounge", 13, {-10, 20, 40, 30, 0, -20, 20, 10}},
    {L"Piano", 14, {0, 30, 30, 20, 40, 50, 30, 40}},
    {L"Pop", 15, {-10, 10, 30, 30, 10, -10, -20, -30}},
    {L"R&B", 16, {60, 20, -20, -20, 20, 30, 30, 40}},
    {L"Rock", 17, {30, 20, -10, -10, 10, 30, 40, 50}},
    {L"Small Speaker(s)", 18, {40, 30, 10, 0, -20, -30, -40, -40}},
    {L"Spoken Word", 19, {-30, -20, 10, 20, 20, 10, 0, -30}},
    {L"Treble Booster", 20, {-20, -20, -20, -10, 10, 20, 20, 40}},
    {L"Treble Reducer", 21, {0, 0, 0, -20, -30, -40, -40, -60}},
};
constexpr int N_PRESETS = sizeof(PRESETS) / sizeof(PRESETS[0]);

inline const uint8_t HEAD_OUT[5] = {0x08, 0xEE, 0, 0, 0};
inline const uint8_t HEAD_IN[5] = {0x09, 0xFF, 0, 0, 1};

inline Bytes buildPacket(uint16_t cmd, const Bytes& body = {}) {
    size_t len = 5 + 2 + 2 + body.size() + 1;
    Bytes p(HEAD_OUT, HEAD_OUT + 5);
    p.push_back(cmd >> 8); p.push_back(cmd & 0xFF);
    p.push_back(len & 0xFF); p.push_back(len >> 8);
    p.insert(p.end(), body.begin(), body.end());
    uint8_t sum = 0;
    for (uint8_t b : p) sum += b;
    p.push_back(sum);
    return p;
}

// Removes complete packets from buf and appends them to out as (command, body).
inline void extractPackets(Bytes& buf, std::vector<std::pair<uint16_t, Bytes>>& out) {
    for (;;) {
        auto it = std::search(buf.begin(), buf.end(), HEAD_IN, HEAD_IN + 5);
        if (it == buf.end()) {
            if (buf.size() > 4) buf.erase(buf.begin(), buf.end() - 4);
            return;
        }
        buf.erase(buf.begin(), it);
        if (buf.size() < 9) return;
        size_t len = buf[7] | (buf[8] << 8);
        if (len < 10 || len > 1024) { buf.erase(buf.begin()); continue; }
        if (buf.size() < len) return;
        uint8_t sum = 0;
        for (size_t i = 0; i + 1 < len; i++) sum += buf[i];
        if (sum != buf[len - 1]) { buf.erase(buf.begin()); continue; }
        out.push_back({(uint16_t)((buf[5] << 8) | buf[6]), Bytes(buf.begin() + 9, buf.begin() + len - 1)});
        buf.erase(buf.begin(), buf.begin() + len);
    }
}

// Takes the 8 bands (tenths of a dB) and returns the 10 DRC values the earbuds expect.
inline std::array<int, 10> applyDrc(const int* bands) {
    double adj[8];
    for (int i = 0; i < 8; i++) adj[i] = bands[i] / 10.0;
    const double S = 0.85, L = 0.95;
    const double lows = adj[2] * 0.81 * S, highs = adj[5] * 0.81 * S;
    const double rows[8][8] = {
        {1.26, -0.71 * S, 0.177, -0.0494, 0.0345, -0.0197, 0.0075, -0.00217},
        {-0.71 * S, 1.73 * L, 0.0, 0.204, -0.068, 0.045, -0.0235, 0.0075},
        {0.177, -0.81 * S, 1.73 * L, -0.81 * S, 0.208, -0.07, 0.045, -0.0197},
        {-0.0494, 0.204, 0.0, 1.73 * L, -0.82 * S, 0.208, -0.068, 0.0345},
        {0.0345, -0.068, 0.208, -0.82 * S, 1.73 * L, 0.0, 0.204, -0.0494},
        {-0.0197, 0.045, -0.07, 0.208, -0.81 * S, 1.73 * L, -0.81 * S, 0.177},
        {0.0075, -0.0235, 0.045, -0.068, 0.204, 0.0, 1.83 * L, -0.71 * S},
        {-0.00217, 0.0075, -0.0197, 0.0345, -0.0494, 0.177, -0.71 * S, 1.5}};
    std::array<int, 10> res{};
    for (int r = 0; r < 8; r++) {
        double total = 0;
        for (int i = 0; i < 8; i++) {
            if ((r == 1 || r == 3) && i == 2) total -= lows;
            else if ((r == 4 || r == 6) && i == 5) total -= highs;
            else total += adj[i] * rows[r][i];
        }
        int v = (int)std::copysign(std::floor(std::fabs(total) + 0.5), total);
        res[r] = std::max(-120, std::min(134, v));
    }
    res[8] = 0; res[9] = -120;
    return res;
}

// bands10: the 8 bands plus two extra values (tenths of a dB)
inline Bytes buildEqBody(uint16_t presetId, const int* bands10) {
    Bytes b = {(uint8_t)(presetId & 0xFF), (uint8_t)(presetId >> 8)};
    for (int i = 0; i < 10; i++) b.push_back((uint8_t)(bands10[i] + 120));
    for (int v : applyDrc(bands10)) b.push_back((uint8_t)(v + 120));
    return b;
}
}  // namespace sc
