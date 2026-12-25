// Earwig - an unofficial native Win32 controller for the Soundcore R50i NC. No runtime dependencies.
// Licensed under the GNU GPL v3; see LICENSE.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <winsock2.h>
#include <ws2bth.h>
#include <windows.h>
#include <bluetoothapis.h>
#include <commctrl.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstring>
#include <cwctype>
#include <algorithm>
#include <ctime>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include "protocol.h"
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bthprops.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#endif
using namespace sc;

// ------------------------------------------------------------------ helpers
static std::wstring wfmt(const wchar_t* f, ...) {
    wchar_t b[512]; va_list a; va_start(a, f); _vsnwprintf(b, 511, f, a); va_end(a); b[511] = 0; return b;
}
static std::wstring widen(const std::string& s) {
    std::wstring w; for (unsigned char c : s) w += c < 128 ? (wchar_t)c : L'?'; return w;
}
static std::wstring widenUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return widen(s);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &w[0], n);
    for (wchar_t& c : w) if (c < 0x20 || c == 0x7F) c = L'?';
    return w;
}
static std::wstring macStr(ULONGLONG a) {
    return wfmt(L"%02X:%02X:%02X:%02X:%02X:%02X", (int)(a >> 40 & 255), (int)(a >> 32 & 255), (int)(a >> 24 & 255),
                (int)(a >> 16 & 255), (int)(a >> 8 & 255), (int)(a & 255));
}
static ULONGLONG macValue(const std::array<uint8_t, 6>& a) {
    ULONGLONG v = 0; for (uint8_t b : a) v = (v << 8) | b; return v;
}
static std::wstring bytesHex(const Bytes& b) {
    std::wstring s;
    for (uint8_t v : b) s += wfmt(L"%02X ", v);
    if (!s.empty()) s.pop_back();
    return s;
}
static Bytes buildInboundPacket(uint16_t cmd, const Bytes& body) {
    Bytes packet(HEAD_IN, HEAD_IN + 5);
    packet.push_back((uint8_t)(cmd >> 8)); packet.push_back((uint8_t)cmd);
    size_t length = 10 + body.size();
    packet.push_back((uint8_t)length); packet.push_back((uint8_t)(length >> 8));
    packet.insert(packet.end(), body.begin(), body.end());
    uint8_t sum = 0; for (uint8_t b : packet) sum += b;
    packet.push_back(sum);
    return packet;
}
static ULONGLONG parseMac(const std::wstring& t) {
    ULONGLONG v = 0; int n = 0;
    for (wchar_t c : t) {
        int d = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
        if (d >= 0) { v = v << 4 | d; n++; }
    }
    return n == 12 ? v : 0;
}
static std::wstring dur(long long t) {
    if (t < 0) t = 0;
    return t >= 3600 ? wfmt(L"%lldh %lldm", t / 3600, t % 3600 / 60) : t >= 60 ? wfmt(L"%lldm %llds", t / 60, t % 60) : wfmt(L"%llds", t);
}

static std::mutex g_uiMtx;
static std::deque<std::wstring> g_log;
static std::wstring g_status;
static unsigned g_logSeq = 0;
static void logMsg(const std::wstring& t) {
    SYSTEMTIME st; GetLocalTime(&st);
    std::lock_guard<std::mutex> l(g_uiMtx);
    g_log.push_front(wfmt(L"%02d:%02d:%02d   %ls", st.wHour, st.wMinute, st.wSecond, t.c_str()));
    if (g_log.size() > 50) g_log.pop_back();
    g_logSeq++;
}
static void setStatus(const std::wstring& s) { std::lock_guard<std::mutex> l(g_uiMtx); g_status = s; }

static ULONGLONG regLoad(DWORD* port) {
    HKEY k; ULONGLONG mac = 0; DWORD p = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\SoundcoreR50i", 0, KEY_READ, &k) == 0) {
        DWORD sz = 8, t; RegQueryValueExW(k, L"Mac", 0, &t, (BYTE*)&mac, &sz);
        sz = 4; RegQueryValueExW(k, L"Port", 0, &t, (BYTE*)&p, &sz); RegCloseKey(k);
    }
    if (port) *port = p;
    return mac;
}
static void regSave(ULONGLONG mac, DWORD port) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\SoundcoreR50i", 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == 0) {
        RegSetValueExW(k, L"Mac", 0, REG_QWORD, (BYTE*)&mac, 8);
        RegSetValueExW(k, L"Port", 0, REG_DWORD, (BYTE*)&port, 4); RegCloseKey(k);
    }
}

// ------------------------------------------------------------------ device
struct Info {
    bool valid = false, tws = false, chg[2] = {false, false};
    bool dualConnections = false, gamingMode = false;
    int bat[2] = {0, 0}, preset = -1, bands[8] = {};
    uint8_t sound[7] = {};
    std::string fw[2], sn;
    Bytes raw;
    std::vector<DualDevice> dualDevices;
};

class Device {
public:
    ULONGLONG addr = 0; std::wstring name;
    std::atomic<bool> running{false};
    std::atomic<int> port{0}, rtt{-1};
    std::atomic<long> pin{0}, pout{0};
    std::atomic<long long> lastPkt{0}, since{0};
    ~Device() { close(); }

    Info snapshot() { std::lock_guard<std::mutex> l(m); return info; }

    void connect(int saved) {
        std::vector<int> ch;
        if (saved > 0 && saved <= 30) ch.push_back(saved);
        for (int i = 1; i <= 30; i++) if (i != saved) ch.push_back(i);
        for (int c : ch) {
            setStatus(wfmt(L"Searching for your earbuds, channel %d of 30. The first time can take a few minutes.", c));
            sock = probe(c);
            if (sock != INVALID_SOCKET) {
                port = c; since = time(nullptr); running = true;
                rx = std::thread([this] { rxLoop(); });
                refresher = std::thread([this] { refreshLoop(); });
                return;
            }
        }
        throw std::runtime_error("No channel answered. Check that the earbuds are paired and in range, and close the Soundcore phone app.");
    }

    void close() {
        running = false;
        if (rx.joinable()) rx.join();
        if (refresher.joinable()) refresher.join();
        if (sock != INVALID_SOCKET) { closesocket(sock); sock = INVALID_SOCKET; }
    }

