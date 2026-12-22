// MBusConfBox - eingebauter M-Bus-Simulator ("SIM")
//
// Ein gedachter Strang mit sechs Zaehlern und zwei Relay-Impulsadaptern (PadPuls M2 mit zwei Kanaelen,
// PadPuls M1), damit sich die Oberflaeche ohne Pegelwandler ausprobieren laesst. Der Zustand (Adressen, IDs, Baudraten, Zaehlerstaende) gilt fuer die ganze Programmsitzung.
// Antworten mehrerer Zaehler werden wie auf dem echten Bus bitweise UND-verknuepft (Kollision), auch das Paritaetsbit.
// Fuer die Fehlersuche lassen sich typische Fehlerbilder nachstellen (SetSimulatorFault).
#include "port.h"
#include "mbus.h"
#include <algorithm>
#include <atomic>
#include <ctime>
#include <deque>
#include <mutex>

namespace port {

namespace {

using mbus::Bytes;

struct Device {
    int primary;
    uint8_t id[4];
    uint16_t man;
    uint8_t ver, med;
    int kind;                   // 0 Waerme, 1 Wasser, 2 Impulsadapter, 3 Strom (zwei Telegramme),
                                // 4 PadPuls M2 (ein Eintrag je Kanal), 5 PadPuls M1
    int baud = 2400;
    bool selected = false;
    int lastFcb = -1, tele = 0;
    uint8_t access = 0;
    uint64_t counter1 = 0, counter2 = 0;
    uint8_t vif1 = 0x13, vif2 = 0x13;
    bool shortTele = false, writeProtected = false;
    // PadPuls
    int channel = 0;            // Kanal (0 = Port 1)
    int num = 1, den = 1;       // Impulswertigkeit
    uint64_t due = 0;           // Stichtagswert
    uint64_t monthly[15]{};     // Monatswerte (Langtelegramm)
};

// Einstellungen, die fuer alle Kanaele des PadPuls M2 gemeinsam gelten
struct RelayBox {
    bool protect = false, longTele = false, tariffA = false, sampleLong = true;
    int selPort = 0;            // Kanal, der an Adresse 254 antwortet
    long long clockOffset = 0;  // Uhr des Geraets minus PC-Uhr, Sekunden
    int lastDue[3] = { 31, 12, 2025 }, nextDue[3] = { 31, 12, 2026 };
};

std::mutex g_mx;
std::vector<Device> g_dev;
RelayBox g_rbox;
std::atomic<int> g_fault{ 0 };
uint32_t g_rng = 12345;                         // eigener Zufall: im Selbsttest wiederholbar (unter g_mx)

int Rnd(int n)
{
    g_rng = g_rng * 1103515245u + 12345u;
    return (int)((g_rng >> 8) % (uint32_t)n);
}

SimFault Fault() { return (SimFault)g_fault.load(); }

// Geraete in g_dev: 0..3 = Primaeradressen 1..4, 4 und 5 = zwei neue Zaehler an Adresse 0
bool Present(const Device& d)
{
    return Fault() != SimFault::Single || &d == &g_dev[1];
}

void SetId(Device& d, uint32_t bcd)
{
    for (int i = 0; i < 4; ++i) d.id[i] = (uint8_t)(bcd >> (8 * i));
}

uint16_t Man(const wchar_t* s)
{
    uint16_t c = 0;
    mbus::ManufacturerCode(s, c);
    return c;
}

void InitBus()
{
    if (!g_dev.empty()) return;
    auto add = [](int pri, uint32_t idBcd, const wchar_t* man, uint8_t ver, uint8_t med, int kind, uint64_t c1, uint64_t c2) {
        Device d{};
        d.primary = pri;
        SetId(d, idBcd);
        d.man = Man(man);
        d.ver = ver;
        d.med = med;
        d.kind = kind;
        d.counter1 = c1;
        d.counter2 = c2;
        d.baud = 2400;
        d.lastFcb = -1;
        d.vif1 = d.vif2 = 0x13;
        g_dev.push_back(d);
    };
    add(1, 0x10203040, L"JBX", 0x01, 0x04, 0, 12345, 98765);        // Waermezaehler
    add(2, 0x20304050, L"JBX", 0x02, 0x07, 1, 456789, 0);           // Wasserzaehler
    add(3, 0x30405060, L"REL", 0x21, 0x07, 2, 1500, 27);            // Impulsadapter mit zwei Eingaengen (kein PadPuls)
    add(4, 0x40506070, L"JBX", 0x03, 0x02, 3, 12345678, 0);         // Stromzaehler, zwei Telegramme
    add(0, 0x12345601, L"JBX", 0x02, 0x07, 1, 1000, 0);             // zwei neue Zaehler ohne Primaeradresse
    add(0, 0x12345602, L"JBX", 0x02, 0x16, 1, 2000, 0);
    // PadPuls M2: Kanal 1 Wasser (1 Impuls = 10 l), Kanal 2 Strom (64 Impulse je kWh); PadPuls M1: Gas
    add(11, 0x76543201, L"REL", 0x42, 0x07, 4, 4512, 0);
    add(12, 0x76543202, L"REL", 0x42, 0x02, 4, 78346, 0);
    add(13, 0x24681301, L"REL", 0x08, 0x03, 5, 1234567, 0);
    Device& c1 = g_dev[6];
    Device& c2 = g_dev[7];
    Device& m1 = g_dev[8];
    c1.vif1 = 0x14;
    c1.due = 4100;
    c2.channel = 1;
    c2.vif1 = 0x06;
    c2.den = 64;
    c2.due = 77001;
    m1.vif1 = 0x14;
    m1.num = 1;
    m1.den = 1;
    for (int k = 0; k < 15; ++k) {
        c1.monthly[k] = 4100 - 25 * (uint64_t)k;
        c2.monthly[k] = 77001 - 400 * (uint64_t)k;
    }
}

// Gerade Paritaet: Das Paritaetsbit ist 1, wenn das Zeichen eine ungerade Zahl Einsen hat
uint8_t Odd(uint8_t x)
{
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return x & 1;
}

void PutBcd(Bytes& b, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i) {
        uint8_t lo = (uint8_t)(v % 10);
        v /= 10;
        uint8_t hi = (uint8_t)(v % 10);
        v /= 10;
        b.push_back((uint8_t)(hi << 4 | lo));
    }
}

void PutDateTime(Bytes& b)
{
    time_t t = time(nullptr);
    tm l{};
    localtime_s(&l, &t);
    int y = l.tm_year % 100;
    b.push_back((uint8_t)(l.tm_min & 0x3F));
    b.push_back((uint8_t)(l.tm_hour & 0x1F));
    b.push_back((uint8_t)((l.tm_mday & 0x1F) | ((y & 7) << 5)));
    b.push_back((uint8_t)(((l.tm_mon + 1) & 0x0F) | ((y >> 3) << 4)));
}

void PutDate(Bytes& b, int d, int m, int y)
{
    y %= 100;
    b.push_back((uint8_t)((d & 0x1F) | ((y & 7) << 5)));
    b.push_back((uint8_t)((m & 0x0F) | ((y >> 3) << 4)));
}

// Uhr des PadPuls (PC-Uhr plus Verschiebung) im Typ F
void PutRelayClock(Bytes& b)
{
    __time64_t t = _time64(nullptr) + g_rbox.clockOffset;
    tm l{};
    _localtime64_s(&l, &t);
    int y = l.tm_year % 100;
    b.push_back((uint8_t)(l.tm_min & 0x3F));
    b.push_back((uint8_t)(l.tm_hour & 0x1F));
    b.push_back((uint8_t)((l.tm_mday & 0x1F) | ((y & 7) << 5)));
    b.push_back((uint8_t)(((l.tm_mon + 1) & 0x0F) | ((y >> 3) << 4)));
}

void Today(int out[3])
{
    __time64_t t = _time64(nullptr) + g_rbox.clockOffset;
    tm l{};
    _localtime64_s(&l, &t);
    out[0] = l.tm_mday;
    out[1] = l.tm_mon + 1;
    out[2] = 1900 + l.tm_year;
}

uint64_t ReadBcd(const uint8_t* p, int n)
{
    uint64_t v = 0;
    for (int k = n - 1; k >= 0; --k) v = v * 100 + (p[k] >> 4) * 10 + (p[k] & 15);
    return v;
}

bool Matches(const Device& d, const uint8_t* p)     // Auswahlmuster mit Platzhaltern
{
    for (int i = 0; i < 4; ++i)
        for (int s = 0; s < 8; s += 4) {
            int want = (p[i] >> s) & 15;
            if (want != 15 && want != ((d.id[i] >> s) & 15)) return false;
        }
    uint16_t man = (uint16_t)(p[4] | p[5] << 8);
    if (man != 0xFFFF && man != d.man) return false;
    if (p[6] != 0xFF && p[6] != d.ver) return false;
    if (p[7] != 0xFF && p[7] != d.med) return false;
    return true;
}

Bytes Response(Device& d)
{
    Bytes data(d.id, d.id + 4);
    data.push_back((uint8_t)(d.man & 0xFF));
    data.push_back((uint8_t)(d.man >> 8));
    data.push_back(d.ver);
    data.push_back(d.med);
    data.push_back(d.access++);
    uint8_t status = 0x00;
    if (d.kind == 4 && g_rbox.protect) status = 0x80;           // PadPuls: Bit 7 = schreibgeschuetzt
    if (d.kind == 5 && d.writeProtected) status = 0x80;
    data.push_back(status);
    data.push_back(0x00);           // Signatur
    data.push_back(0x00);
    switch (d.kind) {
    case 0:
        data.insert(data.end(), { 0x0C, 0x06 }), PutBcd(data, d.counter1, 4);
        data.insert(data.end(), { 0x0C, 0x14 }), PutBcd(data, d.counter2, 4);
        data.insert(data.end(), { 0x0B, 0x2D }), PutBcd(data, 123, 3);
        data.insert(data.end(), { 0x0B, 0x3B }), PutBcd(data, 1250, 3);
        data.insert(data.end(), { 0x0A, 0x5A }), PutBcd(data, 652, 2);
        data.insert(data.end(), { 0x0A, 0x5E }), PutBcd(data, 421, 2);
        data.insert(data.end(), { 0x0A, 0x62 }), PutBcd(data, 231, 2);
        data.insert(data.end(), { 0x04, 0x6D }), PutDateTime(data);
        data.insert(data.end(), { 0x4C, 0x06 }), PutBcd(data, 11000, 4);
        data.insert(data.end(), { 0x42, 0x6C }), PutDate(data, 31, 12, 2025);
        data.insert(data.end(), { 0x02, 0xFD, 0x17, 0x00, 0x00 });
        break;
    case 1:
        data.insert(data.end(), { 0x0C, 0x13 }), PutBcd(data, d.counter1, 4);
        data.insert(data.end(), { 0x04, 0x6D }), PutDateTime(data);
        data.insert(data.end(), { 0x4C, 0x13 }), PutBcd(data, d.counter1 * 9 / 10, 4);
        data.insert(data.end(), { 0x42, 0x6C }), PutDate(data, 31, 12, 2025);
        data.insert(data.end(), { 0x0F, 0x01, 0x02, 0x03 });
        break;
    case 2:
        data.insert(data.end(), { 0x0C, d.vif1 }), PutBcd(data, d.counter1, 4);
        data.insert(data.end(), { 0x8C, 0x40, d.vif2 }), PutBcd(data, d.counter2, 4);
        if (!d.shortTele) {
            data.insert(data.end(), { 0x04, 0x6D }), PutDateTime(data);
            data.insert(data.end(), { 0x4C, d.vif1 }), PutBcd(data, d.counter1 / 2, 4);
            data.insert(data.end(), { 0xCC, 0x40, d.vif2 }), PutBcd(data, d.counter2 / 2, 4);
            data.insert(data.end(), { 0x42, 0x6C }), PutDate(data, 31, 12, 2025);
        }
        break;
    case 3:
        if (d.tele == 0) {
            data.insert(data.end(), { 0x0E, 0x03 }), PutBcd(data, d.counter1, 6);
            data.insert(data.end(), { 0x0B, 0x2B }), PutBcd(data, 1234, 3);
            data.push_back(0x1F);                                  // weitere Telegramme folgen
        } else {
            data.insert(data.end(), { 0x0B, 0xFD, 0x48 }), PutBcd(data, 2301, 3);
            data.insert(data.end(), { 0x0B, 0xFD, 0x5A }), PutBcd(data, 534, 3);
            data.insert(data.end(), { 0x04, 0x6D }), PutDateTime(data);
        }
        break;
    case 4: {                                                    // PadPuls M2, Aufbau nach Handbuch
        data.insert(data.end(), { 0x0C, d.vif1 }), PutBcd(data, d.counter1, 4);
        data.insert(data.end(), { 0x04, 0x6D }), PutRelayClock(data);
        data.insert(data.end(), { 0x42, 0x6C }), PutDate(data, g_rbox.lastDue[0], g_rbox.lastDue[1], g_rbox.lastDue[2]);
        data.insert(data.end(), { 0x4C, d.vif1 }), PutBcd(data, d.due, 4);
        data.insert(data.end(), { 0x42, 0xEC, 0x7E }), PutDate(data, g_rbox.nextDue[0], g_rbox.nextDue[1], g_rbox.nextDue[2]);
        if (g_rbox.longTele) {
            data.insert(data.end(), { 0x0C, 0x78 }), PutBcd(data, 765432, 4);
            for (int k = 0; k < 15; ++k) {                       // Speicher 8..22
                int st = 8 + k;
                data.insert(data.end(), { (uint8_t)((st & 1) ? 0xCC : 0x8C), (uint8_t)(st >> 1), d.vif1 });
                PutBcd(data, d.monthly[k], 4);
            }
            data.insert(data.end(), { 0x0D, 0xFD, 0x0F, 0x03, '2', '.', '2' });
            data.insert(data.end(), { 0x01, 0xFD, 0x17, 0x00 });
        }
        uint8_t info = (uint8_t)(d.channel & 3);
        if (g_rbox.tariffA) info |= 0x10;
        if (g_rbox.sampleLong) info |= 0x40;
        data.push_back(0x0F);
        data.push_back(info);
        PutBcd(data, (uint64_t)d.num, 1);
        data.push_back((uint8_t)(d.den == 256 ? 0 : d.den));
        data.push_back(0x00);                                    // Portstatus
        break;
    }
    case 5:                                                      // PadPuls M1: Stand binaer, 6 Byte
        data.insert(data.end(), { 0x06, d.vif1 });
        for (int k = 0; k < 6; ++k) data.push_back((uint8_t)(k < 5 ? d.counter1 >> (8 * k) : 0));
        data.insert(data.end(), { 0x0F, 0x01, (uint8_t)d.num, (uint8_t)d.den });
        break;
    }
    return mbus::MakeLong(0x08, (uint8_t)(d.primary), 0x72, data);
}

void ApplyData(Device& d, const Bytes& b)
{
    size_t i = 0;
    while (i + 1 < b.size()) {
        uint8_t dif = b[i], vif = b[i + 1];
        if (dif == 0x0F && vif == 0x55) {                         // Schreibschutz (Relay)
            d.writeProtected = true;
            return;
        }
        if (d.writeProtected) return;
        if (dif == 0x01 && vif == 0x7A && i + 2 < b.size()) {
            d.primary = b[i + 2];
            i += 3;
        } else if (dif == 0x0C && vif == 0x79 && i + 5 < b.size()) {
            std::copy(b.begin() + i + 2, b.begin() + i + 6, d.id);
            i += 6;
        } else if (dif == 0x07 && vif == 0x79 && i + 9 < b.size()) {
            std::copy(b.begin() + i + 2, b.begin() + i + 6, d.id);
            uint16_t man = (uint16_t)(b[i + 6] | b[i + 7] << 8);
            if (man != 0xFFFF) d.man = man;
            if (b[i + 8] != 0xFF) d.ver = b[i + 8];
            if (b[i + 9] != 0xFF) d.med = b[i + 9];
            i += 10;
        } else if ((dif == 0x0C || dif == 0x8C) && (vif <= 0x1F || vif == 0x6E || vif == 0x7E)) {   // Zaehlerstand setzen
            bool second = dif == 0x8C;
            size_t p = i + (second ? 3 : 2);
            if (second && (i + 2 >= b.size() || b[i + 1] != 0x40)) return;
            if (second) vif = b[i + 2];
            if (p + 4 > b.size()) return;
            uint64_t v = 0;
            for (int k = 3; k >= 0; --k) v = v * 100 + (b[p + k] >> 4) * 10 + (b[p + k] & 15);
            if (d.kind == 2) {
                (second ? d.counter2 : d.counter1) = v;
                (second ? d.vif2 : d.vif1) = vif;
            } else {
                d.counter1 = v;
            }
            i = p + 4;
        } else {
            return;                                               // Rest wird nicht ausgewertet, aber bestaetigt
        }
    }
}

// SND_UD an einen PadPuls M2 (Aufbau nach Handbuch). Ohne 0F-Anhang wird nichts uebernommen,
// der Zaehlerstand nur an Telegrammposition 24 (Datenindex 16).
void ApplyRelay(Device& d, const Bytes& b)
{
    if (b.size() == 2 && b[0] == 0x0F && b[1] == 0x55) {
        g_rbox.protect = true;
        return;
    }
    size_t i = 0;
    if (b.size() >= 3 && b[0] == 0x01 && b[1] == 0x7F) {
        g_rbox.selPort = b[2] & 1;
        i = 3;
    }
    if (g_rbox.protect) return;
    int primary = -1, vif = -1, num = -1, den = -1, opt = -1;
    uint8_t id[4]{}, med = 0;
    bool haveId = false, haveCounter = false, haveClock = false, haveDue = false;
    uint64_t counter = 0;
    uint8_t clock[4]{}, due[2]{};
    while (i + 1 < b.size()) {
        const uint8_t dif = b[i], vf = b[i + 1];
        if (dif == 0x01 && vf == 0x7A && i + 2 < b.size()) {
            primary = b[i + 2];
            i += 3;
        } else if (dif == 0x07 && vf == 0x79 && i + 9 < b.size()) {
            std::copy(b.begin() + i + 2, b.begin() + i + 6, id);
            med = b[i + 9];
            haveId = true;
            i += 10;
        } else if (dif == 0x0C && (vf <= 0x1F || vf == 0x6E) && i + 5 < b.size()) {
            if (i == 16) {
                vif = vf;
                counter = ReadBcd(&b[i + 2], 4);
                haveCounter = true;
            }
            i += 6;
        } else if (dif == 0x04 && vf == 0x6D && i + 5 < b.size()) {
            std::copy(b.begin() + i + 2, b.begin() + i + 6, clock);
            haveClock = true;
            i += 6;
        } else if (dif == 0x42 && vf == 0x6C && i + 3 < b.size()) {
            due[0] = b[i + 2];
            due[1] = b[i + 3];
            haveDue = true;
            i += 4;
        } else if (dif == 0x0F && i + 3 < b.size()) {
            opt = b[i + 1];
            num = (int)ReadBcd(&b[i + 2], 1);
            den = b[i + 3] ? b[i + 3] : 256;
            break;
        } else {
            return;                                               // unbekannter Aufbau: nichts uebernehmen
        }
    }
    if (opt < 0) return;
    if (primary >= 0) d.primary = primary;
    if (haveId) {
        std::copy(id, id + 4, d.id);
        d.med = med;
    }
    if (haveCounter) {
        d.counter1 = counter;
        d.vif1 = (uint8_t)vif;
    }
    if (haveClock) {
        tm l{};
        l.tm_min = clock[0] & 0x3F;
        l.tm_hour = clock[1] & 0x1F;
        l.tm_mday = clock[2] & 0x1F;
        l.tm_mon = (clock[3] & 0x0F) - 1;
        l.tm_year = 100 + (((clock[2] & 0xE0) >> 5) | ((clock[3] & 0xF0) >> 1));
        l.tm_isdst = -1;
        __time64_t t = _mktime64(&l);
        if (t > 0) g_rbox.clockOffset = (long long)(t - _time64(nullptr));
    }
    if (haveDue) {
        g_rbox.nextDue[0] = due[0] & 0x1F;
        g_rbox.nextDue[1] = due[1] & 0x0F;
        g_rbox.nextDue[2] = 2000 + (((due[0] & 0xE0) >> 5) | ((due[1] & 0xF0) >> 1));
    }
    g_rbox.tariffA = (opt & 0x10) != 0;
    g_rbox.sampleLong = (opt & 0x40) != 0;
    d.num = num;
    d.den = den;
}

// SND_UD an einen PadPuls M1: immer das ganze Einstell-Telegramm
void ApplyM1(Device& d, const Bytes& b)
{
    if (b.size() == 2 && b[0] == 0x0F && b[1] == 0x55) {
        d.writeProtected = true;
        return;
    }
    if (d.writeProtected || b.size() != 25) return;
    if (b[0] != 0x01 || b[1] != 0x7A || b[3] != 0x07 || b[4] != 0x79 || b[13] != 0x06 || b[21] != 0x0F || b[22] != 0x01) return;
    if (!b[23] || !b[24]) return;
    d.primary = b[2];
    std::copy(b.begin() + 5, b.begin() + 9, d.id);
    d.med = b[12];
    d.vif1 = b[14];
    uint64_t v = 0;
    for (int k = 5; k >= 0; --k) v = v << 8 | b[15 + k];
    d.counter1 = v;
    d.num = b[23];
    d.den = b[24];
}

void FreezeRelay()
{
    for (Device& d : g_dev)
        if (d.kind == 4) d.due = d.counter1;
    Today(g_rbox.lastDue);
}

class Simulator : public Port {
public:
    bool Open(int baud, std::wstring&) override
    {
        std::lock_guard<std::mutex> l(g_mx);
        InitBus();
        baud_ = baud;
        parity_ = Parity::Even;
        rx_.clear();
        wchar_t e[8];
        echo_ = GetEnvironmentVariableW(L"MBCB_SIM_ECHO", e, _countof(e)) && e[0] == L'1';
        open_ = true;
        return true;
    }
    void Close() override
    {
        rx_.clear();
        open_ = false;
    }
    bool IsOpen() const override { return open_; }
    bool Configure(int baud, Parity p, std::wstring&) override
    {
        baud_ = baud;
        parity_ = p;
        return true;
    }
    bool Write(const uint8_t* p, size_t n, std::wstring&) override
    {
        if (echo_) rx_.insert(rx_.end(), p, p + n);
        if (Fault() == SimFault::Short) return true;              // Bus zusammengebrochen: niemand hoert zu
        in_.insert(in_.end(), p, p + n);
        Process();
        return true;
    }
    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override
    {
        const SimFault f = Fault();
        DWORD now = GetTickCount();
        if (f == SimFault::Short) {                               // Dauerpegel 0: Nullbytes mit Rahmenfehler
            Sleep(std::min<DWORD>(timeoutMs, 10));
            size_t k = std::min<size_t>(n, 8);
            std::fill(p, p + k, (uint8_t)0);
            flags_ |= CE_FRAME | CE_BREAK;
            return (int)k;
        }
        if (f == SimFault::OtherMaster && now >= nextPoll_) {     // andere Zentrale fragt reihum: deren Antworten kommen auch hier an
            std::lock_guard<std::mutex> l(g_mx);
            if (g_dev.size() >= 4) {
                Device& d = g_dev[pollIdx_++ % 4];
                Bytes r = Response(d);
                if (d.baud == baud_) {
                    rx_.insert(rx_.end(), r.begin(), r.end());
                } else {                                          // andere Baudrate: hier nur unlesbare Zeichen
                    for (size_t i = 0; i < r.size() / 3 + 1; ++i) rx_.push_back((uint8_t)Rnd(256));
                    flags_ |= CE_FRAME;
                }
                if (rxAt_ < now) rxAt_ = now;
            }
            nextPoll_ = now + 1000 + Rnd(800);
        }
        if (f == SimFault::Noise && now >= nextNoise_) {          // Stoerimpuls: ein bis drei Zufallszeichen
            std::lock_guard<std::mutex> l(g_mx);
            int k = 1 + Rnd(3);
            for (int i = 0; i < k; ++i) rx_.push_back((uint8_t)Rnd(256));
            flags_ |= Rnd(2) ? CE_FRAME : CE_RXPARITY;
            if (rxAt_ < now) rxAt_ = now;
            nextNoise_ = now + 150 + Rnd(700);
        }
        if (rx_.empty() || now < rxAt_) {
            DWORD wait = rx_.empty() ? 10 : std::min<DWORD>(10, rxAt_ - now);
            Sleep(std::min<DWORD>(timeoutMs, std::max<DWORD>(wait, 1)));
            return 0;
        }
        size_t k = std::min(n, rx_.size());
        std::copy(rx_.begin(), rx_.begin() + k, p);
        rx_.erase(rx_.begin(), rx_.begin() + k);
        return (int)k;
    }
    void Purge() override
    {
        rx_.clear();
        flags_ = 0;
    }
    DWORD TakeErrorFlags() override { return std::exchange(flags_, 0); }
    void SetLines(bool, bool) override {}
    int Baud() const override { return baud_; }
    DWORD FastTimeout() const override { return Fault() == SimFault::Slow ? 400 : 40; }

private:
    bool open_ = false;
    void Answer(const std::vector<Bytes>& replies, DWORD delayMs = 0)
    {
        if (replies.empty()) return;
        size_t len = 0;
        for (const Bytes& r : replies) len = std::max(len, r.size());
        Bytes out(len, 0xFF), parity(len, 1);                     // Ruhepegel = 1, gesendete 0 gewinnt
        for (const Bytes& r : replies)
            for (size_t i = 0; i < r.size(); ++i) {
                out[i] &= r[i];
                parity[i] &= Odd(r[i]);
            }
        // Passt das Paritaetsbit der Ueberlagerung nicht zum Zeichen, meldet der Empfaenger einen Fehler. Die Pruefsumme allein
        // genuegt nicht: Sie stimmt bei zwei Zaehlern im Gleichtakt in bis zu 4 % der Faelle zufaellig.
        for (size_t i = 0; i < len; ++i)
            if (parity[i] != Odd(out[i])) flags_ |= CE_RXPARITY;
        // Stoerungen: einzelne Bits kippen (Pruefsumme falsch), der Empfaenger meldet Paritaets-/Rahmenfehler
        const SimFault f = Fault();
        int chance = 0;
        if (f == SimFault::Noise) chance = 15;
        else if (f == SimFault::LongLine && baud_ >= 4800) chance = baud_ >= 19200 ? 80 : baud_ >= 9600 ? 45 : 25;
        if (chance && Rnd(100) < chance) {
            out[Rnd((int)out.size())] ^= (uint8_t)(1 << Rnd(8));
            flags_ |= Rnd(3) ? CE_RXPARITY : CE_FRAME;
        }
        rxAt_ = GetTickCount() + 5 + delayMs;
        rx_.insert(rx_.end(), out.begin(), out.end());
    }

