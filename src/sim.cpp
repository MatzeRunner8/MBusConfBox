// MBusConfBox - eingebauter M-Bus-Simulator ("SIM")
//
// Ein gedachter Strang mit sechs Zaehlern, damit sich die Oberflaeche ohne Pegelwandler ausprobieren
// laesst. Der Zustand (Adressen, IDs, Baudraten, Zaehlerstaende) gilt fuer die ganze Programmsitzung.
// Antworten mehrerer Zaehler werden wie auf dem echten Bus bitweise UND-verknuepft (Kollision).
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
    int kind;                   // 0 Waerme, 1 Wasser, 2 Impulsadapter, 3 Strom (zwei Telegramme)
    int baud = 2400;
    bool selected = false;
    int lastFcb = -1, tele = 0;
    uint8_t access = 0;
    uint64_t counter1 = 0, counter2 = 0;
    uint8_t vif1 = 0x13, vif2 = 0x13;
    bool shortTele = false, writeProtected = false;
};

std::mutex g_mx;
std::vector<Device> g_dev;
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
    add(3, 0x30405060, L"REL", 0x01, 0x07, 2, 1500, 27);            // Impulsadapter mit zwei Eingaengen
    add(4, 0x40506070, L"JBX", 0x03, 0x02, 3, 12345678, 0);         // Stromzaehler, zwei Telegramme
    add(0, 0x12345601, L"JBX", 0x02, 0x07, 1, 1000, 0);             // zwei neue Zaehler ohne Primaeradresse
    add(0, 0x12345602, L"JBX", 0x02, 0x16, 1, 2000, 0);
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
    data.push_back(0x00);           // Status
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
        Bytes out(len, 0xFF);                                     // Ruhepegel = 1, gesendete 0 gewinnt
        for (const Bytes& r : replies)
            for (size_t i = 0; i < r.size(); ++i) out[i] &= r[i];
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
            if (a == mbus::ADDR_NETWORK ? d.selected : (a >= 254 || d.primary == a)) v.push_back(&d);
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
                auto devs = Addressed(f.a);
                for (Device* d : devs) {
                    if (f.ci == mbus::CI_DATA_SEND) ApplyData(*d, f.data);
                    else if (f.ci == mbus::CI_APP_RESET && !f.data.empty() && d->kind == 2) {
                        if (f.data[0] == 0x20) d->shortTele = true;
                        if (f.data[0] == 0x30) d->shortTele = false;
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
    DWORD rxAt_ = 0, nextNoise_ = 0, flags_ = 0;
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