    // ---- controls (call from a worker thread; they wait for the earbuds' reply)
    void setAmbient(int v) { std::lock_guard<std::recursive_mutex> g(op); soundByte(S_AMBIENT, v, 0xFF); }
    void setNc(int idx) {  // 0 Adaptive, 1 Manual, 2 Transport, 3 Indoor, 4 Outdoor
        static const int mode[5] = {1, 0, 2, 2, 2}, scene[5] = {0, 0, 0, 2, 1};
        std::lock_guard<std::recursive_mutex> g(op);
        soundByte(S_AMBIENT, 0, 0xFF);
        soundByte(S_NC_MODE, mode[idx], 0xFF);
        if (mode[idx] == 2) soundByte(S_SCENE, scene[idx], 0xFF);
    }
    void setStrength(int level) {
        std::lock_guard<std::recursive_mutex> g(op);
        setNc(1); soundByte(S_LEVELS, level << 4, 0xF0);
    }
    void setWind(bool on) {
        std::lock_guard<std::recursive_mutex> g(op);
        if (snapshot().sound[S_AMBIENT] == 2) throw std::runtime_error("Wind noise reduction is not available in Normal mode");
        soundByte(S_WIND, on ? 1 : 0, 0x01);
    }
    void setGamingMode(bool on) {
        std::lock_guard<std::recursive_mutex> g(op);
        request(CMD_SET_GAMING_MODE, Bytes{on ? (uint8_t)1 : (uint8_t)0});
        std::lock_guard<std::mutex> l(m); info.gamingMode = on;
    }
    void setDualConnections(bool on) {
        std::lock_guard<std::recursive_mutex> g(op);
        request(CMD_SET_DUAL_CONNECTIONS, Bytes{on ? (uint8_t)1 : (uint8_t)0});
        std::lock_guard<std::mutex> l(m); info.dualConnections = on;
    }
    void refreshDualDevices() {
        std::lock_guard<std::recursive_mutex> g(op);
        if (!running) throw std::runtime_error("Not connected");
        {
            std::lock_guard<std::mutex> l(dualM);
            dualActive = true; dualDone = false; dualError.clear();
            dualExpected = 0; dualParts.clear(); dualSeen.clear(); dualProgress = 0;
        }
        logMsg(L"Requesting saved Dual connections devices (0B01)");
        Bytes p = buildPacket(CMD_DUAL_CONNECTIONS_LIST);
        if (::send(sock, (const char*)p.data(), (int)p.size(), 0) == SOCKET_ERROR) {
            std::lock_guard<std::mutex> l(dualM); dualActive = false;
            throw std::runtime_error("Failed to send Dual connections device-list request");
        }
        pout++;
        std::unique_lock<std::mutex> l(dualM);
        while (!dualDone) {
            unsigned progress = dualProgress;
            if (!dualCv.wait_for(l, std::chrono::seconds(2), [&] {
                    return dualDone || dualProgress != progress;
                })) {
                dualActive = false;
                throw std::runtime_error("Timed out waiting for Dual connections device-list response");
            }
        }
        dualActive = false;
        if (!dualError.empty()) throw std::runtime_error(dualError);
    }
    void setDualDeviceConnected(const DualDevice& device, bool on) {
        std::lock_guard<std::recursive_mutex> g(op);
        if (!running) throw std::runtime_error("Not connected");
        uint16_t cmd = on ? CMD_DUAL_CONNECT : CMD_DUAL_DISCONNECT;
        Bytes body(device.address.begin(), device.address.end());
        logMsg(wfmt(L"Requesting %ls %ls (%ls) (0B%02X; no ack expected)",
                    on ? L"connect" : L"disconnect", widenUtf8(device.name).c_str(),
                    macStr(macValue(device.address)).c_str(), cmd & 0xFF));
        Bytes p = buildPacket(cmd, body);
        if (::send(sock, (const char*)p.data(), (int)p.size(), 0) == SOCKET_ERROR)
            throw std::runtime_error("Failed to send Dual connections device action");
        pout++;
    }
    void forgetDualDevice(const DualDevice& device) {
        Bytes body(device.address.begin(), device.address.end());
        logMsg(wfmt(L"Requesting forget for %ls (%ls) (0B83)",
                    widenUtf8(device.name).c_str(), macStr(macValue(device.address)).c_str()));
        request(CMD_DUAL_FORGET, body);
    }
    void setPreset(int i) {
        int b[10] = {}; for (int k = 0; k < 8; k++) b[k] = PRESETS[i].b[k];
        b[9] = -120;
        request(CMD_SET_EQ, buildEqBody(PRESETS[i].id, b));
        std::lock_guard<std::mutex> l(m); info.preset = PRESETS[i].id;
        for (int k = 0; k < 8; k++) info.bands[k] = b[k];
    }
    void setCustomEq(const int* tenths) {
        int b[10] = {};
        for (int k = 0; k < 8; k++) b[k] = std::max(-60, std::min(60, tenths[k]));
        request(CMD_SET_EQ, buildEqBody(CUSTOM_EQ_ID, b));
        std::lock_guard<std::mutex> l(m); info.preset = CUSTOM_EQ_ID;
        for (int k = 0; k < 8; k++) info.bands[k] = b[k];
    }

private:
    SOCKET sock = INVALID_SOCKET;
    Info info; std::mutex m;
    std::recursive_mutex op;
    std::mutex pm; std::condition_variable cv; uint16_t pendingCmd = 0; bool replied = false;
    std::mutex dualM; std::condition_variable dualCv; bool dualActive = false, dualDone = false;
    std::string dualError;
    uint8_t dualExpected = 0;
    unsigned dualProgress = 0;
    std::vector<std::vector<DualDevice>> dualParts;
    std::vector<bool> dualSeen;
    std::thread rx, refresher;

    void parseState(const Bytes& b) {
        if (b.size() < 71) throw std::runtime_error("State reply too short. Is this an R50i NC?");
        auto str = [&](int a, int n) { std::string s; for (int i = 0; i < n && b[a + i]; i++) s += (b[a + i] >= 32 && b[a + i] < 127) ? (char)b[a + i] : '?'; return s; };
        Info n; n.valid = true; n.tws = b[1] == 1;
        n.bat[0] = b[2]; n.bat[1] = b[3]; n.chg[0] = b[4] == 1; n.chg[1] = b[5] == 1;
        n.fw[0] = str(6, 5); n.fw[1] = str(11, 5); n.sn = str(16, 16);
        n.preset = b[32] | b[33] << 8;
        for (int i = 0; i < 8; i++) n.bands[i] = b[34 + i] - 120;
        for (int i = 0; i < 7; i++) n.sound[i] = b[64 + i];
        if (b.size() > 73) n.dualConnections = b[73] != 0;
        if (b.size() > 78) n.gamingMode = b[78] != 0;
        n.raw = b;
        std::lock_guard<std::mutex> l(m); n.dualDevices = info.dualDevices; info = n;
    }