    void Process()
    {
        std::lock_guard<std::mutex> l(g_mx);
        for (;;) {
            // Bytes ohne Startzeichen (z. B. die 0x55-Weckfolge) ueberspringen
            while (!in_.empty() && in_.front() != 0x10 && in_.front() != 0x68) in_.pop_front();
            if (in_.empty()) return;
            Bytes buf(in_.begin(), in_.end());
            mbus::Frame f;
            size_t used = 0;
            std::wstring err;
            mbus::Parse r = mbus::ParseFrame(buf.data(), buf.size(), f, used, err);
            if (r == mbus::Parse::NeedMore) return;
            in_.erase(in_.begin(), in_.begin() + std::max<size_t>(used, 1));
            if (r != mbus::Parse::Ok || parity_ != Parity::Even) continue;
            Handle(f);
        }
    }

    std::vector<Device*> Addressed(uint8_t a)
    {
        std::vector<Device*> v;
        for (Device& d : g_dev) {
            if (d.baud != baud_ || !Present(d)) continue;
            bool hit;
            if (a == mbus::ADDR_NETWORK) hit = d.selected;
            else if (a == mbus::ADDR_TEST) hit = d.kind != 4 || d.channel == g_rbox.selPort;   // PadPuls: nur der gewaehlte Kanal
            else hit = a == mbus::ADDR_BROADCAST || d.primary == a;
            if (hit) v.push_back(&d);
        }
        return v;
    }