    SOCKET probe(int ch) {
        SOCKET s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
        if (s == INVALID_SOCKET) throw std::runtime_error("Bluetooth sockets are not available on this PC");
        SOCKADDR_BTH a = {}; a.addressFamily = AF_BTH; a.btAddr = addr; a.port = ch;
        u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
        int r = ::connect(s, (sockaddr*)&a, sizeof a);
        if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set w, e; FD_ZERO(&w); FD_ZERO(&e); FD_SET(s, &w); FD_SET(s, &e);
            timeval tv = {8, 0};
            r = (select(0, nullptr, &w, &e, &tv) > 0 && FD_ISSET(s, &w)) ? 0 : SOCKET_ERROR;
        }
        if (r) { closesocket(s); return INVALID_SOCKET; }
        nb = 0; ioctlsocket(s, FIONBIO, &nb);
        DWORD to = 500; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&to, sizeof to);
        Bytes req = buildPacket(CMD_STATE);
        ::send(s, (const char*)req.data(), (int)req.size(), 0);
        Bytes buf; uint8_t tmp[1024];
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < end) {
            int n = ::recv(s, (char*)tmp, sizeof tmp, 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAETIMEDOUT) continue;
            if (n <= 0) break;
            buf.insert(buf.end(), tmp, tmp + n);
            std::vector<std::pair<uint16_t, Bytes>> pk; extractPackets(buf, pk);
            for (auto& p : pk) if (p.first == CMD_STATE) {
                try { parseState(p.second); return s; } catch (std::exception&) {}
            }
        }
        closesocket(s); return INVALID_SOCKET;
    }

    void rxLoop() {
        Bytes buf; uint8_t tmp[1024];
        while (running) {
            int n = ::recv(sock, (char*)tmp, sizeof tmp, 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAETIMEDOUT) continue;
            if (n <= 0) break;
            buf.insert(buf.end(), tmp, tmp + n);
            std::vector<std::pair<uint16_t, Bytes>> pk; extractPackets(buf, pk);
            for (auto& p : pk) handle(p.first, p.second);
        }
        running = false;
    }

    void refreshLoop() {  // fresh data every 10 s, which also measures the response time
        while (running) {
            for (int i = 0; i < 100 && running; i++) Sleep(100);
            if (!running) break;
            try { request(CMD_STATE); } catch (std::exception&) {}
        }
    }

    void handle(uint16_t cmd, const Bytes& b) {
        pin++; lastPkt = time(nullptr);
        try {
            if (cmd == CMD_STATE) parseState(b);
            else if (cmd == CMD_DUAL_CONNECTIONS_LIST) handleDualDevicePacket(b);
            else if (cmd == CMD_SOUND_NOTIFY && b.size() >= 7) {
                std::lock_guard<std::mutex> l(m);
                if (!std::equal(b.begin(), b.begin() + 7, info.sound)) logMsg(L"Sound mode changed on the earbuds");
                std::copy(b.begin(), b.begin() + 7, info.sound);
            } else if (cmd == CMD_BATTERY && b.size() >= 2) {
                std::lock_guard<std::mutex> l(m); info.bat[0] = b[0]; info.bat[1] = b[1];
            } else if (cmd == CMD_CHARGING && b.size() >= 2) {
                std::lock_guard<std::mutex> l(m); info.chg[0] = b[0] == 1; info.chg[1] = b[1] == 1;
            }
        } catch (std::exception& e) {
            if (cmd == CMD_DUAL_CONNECTIONS_LIST) {
                logMsg(L"Dual connections response parse error: " + widen(e.what()));
                std::lock_guard<std::mutex> l(dualM);
                if (dualActive) {
                    dualError = e.what(); dualDone = true; dualCv.notify_all();
                }
            }
        }
        if (cmd == CMD_SET_DUAL_CONNECTIONS || cmd == CMD_DUAL_FORGET)
            logMsg(wfmt(L"Response 0x%04X: %ls", cmd, bytesHex(buildInboundPacket(cmd, b)).c_str()));
        std::lock_guard<std::mutex> l(pm);
        if (cmd == pendingCmd) { replied = true; cv.notify_all(); }
    }

    void handleDualDevicePacket(const Bytes& b) {
        logMsg(L"Dual connections response 0B01: " + bytesHex(buildInboundPacket(CMD_DUAL_CONNECTIONS_LIST, b)));
        DualDevicePacket packet = parseDualDevicePacket(b);
        std::unique_lock<std::mutex> l(dualM);
        if (!dualActive) return;
        if (!dualExpected) {
            dualExpected = packet.totalPackets;
            dualParts.resize(dualExpected);
            dualSeen.assign(dualExpected, false);
        } else if (dualExpected != packet.totalPackets) {
            dualError = "Dual connections response changed its packet count";
            dualDone = true; dualCv.notify_all(); return;
        }
        size_t index = packet.packetIndex - 1;
        if (!dualSeen[index]) {
            dualParts[index] = std::move(packet.devices);
            dualSeen[index] = true;
            dualProgress++;
            dualCv.notify_all();
        }
        if (std::find(dualSeen.begin(), dualSeen.end(), false) == dualSeen.end()) {
            std::vector<DualDevice> devices;
            for (const auto& part : dualParts) devices.insert(devices.end(), part.begin(), part.end());
            size_t count = devices.size();
            { std::lock_guard<std::mutex> stateLock(m); info.dualDevices = std::move(devices); }
            dualDone = true; dualCv.notify_all();
            logMsg(wfmt(L"Parsed %d saved Dual connections device(s)", (int)count));
        }
    }

public:
    void request(uint16_t cmd, const Bytes& body = {}) {
        std::lock_guard<std::recursive_mutex> g(op);
        for (int a = 1; a <= 3; a++) {
            if (!running) throw std::runtime_error("Not connected");
            { std::lock_guard<std::mutex> l(pm); pendingCmd = cmd; replied = false; }
            auto t0 = std::chrono::steady_clock::now();
            Bytes p = buildPacket(cmd, body);
            if (cmd == CMD_SET_DUAL_CONNECTIONS || cmd == CMD_DUAL_FORGET)
                logMsg(wfmt(L"Request 0x%04X: %ls", cmd, bytesHex(body).c_str()));
            if (::send(sock, (const char*)p.data(), (int)p.size(), 0) == SOCKET_ERROR) throw std::runtime_error("Send failed");
            pout++;
            std::unique_lock<std::mutex> l(pm);
            if (cv.wait_for(l, std::chrono::milliseconds(500 * a), [&] { return replied; })) {
                rtt = (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
                return;
            }
        }
        throw std::runtime_error("No reply from the earbuds");
    }

private:
    void soundByte(int idx, int value, int mask) {  // one change per packet, everything else unchanged
        uint8_t old[7], n[7];
        { std::lock_guard<std::mutex> l(m); std::copy(info.sound, info.sound + 7, old); }
        std::copy(old, old + 7, n);
        n[idx] = (n[idx] & ~mask & 0xFF) | value;
        if (idx == S_AMBIENT) n[S_AMBIENT_COPY] = value;
        if (std::equal(old, old + 7, n)) return;
        request(CMD_SET_SOUND, Bytes(n, n + 7));
        std::lock_guard<std::mutex> l(m); std::copy(n, n + 7, info.sound);
    }
};

// ------------------------------------------------------------------ discovery and connection
struct Dev { ULONGLONG addr; std::wstring name; bool r50; };
static std::vector<Dev> g_devices;
static std::atomic<bool> g_devChanged{false}, g_busy{false}, g_scanning{false};
static std::shared_ptr<Device> g_dev;
static std::mutex g_devMtx;
static ULONGLONG g_wantSelect = 0;

static std::vector<Dev> scanDevices() {
    std::vector<Dev> v;
    BLUETOOTH_DEVICE_SEARCH_PARAMS p = {}; p.dwSize = sizeof p;
    p.fReturnAuthenticated = p.fReturnRemembered = p.fReturnConnected = TRUE;
    p.fReturnUnknown = FALSE; p.fIssueInquiry = FALSE;
    BLUETOOTH_DEVICE_INFO d = {}; d.dwSize = sizeof d;
    HBLUETOOTH_DEVICE_FIND h = BluetoothFindFirstDevice(&p, &d);
    if (h) {
        do {
            std::wstring n = d.szName, l = n; for (auto& c : l) c = towlower(c);
            static const wchar_t* keys[] = {L"soundcore", L"anker", L"r50i", L"liberty", L"life q", L"space q"};
            for (auto k : keys) if (l.find(k) != std::wstring::npos) { v.push_back({d.Address.ullLong, n, l.find(L"r50i") != std::wstring::npos}); break; }
            d.dwSize = sizeof d;
        } while (BluetoothFindNextDevice(h, &d));
        BluetoothFindDeviceClose(h);
    }
    std::stable_sort(v.begin(), v.end(), [](const Dev& a, const Dev& b) { return a.r50 > b.r50; });
    return v;
}

static void runAsync(std::function<void()> f) {
    std::thread([f] {
        try { f(); } catch (std::exception& e) { logMsg(L"Error: " + widen(e.what())); setStatus(L"Error: " + widen(e.what())); }
    }).detach();
}

static void connectAsync(ULONGLONG addr, std::wstring name) {
    if (g_busy.exchange(true)) return;
    std::thread([addr, name] {
        try {
            std::shared_ptr<Device> old; { std::lock_guard<std::mutex> l(g_devMtx); old = std::move(g_dev); }
            old.reset();
            logMsg(L"Connecting to " + macStr(addr));
            auto d = std::make_shared<Device>(); d->addr = addr; d->name = name;
            DWORD port = 0; ULONGLONG saved = regLoad(&port);
            d->connect(saved == addr ? (int)port : 0);
            { std::lock_guard<std::mutex> l(g_devMtx); g_dev = d; }
            regSave(addr, d->port);
            setStatus(L"Connected to " + name);
            logMsg(wfmt(L"Connected on channel %d", d->port.load()));
        } catch (std::exception& e) {
            setStatus(L"Could not connect: " + widen(e.what())); logMsg(L"Failed: " + widen(e.what()));
        }
        g_busy = false;
    }).detach();
}

static void scanAsync(bool autoConnect) {
    if (g_scanning.exchange(true)) return;
    std::thread([autoConnect] {
        auto v = scanDevices();
        ULONGLONG saved = regLoad(nullptr);
        { std::lock_guard<std::mutex> l(g_uiMtx); g_devices = v; }
        const Dev* pick = nullptr;
        for (auto& d : v) if (d.addr == saved) pick = &d;
        if (!pick && !v.empty()) pick = &v[0];
        if (pick) g_wantSelect = pick->addr;
        g_devChanged = true;
        logMsg(wfmt(L"Scan found %d Soundcore device(s)", (int)v.size()));
        if (!pick) setStatus(L"No paired Soundcore earbuds found. Pair them in Windows Bluetooth settings, then press Scan.");
        else if (autoConnect) connectAsync(pick->addr, pick->name);
        else setStatus(L"Ready to connect");
        g_scanning = false;
    }).detach();
}

// ------------------------------------------------------------------ window
enum { ID_COMBO = 100, ID_SCAN, ID_CONNECT, ID_AMB = 110, ID_NC = 120, ID_WIND, ID_GAMING, ID_DUAL, ID_MANAGE, ID_PRESET, ID_FLAT, ID_COPY };
enum { ID_MANAGE_LIST = 700, ID_MANAGE_REFRESH, ID_MANAGE_ACTION, ID_MANAGE_FORGET, ID_MANAGE_CLOSE };
static HINSTANCE g_inst; static HWND g_hwnd; static int g_dpi = 96;
static HWND hCombo, hScan, hConnect, hStatus, hBar[2], hBat[2], hAmb[3], hNc, hStrLbl, hStrTb, hStrVal, hWind, hGaming, hDual, hManage, hPreset, hFlat, hEq[8], hEqVal[8], hList, hLog, hCopy;
static HWND g_manageWnd, hManageList, hManageStatus, hManageRefresh, hManageAction, hManageForget;
static std::atomic<bool> g_manageBusy{false};
static std::mutex g_manageMsgMtx;
static std::wstring g_manageMessage;
static std::vector<HWND> g_gated;
static bool g_drag = false; static ULONGLONG g_quiet = 0; static unsigned g_seenLog = ~0u;
static std::vector<std::pair<std::wstring, std::wstring>> g_rows;
static const wchar_t* kRows[] = {L"Model", L"Bluetooth address", L"RFCOMM channel", L"Serial number", L"Firmware (left)", L"Firmware (right)",
    L"Earbud link", L"Battery steps (L / R)", L"Charging", L"Noise control", L"EQ preset", L"Gaming mode", L"Dual connections",
    L"Response time", L"Connected for", L"Last data", L"Packets in / out"};
static const int N_ROWS = sizeof(kRows) / sizeof(kRows[0]);

static int S(int v) { return MulDiv(v, g_dpi, 96); }
static HWND mk(const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id = 0, bool gate = false) {
    HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), g_hwnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
    if (gate) g_gated.push_back(c);
    return c;
}
static HWND group(const wchar_t* t, int x, int y, int w, int h) { return mk(L"BUTTON", t, BS_GROUPBOX, x, y, w, h); }
static BOOL CALLBACK setFont(HWND c, LPARAM f) { SendMessageW(c, WM_SETFONT, f, TRUE); return TRUE; }
static std::shared_ptr<Device> cur() { std::lock_guard<std::mutex> l(g_devMtx); return g_dev; }
static void quiet() { g_quiet = GetTickCount64() + 1500; }
static int pct(int raw) {
    int step = std::max(0, std::min(BATTERY_MAX, raw));
    return (step * 100 + BATTERY_MAX / 2) / BATTERY_MAX;
}
static void setText(HWND h, const std::wstring& t) {
    wchar_t b[300] = {}; GetWindowTextW(h, b, 300);
    if (t != b) SetWindowTextW(h, t.c_str());
}
static bool firmwareSupportsGaming(const Info& in) {
    int major = 999, minor = 999;
    bool found = false;
    for (const std::string& fw : in.fw) {
        if (fw.empty()) continue;
        size_t dot = fw.find('.');
        if (dot == std::string::npos) continue;
        try {
            int fMajor = std::stoi(fw.substr(0, dot));
            int fMinor = std::stoi(fw.substr(dot + 1));
            if (fMajor < major || (fMajor == major && fMinor < minor)) { major = fMajor; minor = fMinor; }
            found = true;
        } catch (std::exception&) {}
    }
    return found && (major > 1 || (major == 1 && minor >= 60));
}