    void Handle(const mbus::Frame& f)
    {
        std::vector<Bytes> replies;
        DWORD delay = 0;
        const Bytes ack{ mbus::ACK };
        bool reply = f.a != mbus::ADDR_BROADCAST;
        if (f.type == mbus::FrameType::Short) {
            uint8_t c = f.c & 0xCF;                               // ohne FCB/FCV
            auto devs = Addressed(f.a);
            if (f.c == mbus::C_SND_NKE) {
                for (Device* d : devs) {
                    d->lastFcb = -1;
                    d->tele = 0;
                    if (f.a == mbus::ADDR_NETWORK) d->selected = false;
                    replies.push_back(ack);
                }
            } else if (c == 0x4B || c == 0x4A) {                  // REQ_UD2 / REQ_UD1
                bool fcb = (f.c & 0x20) != 0;
                for (Device* d : devs) {
                    if (Fault() == SimFault::Loose && d == &g_dev[3]) {   // Wackelkontakt: oft keine oder halbe Antwort
                        int r = Rnd(100);
                        if (r < 30) continue;
                        if (r < 40) {
                            Bytes half = Response(*d);
                            half.resize(half.size() / 2);
                            replies.push_back(half);
                            continue;
                        }
                    }
                    if (d->kind == 3) {
                        if (d->lastFcb < 0) d->tele = 0;
                        else if ((int)fcb != d->lastFcb) d->tele = (d->tele + 1) % 2;
                    }
                    d->lastFcb = fcb;
                    replies.push_back(Response(*d));
                    if (Fault() == SimFault::Slow && d == &g_dev[1]) delay = 250;
                }
            }
        } else if (f.type == mbus::FrameType::Long || f.type == mbus::FrameType::Control) {
            if ((f.c & 0xCF) != 0x43) return;                     // nur SND_UD
            if (f.ci == mbus::CI_SELECT && f.a == mbus::ADDR_NETWORK) {
                if (f.data.size() < 8) return;
                for (Device& d : g_dev) {
                    if (d.baud != baud_ || !Present(d)) continue;
                    d.selected = Matches(d, f.data.data());
                    if (d.selected) replies.push_back(ack);
                }
            } else {
                // PadPuls: der Kanal-Datensatz 01 7F waehlt, wer an Adresse 254 gemeint ist
                if (f.ci == mbus::CI_DATA_SEND && f.data.size() >= 3 && f.data[0] == 0x01 && f.data[1] == 0x7F && f.a == mbus::ADDR_TEST)
                    g_rbox.selPort = f.data[2] & 1;
                auto devs = Addressed(f.a);
                bool frozen = false;
                for (Device* d : devs) {
                    if (f.ci == mbus::CI_DATA_SEND) {
                        if (d->kind == 4) ApplyRelay(*d, f.data);
                        else if (d->kind == 5) ApplyM1(*d, f.data);
                        else ApplyData(*d, f.data);
                    } else if (f.ci == mbus::CI_APP_RESET && !f.data.empty() && d->kind == 2) {
                        if (f.data[0] == 0x20) d->shortTele = true;
                        if (f.data[0] == 0x30) d->shortTele = false;
                    } else if (f.ci == mbus::CI_APP_RESET && !f.data.empty() && d->kind == 4) {
                        if (f.data[0] == 0x20) g_rbox.longTele = false;
                        if (f.data[0] == 0x30) g_rbox.longTele = true;
                        if (f.data[0] == 0x80 && !g_rbox.protect)
                            for (Device& o : g_dev)
                                if (o.kind == 4) std::fill(o.monthly, o.monthly + 15, 0);
                    } else if (f.ci == 0x54 && d->kind == 4 && !frozen) {   // Einfrieren (Stichtag jetzt)
                        FreezeRelay();
                        frozen = true;
                    }
                    replies.push_back(ack);
                }
                // Baudrate wechselt erst nach der Bestaetigung
                if (int nb = mbus::CIToBaud(f.ci)) {
                    Answer(reply ? replies : std::vector<Bytes>{});
                    for (Device* d : devs) d->baud = nb;
                    return;
                }
            }
        }
        if (reply) Answer(replies, delay);
    }