static void build() {
    group(L"Device", 12, 8, 420, 84);
    hCombo = mk(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, 24, 28, 230, 200, ID_COMBO);
    hScan = mk(L"BUTTON", L"Scan", BS_PUSHBUTTON | WS_TABSTOP, 262, 27, 60, 24, ID_SCAN);
    hConnect = mk(L"BUTTON", L"Connect", BS_DEFPUSHBUTTON | WS_TABSTOP, 330, 27, 86, 24, ID_CONNECT);
    hStatus = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, 24, 60, 392, 20);

    group(L"Battery", 12, 98, 420, 76);
    const wchar_t* side[2] = {L"Left", L"Right"};
    for (int i = 0; i < 2; i++) {
        mk(L"STATIC", side[i], SS_LEFT, 24, 124 + i * 26, 40, 18);
        hBar[i] = mk(PROGRESS_CLASSW, L"", PBS_SMOOTH, 68, 122 + i * 26, 230, 18);
        SendMessageW(hBar[i], PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        hBat[i] = mk(L"STATIC", L"-", SS_LEFT, 306, 124 + i * 26, 118, 18);
    }

    group(L"Sound", 12, 180, 420, 190);
    const wchar_t* amb[3] = {L"Noise cancelling", L"Transparency", L"Normal"};
    int ax[3] = {24, 160, 276}, aw[3] = {130, 110, 80};
    for (int i = 0; i < 3; i++) hAmb[i] = mk(L"BUTTON", amb[i], BS_AUTORADIOBUTTON | WS_TABSTOP | (i == 0 ? WS_GROUP : 0), ax[i], 202, aw[i], 20, ID_AMB + i, true);
    mk(L"STATIC", L"Noise cancelling type", SS_LEFT, 24, 238, 130, 18);
    hNc = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 160, 234, 170, 200, ID_NC, true);
    const wchar_t* nc[5] = {L"Adaptive", L"Manual", L"Transport", L"Indoor", L"Outdoor"};
    for (auto n : nc) SendMessageW(hNc, CB_ADDSTRING, 0, (LPARAM)n);
    hStrLbl = mk(L"STATIC", L"Strength", SS_LEFT, 24, 270, 70, 18);
    hStrTb = mk(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, 96, 264, 250, 30, 0, true);
    SendMessageW(hStrTb, TBM_SETRANGE, TRUE, MAKELPARAM(1, 5));
    hStrVal = mk(L"STATIC", L"1", SS_LEFT, 354, 270, 30, 18);
    hWind = mk(L"BUTTON", L"Wind noise reduction", BS_AUTOCHECKBOX | WS_TABSTOP, 24, 298, 160, 20, ID_WIND, true);
    hGaming = mk(L"BUTTON", L"Gaming", BS_AUTOCHECKBOX | WS_TABSTOP, 190, 298, 95, 20, ID_GAMING, true);
    hDual = mk(L"BUTTON", L"Dual connections", BS_AUTOCHECKBOX | WS_TABSTOP, 24, 330, 150, 20, ID_DUAL, true);
    hManage = mk(L"BUTTON", L"Manage...", BS_PUSHBUTTON | WS_TABSTOP, 302, 328, 100, 24, ID_MANAGE, true);

    group(L"Equalizer", 12, 376, 420, 238);
    hPreset = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 24, 398, 230, 300, ID_PRESET, true);
    for (auto& p : PRESETS) SendMessageW(hPreset, CB_ADDSTRING, 0, (LPARAM)p.name);
    SendMessageW(hPreset, CB_ADDSTRING, 0, (LPARAM)L"Custom");
    hFlat = mk(L"BUTTON", L"Reset to 0 dB", BS_PUSHBUTTON | WS_TABSTOP, 262, 397, 100, 24, ID_FLAT, true);
    const wchar_t* fr[8] = {L"100", L"200", L"400", L"800", L"1.6k", L"3.2k", L"6.4k", L"12.8k"};
    for (int i = 0; i < 8; i++) {
        int x = 24 + i * 49;
        hEq[i] = mk(TRACKBAR_CLASSW, L"", TBS_VERT | TBS_NOTICKS | WS_TABSTOP, x + 6, 432, 34, 120, 0, true);
        SendMessageW(hEq[i], TBM_SETRANGE, TRUE, MAKELPARAM(0, 120)); SendMessageW(hEq[i], TBM_SETPOS, TRUE, 60);
        hEqVal[i] = mk(L"STATIC", L"0.0", SS_CENTER, x, 554, 46, 16);
        mk(L"STATIC", fr[i], SS_CENTER, x, 574, 46, 16);
    }

    group(L"Diagnostics", 444, 8, 404, 370);
    hList = mk(WC_LISTVIEWW, L"", LVS_REPORT | LVS_NOSORTHEADER | LVS_SINGLESEL | WS_BORDER | WS_TABSTOP, 456, 28, 380, 340);
    SendMessageW(hList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW col = {}; col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = (LPWSTR)L"Property"; col.cx = S(140); ListView_InsertColumn(hList, 0, &col);
    col.pszText = (LPWSTR)L"Value"; col.cx = S(218); ListView_InsertColumn(hList, 1, &col);
    for (int i = 0; i < N_ROWS; i++) {
        LVITEMW it = {}; it.mask = LVIF_TEXT; it.iItem = i; it.pszText = (LPWSTR)kRows[i]; ListView_InsertItem(hList, &it);
    }
    g_rows.assign(N_ROWS, {});
    group(L"Activity", 444, 384, 404, 200);
    hLog = mk(L"LISTBOX", L"", LBS_NOSEL | WS_VSCROLL | WS_BORDER, 456, 404, 380, 140);
    hCopy = mk(L"BUTTON", L"Copy diagnostics", BS_PUSHBUTTON | WS_TABSTOP, 456, 552, 140, 26, ID_COPY, true);
    mk(L"STATIC", L"Close this window to release the earbuds for your phone.", SS_LEFT, 448, 594, 400, 18);

    NONCLIENTMETRICSW ncm = {}; ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    EnumChildWindows(g_hwnd, setFont, (LPARAM)CreateFontIndirectW(&ncm.lfMessageFont));
    for (HWND h : g_gated) EnableWindow(h, FALSE);
}

static int manageSelection() {
    return (int)ListView_GetNextItem(hManageList, -1, LVNI_SELECTED);
}

static std::vector<ULONGLONG> localBluetoothAddresses() {
    std::vector<ULONGLONG> addresses;
    BLUETOOTH_FIND_RADIO_PARAMS params = {}; params.dwSize = sizeof params;
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
    if (!find) return addresses;
    do {
        BLUETOOTH_RADIO_INFO info = {}; info.dwSize = sizeof info;
        if (BluetoothGetRadioInfo(radio, &info) == ERROR_SUCCESS) addresses.push_back(info.address.ullLong);
        CloseHandle(radio);
        radio = nullptr;
    } while (BluetoothFindNextRadio(find, &radio));
    BluetoothFindRadioClose(find);
    return addresses;
}

static bool isLocalBluetoothAddress(ULONGLONG address) {
    auto addresses = localBluetoothAddresses();
    return std::find(addresses.begin(), addresses.end(), address) != addresses.end();
}

static void updateManageActions() {
    auto d = cur();
    Info in = d ? d->snapshot() : Info{};
    bool ready = d && d->running && in.dualConnections && !g_manageBusy;
    int row = manageSelection();
    bool selected = ready && row >= 0 && row < (int)in.dualDevices.size();
    EnableWindow(hManageRefresh, ready);
    EnableWindow(hManageAction, selected);
    EnableWindow(hManageForget, selected && !in.dualDevices[row].connected);
    if (selected) setText(hManageAction, in.dualDevices[row].connected ? L"Disconnect" : L"Connect");
    if (!d || !d->running) {
        ListView_DeleteAllItems(hManageList);
        setText(hManageStatus, L"Not connected to earbuds.");
    } else if (!in.dualConnections) {
        ListView_DeleteAllItems(hManageList);
        setText(hManageStatus, L"Turn on Dual connections in the main window to manage saved devices.");
    }
}

static void renderManageDevices() {
    if (!hManageList) return;
    ListView_DeleteAllItems(hManageList);
    auto d = cur();
    if (!d || !d->running) setText(hManageStatus, L"Not connected to earbuds.");
    else {
        Info in = d->snapshot();
        if (!in.dualConnections) setText(hManageStatus, L"Turn on Dual connections in the main window to manage saved devices.");
        else {
            for (size_t i = 0; i < in.dualDevices.size(); i++) {
                const DualDevice& device = in.dualDevices[i];
                std::wstring name = widenUtf8(device.name);
                std::wstring address = macStr(macValue(device.address));
                std::wstring status = isLocalBluetoothAddress(macValue(device.address))
                    ? (device.connected ? L"This PC - Connected" : L"This PC - Saved / disconnected")
                    : (device.connected ? L"Connected" : L"Saved / disconnected");
                LVITEMW item = {}; item.mask = LVIF_TEXT; item.iItem = (int)i; item.pszText = (LPWSTR)name.c_str();
                ListView_InsertItem(hManageList, &item);
                ListView_SetItemText(hManageList, (int)i, 1, (LPWSTR)address.c_str());
                ListView_SetItemText(hManageList, (int)i, 2, (LPWSTR)status.c_str());
            }
            if (in.dualDevices.empty()) setText(hManageStatus, L"No saved devices were returned by the earbuds.");
        }
    }
    updateManageActions();
}

static void manageAsync(HWND wnd, std::function<std::wstring()> work) {
    if (g_manageBusy.exchange(true)) return;
    updateManageActions();
    std::thread([wnd, work = std::move(work)] {
        std::wstring result;
        try {
            result = work();
            logMsg(result);
        } catch (std::exception& e) {
            result = L"Error: " + widen(e.what());
            logMsg(L"Dual connections operation failed: " + widen(e.what()));
        }
        {
            std::lock_guard<std::mutex> l(g_manageMsgMtx);
            g_manageMessage = result;
        }
        g_manageBusy = false;
        if (IsWindow(wnd)) PostMessageW(wnd, WM_APP + 1, 0, 0);
    }).detach();
}

static void refreshManageDevices(HWND wnd) {
    auto d = cur();
    if (!d || !d->running) { setText(hManageStatus, L"Not connected to earbuds."); return; }
    if (!d->snapshot().dualConnections) { setText(hManageStatus, L"Turn on Dual connections in the main window first."); return; }
    manageAsync(wnd, [d] { d->refreshDualDevices(); return L"Dual connections device list refreshed"; });
}