    int baud_ = 2400;
    Parity parity_ = Parity::Even;
    bool echo_ = false;
    std::deque<uint8_t> in_, rx_;
    DWORD rxAt_ = 0, nextNoise_ = 0, nextPoll_ = 0, flags_ = 0;
    unsigned pollIdx_ = 0;
};

} // namespace

std::unique_ptr<Port> CreateSimulator() { return std::make_unique<Simulator>(); }

void SetSimulatorFault(SimFault f)
{
    std::lock_guard<std::mutex> l(g_mx);
    InitBus();
    // Baudraten des alten Fehlerbilds zuruecknehmen (nur, wenn sie inzwischen niemand umgestellt hat)
    const SimFault old = Fault();
    if (old == SimFault::LongLine && g_dev[0].baud == 9600) g_dev[0].baud = 2400;
    if (old == SimFault::WrongBaud && g_dev[2].baud == 300) g_dev[2].baud = 2400;
    if (f == SimFault::LongLine && g_dev[0].baud == 2400) g_dev[0].baud = 9600;
    if (f == SimFault::WrongBaud && g_dev[2].baud == 2400) g_dev[2].baud = 300;
    for (Device& d : g_dev) d.selected = false;
    g_rng = 12345;
    g_fault = (int)f;
}

SimFault SimulatorFault() { return Fault(); }

} // namespace port