static void manageSelectedDevice(HWND wnd, bool forget) {
    auto d = cur();
    if (!d || !d->running) return;
    Info in = d->snapshot();
    int row = manageSelection();
    if (!in.dualConnections || row < 0 || row >= (int)in.dualDevices.size()) return;
    DualDevice device = in.dualDevices[row];
    if (forget) {
        if (device.connected) return;
        std::wstring prompt = L"Forget " + widenUtf8(device.name) + L" (" + macStr(macValue(device.address)) + L") from the earbuds?";
        if (MessageBoxW(wnd, prompt.c_str(), L"Forget saved device", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        manageAsync(wnd, [d, device] {
            d->forgetDualDevice(device);
            d->refreshDualDevices();
            Info updated = d->snapshot();
            if (std::find_if(updated.dualDevices.begin(), updated.dualDevices.end(), [&](const DualDevice& x) {
                    return x.address == device.address;
                }) != updated.dualDevices.end())
                throw std::runtime_error("The earbuds still report the device after the forget request");
            return L"Forgot saved Dual connections device " + widenUtf8(device.name);
        });
        return;
    }
    bool connect = !device.connected;
    bool isThisPc = isLocalBluetoothAddress(macValue(device.address));
    if (!connect) {
        std::wstring prompt = isThisPc
            ? L"Disconnecting this PC will end Earwig's control session. Continue?"
            : L"Disconnect " + widenUtf8(device.name) + L"? If this is the PC running Earwig, the control session will end.";
        if (MessageBoxW(wnd, prompt.c_str(), isThisPc ? L"Disconnect this PC?" : L"Disconnect device?",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    }
    manageAsync(wnd, [d, device, connect, isThisPc] {
        d->setDualDeviceConnected(device, connect);
        if (connect || !isThisPc) {
            Sleep(500);
            d->refreshDualDevices();
            Info updated = d->snapshot();
            auto it = std::find_if(updated.dualDevices.begin(), updated.dualDevices.end(), [&](const DualDevice& x) {
                return x.address == device.address;
            });
            if (it == updated.dualDevices.end() || it->connected != connect)
                throw std::runtime_error("The refreshed device list did not confirm the requested connection state");
        }
        return connect ? L"Dual connections device connection confirmed" :
            (isThisPc ? L"Disconnect sent for this PC; the control session may close before list verification" :
                        L"Dual connections device disconnection confirmed");
    });
}

static LRESULT CALLBACK manageProc(HWND wnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_CREATE: {
        hManageList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER | WS_TABSTOP,
            S(10), S(10), S(488), S(220), wnd, (HMENU)(INT_PTR)ID_MANAGE_LIST, g_inst, nullptr);
        SendMessageW(hManageList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = {}; col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = (LPWSTR)L"Device"; col.cx = S(180); ListView_InsertColumn(hManageList, 0, &col);
        col.pszText = (LPWSTR)L"Bluetooth address"; col.cx = S(145); ListView_InsertColumn(hManageList, 1, &col);
        col.pszText = (LPWSTR)L"Status"; col.cx = S(150); ListView_InsertColumn(hManageList, 2, &col);
        hManageRefresh = CreateWindowExW(0, L"BUTTON", L"Refresh", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(10), S(245), S(82), S(26), wnd, (HMENU)(INT_PTR)ID_MANAGE_REFRESH, g_inst, nullptr);
        hManageAction = CreateWindowExW(0, L"BUTTON", L"Connect", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(102), S(245), S(96), S(26), wnd, (HMENU)(INT_PTR)ID_MANAGE_ACTION, g_inst, nullptr);
        hManageForget = CreateWindowExW(0, L"BUTTON", L"Forget", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(208), S(245), S(82), S(26), wnd, (HMENU)(INT_PTR)ID_MANAGE_FORGET, g_inst, nullptr);
        CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(416), S(245), S(82), S(26), wnd, (HMENU)(INT_PTR)ID_MANAGE_CLOSE, g_inst, nullptr);
        hManageStatus = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
            S(10), S(280), S(488), S(22), wnd, nullptr, g_inst, nullptr);
        NONCLIENTMETRICSW ncm = {}; ncm.cbSize = sizeof ncm;
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
        HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
        EnumChildWindows(wnd, setFont, (LPARAM)font);
        SetPropW(wnd, L"EarwigManageFont", font);
        SetTimer(wnd, 1, 500, nullptr);
        renderManageDevices();
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(w) == ID_MANAGE_REFRESH) refreshManageDevices(wnd);
        else if (LOWORD(w) == ID_MANAGE_ACTION) manageSelectedDevice(wnd, false);
        else if (LOWORD(w) == ID_MANAGE_FORGET) manageSelectedDevice(wnd, true);
        else if (LOWORD(w) == ID_MANAGE_CLOSE) DestroyWindow(wnd);
        return 0;
    case WM_NOTIFY:
        if (((NMHDR*)l)->idFrom == ID_MANAGE_LIST && ((NMHDR*)l)->code == LVN_ITEMCHANGED) updateManageActions();
        return 0;
    case WM_TIMER:
        updateManageActions();
        return 0;
    case WM_APP + 1:
        renderManageDevices();
        {
            std::lock_guard<std::mutex> l(g_manageMsgMtx);
            setText(hManageStatus, g_manageMessage);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(wnd); return 0;
    case WM_DESTROY:
        KillTimer(wnd, 1);
        if (g_manageWnd == wnd) g_manageWnd = nullptr;
        hManageList = hManageStatus = hManageRefresh = hManageAction = hManageForget = nullptr;
        return 0;
    case WM_NCDESTROY: {
        HFONT font = (HFONT)RemovePropW(wnd, L"EarwigManageFont");
        if (font) DeleteObject(font);
        return DefWindowProcW(wnd, msg, w, l);
    }
    }
    return DefWindowProcW(wnd, msg, w, l);
}

static void openManageWindow() {
    if (g_manageWnd) { SetForegroundWindow(g_manageWnd); return; }
    g_manageWnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"EarwigManageDualConnections",
        L"Manage Dual Connections", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(524), S(360), g_hwnd, nullptr, g_inst, nullptr);
    if (!g_manageWnd) { logMsg(L"Could not open Dual connections manager"); return; }
    ShowWindow(g_manageWnd, SW_SHOW);
    refreshManageDevices(g_manageWnd);
}

static void refresh() {
    auto d = cur();
    bool busy = g_busy;
    if (d && !d->running && !busy) {  // connection dropped
        { std::lock_guard<std::mutex> l(g_devMtx); g_dev.reset(); }
        setStatus(L"Connection lost"); logMsg(L"Connection lost"); d.reset();
    }
    bool conn = d && d->running;
    setText(hConnect, conn ? L"Disconnect" : L"Connect");
    EnableWindow(hConnect, !busy); EnableWindow(hCombo, !conn && !busy); EnableWindow(hScan, !conn && !busy);
    { std::lock_guard<std::mutex> l(g_uiMtx); setText(hStatus, g_status.empty() ? L"Not connected" : g_status); }

    if (g_devChanged.exchange(false)) {
        std::vector<Dev> v; { std::lock_guard<std::mutex> l(g_uiMtx); v = g_devices; }
        SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
        int sel = -1;
        for (size_t i = 0; i < v.size(); i++) {
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)(v[i].name + L"  (" + macStr(v[i].addr) + L")").c_str());
            if (v[i].addr == g_wantSelect) sel = (int)i;
        }
        if (sel >= 0) SendMessageW(hCombo, CB_SETCURSEL, sel, 0);
    }

    for (HWND h : g_gated) EnableWindow(h, conn);
    if (!conn) {
        for (int i = 0; i < 2; i++) { SendMessageW(hBar[i], PBM_SETPOS, 0, 0); setText(hBat[i], L"-"); }
        for (int i = 0; i < N_ROWS; i++) g_rows[i].second.clear();
    } else {
        Info in = d->snapshot();
        for (int i = 0; i < 2; i++) {
            int p = pct(in.bat[i]);
            SendMessageW(hBar[i], PBM_SETPOS, p < 0 ? 0 : p, 0);
            setText(hBat[i], (p < 0 ? std::wstring(L"unknown") : wfmt(L"%d%%", p)) + (in.chg[i] ? L"  charging" : L""));
        }
        int amb = in.sound[S_AMBIENT], mode = in.sound[S_NC_MODE], scene = in.sound[S_SCENE];
        int ncIdx = mode == 1 ? 0 : mode == 0 ? 1 : scene == 0 ? 2 : scene == 2 ? 3 : 4;
        bool manual = amb == 0 && mode == 0;
        EnableWindow(hNc, amb == 0); EnableWindow(hWind, amb != 2);
        EnableWindow(hGaming, firmwareSupportsGaming(in));
        EnableWindow(hDual, true);
        for (HWND h : {hStrLbl, hStrTb, hStrVal}) ShowWindow(h, manual ? SW_SHOW : SW_HIDE);
        if (!g_drag && GetTickCount64() > g_quiet) {
            if (amb <= 2) CheckRadioButton(g_hwnd, ID_AMB, ID_AMB + 2, ID_AMB + amb);
            SendMessageW(hNc, CB_SETCURSEL, ncIdx, 0);
            int lvl = std::max(1, std::min(5, in.sound[S_LEVELS] >> 4));
            SendMessageW(hStrTb, TBM_SETPOS, TRUE, lvl); setText(hStrVal, std::to_wstring(lvl));
            CheckDlgButton(g_hwnd, ID_WIND, (in.sound[S_WIND] & 1) && amb != 2 ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(g_hwnd, ID_GAMING, in.gamingMode ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(g_hwnd, ID_DUAL, in.dualConnections ? BST_CHECKED : BST_UNCHECKED);
            int pi = N_PRESETS;
            for (int i = 0; i < N_PRESETS; i++) if (PRESETS[i].id == in.preset) pi = i;
            SendMessageW(hPreset, CB_SETCURSEL, pi, 0);
            for (int i = 0; i < 8; i++) {
                SendMessageW(hEq[i], TBM_SETPOS, TRUE, 60 - in.bands[i]);
                setText(hEqVal[i], wfmt(L"%+.1f", in.bands[i] / 10.0));
            }
        }
        long long now = time(nullptr);
        static const wchar_t* ambN[3] = {L"Noise cancelling", L"Transparency", L"Normal"};
        static const wchar_t* ncN[5] = {L"Adaptive", L"Manual", L"Transport", L"Indoor", L"Outdoor"};
        std::wstring noise = amb <= 2 ? ambN[amb] : L"Unknown";
        if (amb == 0) noise += std::wstring(L" - ") + ncN[ncIdx];
        std::wstring eq = in.preset == CUSTOM_EQ_ID ? L"Custom" : L"Unknown";
        for (int i = 0; i < N_PRESETS; i++) if (PRESETS[i].id == in.preset) eq = PRESETS[i].name;
        std::wstring v[N_ROWS] = {
            d->name, macStr(d->addr), std::to_wstring(d->port.load()), widen(in.sn), widen(in.fw[0]), widen(in.fw[1]),
            in.tws ? L"Both earbuds linked" : L"One earbud only", wfmt(L"%d / %d", in.bat[0], in.bat[1]),
            wfmt(L"L %ls, R %ls", in.chg[0] ? L"yes" : L"no", in.chg[1] ? L"yes" : L"no"), noise, eq,
            firmwareSupportsGaming(in) ? (in.gamingMode ? L"On" : L"Off") : L"Unsupported",
            in.dualConnections ? L"On" : L"Off",
            d->rtt < 0 ? L"-" : wfmt(L"%d ms", d->rtt.load()), dur(now - d->since),
            d->lastPkt ? dur(now - d->lastPkt) + L" ago" : L"-", wfmt(L"%ld / %ld", d->pin.load(), d->pout.load())};
        for (int i = 0; i < N_ROWS; i++) g_rows[i].second = v[i];
    }
    for (int i = 0; i < N_ROWS; i++) {
        g_rows[i].first = kRows[i];
        wchar_t b[300] = {}; ListView_GetItemText(hList, i, 1, b, 300);
        if (g_rows[i].second != b) ListView_SetItemText(hList, i, 1, (LPWSTR)g_rows[i].second.c_str());
    }
    unsigned seq; std::deque<std::wstring> lg;
    { std::lock_guard<std::mutex> l(g_uiMtx); seq = g_logSeq; if (seq != g_seenLog) lg = g_log; }
    if (seq != g_seenLog) {
        g_seenLog = seq; SendMessageW(hLog, LB_RESETCONTENT, 0, 0);
        for (auto& s : lg) SendMessageW(hLog, LB_ADDSTRING, 0, (LPARAM)s.c_str());
    }
}

static void copyDiagnostics() {
    std::wstring t = L"Earwig diagnostics (Soundcore R50i NC)\r\n";
    for (auto& r : g_rows) t += r.first + L": " + r.second + L"\r\n";
    if (auto d = cur()) {
        Info in = d->snapshot(); t += L"\r\nRaw state packet:\r\n";
        for (uint8_t b : in.raw) t += wfmt(L"%02x ", b);
        t += wfmt(L"\r\n\r\nSound bytes:\r\n");
        for (uint8_t b : in.sound) t += wfmt(L"%02x ", b);
        t += L"\r\n\r\nDual connections devices:\r\n";
        for (const DualDevice& device : in.dualDevices)
            t += (device.connected ? L"Connected" : L"Saved / disconnected") + std::wstring(L"  ") +
                 widenUtf8(device.name) + L"  " + macStr(macValue(device.address)) + L"\r\n";
    }
    { std::lock_guard<std::mutex> l(g_uiMtx); t += L"\r\nActivity:\r\n"; for (auto& s : g_log) t += s + L"\r\n"; }
    if (!OpenClipboard(g_hwnd)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
    if (h) { memcpy(GlobalLock(h), t.c_str(), (t.size() + 1) * sizeof(wchar_t)); GlobalUnlock(h); SetClipboardData(CF_UNICODETEXT, h); }
    CloseClipboard();
    logMsg(L"Diagnostics copied to the clipboard");
}

static void onCommand(int id, int code) {
    auto d = cur();
    if (id == ID_SCAN && code == BN_CLICKED) { setStatus(L"Scanning..."); scanAsync(false); }
    else if (id == ID_MANAGE && code == BN_CLICKED) openManageWindow();
    else if (id == ID_CONNECT && code == BN_CLICKED) {
        if (d && d->running) {
            runAsync([] {
                std::shared_ptr<Device> old; { std::lock_guard<std::mutex> l(g_devMtx); old = std::move(g_dev); }
                old.reset(); setStatus(L"Not connected"); logMsg(L"Disconnected");
            });
            return;
        }
        int sel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
        std::vector<Dev> v; { std::lock_guard<std::mutex> l(g_uiMtx); v = g_devices; }
        if (sel >= 0 && sel < (int)v.size()) connectAsync(v[sel].addr, v[sel].name);
        else {
            wchar_t b[200] = {}; GetWindowTextW(hCombo, b, 200);
            ULONGLONG a = parseMac(b);
            if (a) connectAsync(a, L"Soundcore earbuds");
            else setStatus(L"No device selected. Press Scan, or type the MAC address.");
        }
    }
    else if (!d || !d->running) return;
    else if (id >= ID_AMB && id <= ID_AMB + 2 && code == BN_CLICKED) { quiet(); int v = id - ID_AMB; runAsync([d, v] { d->setAmbient(v); }); }
    else if (id == ID_NC && code == CBN_SELCHANGE) { quiet(); int v = (int)SendMessageW(hNc, CB_GETCURSEL, 0, 0); runAsync([d, v] { d->setNc(v); }); }
    else if (id == ID_WIND && code == BN_CLICKED) { quiet(); bool on = IsDlgButtonChecked(g_hwnd, ID_WIND) == BST_CHECKED; runAsync([d, on] { d->setWind(on); }); }
    else if (id == ID_GAMING && code == BN_CLICKED) { quiet(); bool on = IsDlgButtonChecked(g_hwnd, ID_GAMING) == BST_CHECKED; runAsync([d, on] { d->setGamingMode(on); }); }
    else if (id == ID_DUAL && code == BN_CLICKED) { quiet(); bool on = IsDlgButtonChecked(g_hwnd, ID_DUAL) == BST_CHECKED; runAsync([d, on] { d->setDualConnections(on); }); }
    else if (id == ID_PRESET && code == CBN_SELCHANGE) {
        int v = (int)SendMessageW(hPreset, CB_GETCURSEL, 0, 0);
        if (v >= 0 && v < N_PRESETS) { quiet(); runAsync([d, v] { d->setPreset(v); }); }
    }
    else if (id == ID_FLAT && code == BN_CLICKED) { quiet(); runAsync([d] { int z[8] = {}; d->setCustomEq(z); }); }
    else if (id == ID_COPY && code == BN_CLICKED) copyDiagnostics();
}

static void onScroll(HWND tb, int code) {
    if (code == TB_THUMBTRACK) g_drag = true;
    for (int i = 0; i < 8; i++) if (tb == hEq[i]) {
        int tenths = 60 - (int)SendMessageW(tb, TBM_GETPOS, 0, 0);
        setText(hEqVal[i], wfmt(L"%+.1f", tenths / 10.0));
    }
    if (tb == hStrTb) setText(hStrVal, std::to_wstring(SendMessageW(tb, TBM_GETPOS, 0, 0)));
    if (code != TB_ENDTRACK) return;
    g_drag = false; quiet();
    auto d = cur(); if (!d || !d->running) return;
    if (tb == hStrTb) { int lvl = (int)SendMessageW(tb, TBM_GETPOS, 0, 0); runAsync([d, lvl] { d->setStrength(lvl); }); return; }
    for (int i = 0; i < 8; i++) if (tb == hEq[i]) {
        int t[8]; for (int k = 0; k < 8; k++) t[k] = 60 - (int)SendMessageW(hEq[k], TBM_GETPOS, 0, 0);
        std::vector<int> v(t, t + 8);
        runAsync([d, v] { d->setCustomEq(v.data()); });
    }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: g_hwnd = h; build(); SetTimer(h, 1, 1000, nullptr); scanAsync(true); refresh(); return 0;
    case WM_TIMER: refresh(); return 0;
    case WM_COMMAND: onCommand(LOWORD(w), HIWORD(w)); return 0;
    case WM_VSCROLL: case WM_HSCROLL: onScroll((HWND)l, LOWORD(w)); return 0;
    case WM_DESTROY: {
        KillTimer(h, 1);
        if (g_manageWnd) DestroyWindow(g_manageWnd);
        std::shared_ptr<Device> old; { std::lock_guard<std::mutex> g(g_devMtx); old = std::move(g_dev); }
        old.reset();  // releases the earbuds
        PostQuitMessage(0); return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show) {
    g_inst = inst;
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES}; InitCommonControlsEx(&ic);
    HDC dc = GetDC(nullptr); g_dpi = GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(nullptr, dc);
    WNDCLASSW wc = {}; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"SoundcoreR50i";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);
    WNDCLASSW mwc = {}; mwc.lpfnWndProc = manageProc; mwc.hInstance = inst;
    mwc.lpszClassName = L"EarwigManageDualConnections";
    mwc.hCursor = LoadCursor(nullptr, IDC_ARROW); mwc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&mwc);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, S(860), S(624)}; AdjustWindowRect(&r, style, FALSE);
    HWND w = CreateWindowW(wc.lpszClassName, L"Earwig", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    ShowWindow(w, show); UpdateWindow(w);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(w, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    WSACleanup();
    return 0;
}
