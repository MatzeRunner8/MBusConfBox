// MBusConfBox - USB-Funksticks fuer den Funk-M-Bus und ein Funk-Simulator (siehe wmbus.h)
//
//   IMST iM871A   57600 8N1, HCI-Rahmen: A5 | Steuerbits+Endpunkt | Nachricht | Laenge | Daten [Zeit][RSSI][CRC]
//   Amber AMB8465  9600 8N1, Befehlsrahmen: FF | Befehl | Laenge | Daten | XOR-Pruefsumme
//   CUL (culfw)   38400 8N1, Textzeilen: "b" + Hex (Format A) bzw. "bY" + Hex (Format B), LQI und RSSI am Ende
// Die Sticks liefern das Telegramm ohne L-Feld (iM871A, Amber) und meist ohne Blockpruefsummen; der CUL
// liefert alles mit Pruefsummen.
#include "wmbus.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

namespace wmbus {

namespace {

#define TR(d, e) (de_ ? L##d : L##e)

std::wstring Fmt(const wchar_t* f, ...)
{
    wchar_t b[512];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

class StickBase : public Stick {
public:
    StickBase(port::Port& p, bool de) : p_(p), de_(de) {}

protected:
    // liest, was innerhalb von ms ankommt, in buf_; false = Anschluss weg
    bool Fill(DWORD ms)
    {
        uint8_t tmp[512];
        int n = p_.Read(tmp, sizeof tmp, ms);
        if (n < 0) return false;
        buf_.insert(buf_.end(), tmp, tmp + n);
        if (buf_.size() > 8192) buf_.erase(buf_.begin(), buf_.end() - 4096);   // Datenmuell begrenzen
        return true;
    }
    bool Send(const Bytes& b, std::wstring& err) { return p_.Write(b.data(), b.size(), err); }

    port::Port& p_;
    bool de_;
    Bytes buf_;
    std::vector<Received> pending_;            // waehrend eines Befehls empfangene Funktelegramme
};

// ------------------------------------------------------------------ IMST iM871A
class Im871a : public StickBase {
public:
    using StickBase::StickBase;

    bool Start(LinkMode m, std::wstring& info, std::wstring& err) override
    {
        p_.Purge();
        Bytes rsp;
        if (!Request(0x02, rsp, 0x01, {}, err)) {             // Ping
            if (err.empty()) err = TR("Der iM871A antwortet nicht. Stimmt der Anschluss, steckt ein anderer Stick?",
                                      "The iM871A does not answer. Is the port right, is a different stick plugged in?");
            return false;
        }
        uint8_t fw = 0;
        if (Request(0x10, rsp, 0x0F, {}, err) && rsp.size() >= 8) {
            fw = rsp[2];
            uint32_t uid = (uint32_t)rsp[4] | (uint32_t)rsp[5] << 8 | (uint32_t)rsp[6] << 16 | (uint32_t)rsp[7] << 24;
            info = Fmt(TR("%s, Firmware %X.%X, Kennung %08X", "%s, firmware %X.%X, ID %08X"),
                       rsp[0] == 0x36 ? L"iM170A" : L"iM871A", fw >> 4, fw & 15, uid);
        } else {
            info = L"iM871A";
        }
        uint8_t lm = 0x07;                                    // C1 (Rahmen A und B)
        if (m == LinkMode::T1) lm = 0x03;
        else if (m == LinkMode::S1) lm = 0x00;
        else if (m == LinkMode::C1T1) {
            if (fw >= 0x14 || fw == 0) lm = 0x0A;            // C1 und T1 gleichzeitig ab Firmware 1.4
            else info += TR(" – diese Firmware empfängt C1 und T1 nicht gleichzeitig, nur C1",
                            " – this firmware cannot receive C1 and T1 together, only C1");
        }
        // vorlaeufig (nicht im Flash), Funkmodus setzen, RSSI anhaengen, keine Zeitmarke
        if (!Request(0x04, rsp, 0x03, { 0x00, 0x02, lm, 0x30, 0x01, 0x00 }, err)) {
            if (err.empty()) err = TR("Der iM871A hat den Empfangsmodus nicht bestätigt.", "The iM871A did not confirm the receive mode.");
            return false;
        }
        return true;
    }

    bool Poll(std::vector<Received>& out, DWORD ms) override
    {
        out.swap(pending_);
        pending_.clear();
        if (!out.empty()) ms = 0;
        if (!Fill(ms)) return false;
        Parse(out, 0, nullptr);
        return true;
    }

private:
    // Befehl an die Geraeteverwaltung (Endpunkt 1) senden und auf die Antwort warten
    bool Request(uint8_t want, Bytes& rsp, uint8_t msg, const Bytes& payload, std::wstring& err)
    {
        Bytes tx{ 0xA5, 0x01, msg, (uint8_t)payload.size() };
        tx.insert(tx.end(), payload.begin(), payload.end());
        if (!Send(tx, err)) return false;
        const DWORD start = GetTickCount();
        while (GetTickCount() - start < 1500) {
            if (!Fill(50)) {
                err = TR("Anschluss getrennt", "Port disconnected");
                return false;
            }
            if (Parse(pending_, want, &rsp)) return true;
        }
        return false;
    }

    // Rahmen aus buf_ herausloesen; Funktelegramme nach out; true, wenn die Antwort 'want' dabei war
    bool Parse(std::vector<Received>& out, uint8_t want, Bytes* rsp)
    {
        bool got = false;
        for (;;) {
            auto a5 = std::find(buf_.begin(), buf_.end(), (uint8_t)0xA5);
            buf_.erase(buf_.begin(), a5);
            if (buf_.size() < 4) break;
            const uint8_t ctrl = buf_[1] >> 4, ep = buf_[1] & 0x0F, msg = buf_[2], len = buf_[3];
            if ((ctrl & 1) || ep < 1 || ep > 4) {
                buf_.erase(buf_.begin());
                continue;
            }
            const size_t total = 4u + len + ((ctrl & 2) ? 4 : 0) + ((ctrl & 4) ? 1 : 0) + ((ctrl & 8) ? 2 : 0);
            if (buf_.size() < total) break;
            Bytes payload(buf_.begin() + 4, buf_.begin() + 4 + len);
            size_t k = 4u + len + ((ctrl & 2) ? 4 : 0);
            Received r;
            if (ctrl & 4) {
                int raw = buf_[k];
                r.haveRssi = true;
                r.rssi = raw >= 230 ? 0 : -100 + (raw - 45) * 80 / 160;
            }
            buf_.erase(buf_.begin(), buf_.begin() + (ptrdiff_t)total);
            if (ep == 0x02 && msg == 0x03 && len >= 10) {     // RADIOLINK_MSG_WMBUSMSG_IND
                r.frame.push_back(len);
                r.frame.insert(r.frame.end(), payload.begin(), payload.end());
                out.push_back(r);
            } else if (ep == 0x01 && rsp && msg == want) {
                *rsp = payload;
                got = true;
            }
        }
        return got;
    }
};

// ------------------------------------------------------------------ Amber AMB8465
class Amber : public StickBase {
public:
    using StickBase::StickBase;

    bool Start(LinkMode m, std::wstring& info, std::wstring& err) override
    {
        p_.Purge();
        Bytes rsp;
        if (Request(0x8A, rsp, 0x0A, { 0x00, 0x80 }, err) && rsp.size() >= 2 + 70) {   // Parameter lesen
            cmdOut_ = rsp[2 + 5] != 0;
            rssi_ = rsp[2 + 69] != 0;
        }
        uint8_t mode = 0x09;                                  // C2/T2 Other: empfaengt C1 und T1
        if (m == LinkMode::T1) mode = 0x08;
        else if (m == LinkMode::C1) mode = 0x0E;
        else if (m == LinkMode::S1) mode = 0x03;
        if (!Request(0x84, rsp, 0x04, { mode }, err)) {
            if (err.empty()) err = TR("Der Amber-Stick antwortet nicht. Stimmt der Anschluss, steckt ein anderer Stick?",
                                      "The Amber stick does not answer. Is the port right, is a different stick plugged in?");
            return false;
        }
        info = Fmt(TR("Amber AMB8465, Ausgabe %s, RSSI %s", "Amber AMB8465, output %s, RSSI %s"),
                   cmdOut_ ? TR("mit Befehlsrahmen", "with command frames") : TR("roh", "raw"), rssi_ ? TR("an", "on") : TR("aus", "off"));
        return true;
    }

    bool Poll(std::vector<Received>& out, DWORD ms) override
    {
        out.swap(pending_);
        pending_.clear();
        if (!out.empty()) ms = 0;
        if (!Fill(ms)) return false;
        Parse(out, 0, nullptr);
        return true;
    }

private:
    bool Request(uint8_t want, Bytes& rsp, uint8_t cmd, const Bytes& payload, std::wstring& err)
    {
        Bytes tx{ 0xFF, cmd, (uint8_t)payload.size() };
        tx.insert(tx.end(), payload.begin(), payload.end());
        uint8_t cs = 0;
        for (uint8_t b : tx) cs ^= b;
        tx.push_back(cs);
        if (!Send(tx, err)) return false;
        const DWORD start = GetTickCount();
        while (GetTickCount() - start < 1500) {
            if (!Fill(50)) {
                err = TR("Anschluss getrennt", "Port disconnected");
                return false;
            }
            if (Parse(pending_, want, &rsp)) return true;
        }
        return false;
    }

    bool Parse(std::vector<Received>& out, uint8_t want, Bytes* rsp)
    {
        bool got = false;
        for (;;) {
            if (buf_.empty()) break;
            if (buf_[0] == 0xFF) {
                if (buf_.size() < 3) break;
                const uint8_t cmd = buf_[1], len = buf_[2];
                const size_t total = 4u + len;
                if (buf_.size() < total) break;
                uint8_t cs = 0;
                for (size_t k = 0; k + 1 < total; ++k) cs ^= buf_[k];
                if (cs != buf_[total - 1]) {                  // kein gueltiger Rahmen: ein Byte weiter suchen
                    buf_.erase(buf_.begin());
                    continue;
                }
                Bytes payload(buf_.begin() + 3, buf_.begin() + 3 + len);
                buf_.erase(buf_.begin(), buf_.begin() + (ptrdiff_t)total);
                if (cmd == 0x03) {                            // CMD_DATA_IND; RSSI zaehlt in der Laenge mit
                    size_t n = payload.size() - ((rssi_ && !payload.empty()) ? 1 : 0);
                    if (n < 10) continue;
                    Received r;
                    r.frame.push_back((uint8_t)n);
                    r.frame.insert(r.frame.end(), payload.begin(), payload.begin() + (ptrdiff_t)n);
                    if (rssi_) {
                        r.haveRssi = true;
                        int raw = payload.back();
                        r.rssi = raw >= 128 ? (raw - 256) / 2 - 74 : raw / 2 - 74;
                    }
                    out.push_back(r);
                } else if (rsp && cmd == want) {
                    *rsp = payload;
                    got = true;
                }
                continue;
            }
            // ohne Befehlsrahmen: L-Feld, Telegramm, ggf. RSSI
            if (cmdOut_) {
                buf_.erase(buf_.begin());
                continue;
            }
            const uint8_t L = buf_[0];
            if (L < 10 || (buf_.size() >= 2 && !ValidC(buf_[1]))) {
                buf_.erase(buf_.begin());
                continue;
            }
            const size_t total = 1u + L + (rssi_ ? 1 : 0);
            if (buf_.size() < total) break;
            Received r;
            r.frame.assign(buf_.begin(), buf_.begin() + 1 + L);
            if (rssi_) {
                r.haveRssi = true;
                int raw = buf_[1 + L];
                r.rssi = raw >= 128 ? (raw - 256) / 2 - 74 : raw / 2 - 74;
            }
            buf_.erase(buf_.begin(), buf_.begin() + (ptrdiff_t)total);
            out.push_back(r);
        }
        return got;
    }

    static bool ValidC(uint8_t c) { return c == 0x44 || c == 0x46 || c == 0x47 || c == 0x48 || c == 0x08 || c == 0x18 || c == 0x28 || c == 0x38; }

    bool cmdOut_ = true, rssi_ = true;
};

// ------------------------------------------------------------------ CUL mit culfw
class Cul : public StickBase {
public:
    using StickBase::StickBase;

    bool Start(LinkMode m, std::wstring& info, std::wstring& err) override
    {
        p_.Purge();
        std::wstring line;
        if (!Command("V", nullptr, line, err)) return false;
        if (line.empty()) {
            err = TR("Der CUL antwortet nicht auf „V“. Stimmt der Anschluss, ist culfw aufgespielt?",
                     "The CUL does not answer “V”. Is the port right, is culfw installed?");
            return false;
        }
        info = L"CUL: " + line;
        const char* cmd = m == LinkMode::T1 ? "brt" : m == LinkMode::S1 ? "brs" : "brc";
        const char* expect = m == LinkMode::T1 ? "TMODE" : m == LinkMode::S1 ? "SMODE" : "CMODE";
        if (!Command(cmd, expect, line, err)) return false;
        if (line.empty()) info += TR(" (Empfangsmodus nicht bestätigt)", " (receive mode not confirmed)");
        if (m == LinkMode::C1T1) info += TR(" – culfw empfängt im C-Modus auch T1", " – culfw also receives T1 in C mode");
        return Send({ 'X', '2', '1', '\r', '\n' }, err);       // Empfang mit LQI und RSSI
    }

    bool Poll(std::vector<Received>& out, DWORD ms) override
    {
        if (!Fill(ms)) return false;
        std::string l;
        while (NextLine(l)) Frame(l, out);
        return true;
    }

private:
    bool Command(const char* c, const char* expect, std::wstring& reply, std::wstring& err)
    {
        reply.clear();
        Bytes tx(c, c + strlen(c));
        tx.push_back('\r');
        tx.push_back('\n');
        if (!Send(tx, err)) return false;
        const DWORD start = GetTickCount();
        std::string l;
        while (GetTickCount() - start < 1500) {
            if (!Fill(50)) {
                err = TR("Anschluss getrennt", "Port disconnected");
                return false;
            }
            while (NextLine(l)) {
                if (!l.empty() && l[0] == 'b') continue;      // Funktelegramm waehrend der Einstellung
                if (!expect || l.find(expect) != std::string::npos) {
                    reply.assign(l.begin(), l.end());
                    return true;
                }
            }
        }
        return true;                                          // keine Antwort: reply bleibt leer
    }

    bool NextLine(std::string& l)
    {
        auto nl = std::find(buf_.begin(), buf_.end(), (uint8_t)'\n');
        if (nl == buf_.end()) return false;
        l.assign(buf_.begin(), nl);
        buf_.erase(buf_.begin(), nl + 1);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        return true;
    }

    static int Hex(char c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    void Frame(const std::string& l, std::vector<Received>& out)
    {
        if (l.size() < 2 || l[0] != 'b') return;
        size_t s = l[1] == 'Y' ? 2 : 1;
        if (l.size() < s + 4 + 24) return;
        std::string hex = l.substr(s);
        Bytes all;
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            int h = Hex(hex[i]), lo = Hex(hex[i + 1]);
            if (h < 0 || lo < 0) return;
            all.push_back((uint8_t)(h << 4 | lo));
        }
        if (all.size() < 13) return;
        Received r;
        r.haveRssi = true;
        r.rssi = (int8_t)all.back() / 2 - 74;                 // CC1101: RSSI/2 - 74 dBm
        all.resize(all.size() - 2);                           // LQI und RSSI
        Crc kind;
        if (!StripCrc(all, kind) || kind == Crc::None) return;   // der CUL liefert immer mit Pruefsummen
        r.frame = all;
        out.push_back(r);
    }
};

// ------------------------------------------------------------------ Beispieltelegramme

Bytes Hex(const char* s)
{
    Bytes b;
    int hi = -1;
    for (; *s; ++s) {
        char c = *s;
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v;
        else {
            b.push_back((uint8_t)(hi << 4 | v));
            hi = -1;
        }
    }
    return b;
}

// Klartext-Telegramm im Modus 5 verschluesseln (fuer den Simulator)
Bytes Mode5(const char* plainHex, const char* keyHex)
{
    Bytes f = Hex(plainHex);
    aes::Key k;
    aes::ParseKey(std::wstring(keyHex, keyHex + strlen(keyHex)), k);
    const size_t ap = 15;                                     // L C M A CI ACC STS CW
    const size_t n = (size_t)((f[13] >> 4) & 0x0F) * 16;
    uint8_t iv[16];
    memcpy(iv, &f[2], 8);
    memset(iv + 8, f[11], 8);
    aes::CbcEncrypt(k, iv, &f[ap], n, &f[ap]);
    return f;
}

// Modus 7: AFL mit Nachrichtenzaehler, Schluessel per CMAC abgeleitet, CBC mit IV 0
Bytes Mode7()
{
    // L C M(JBX) ID 12340007 V T | AFL 90 0F FCL 2C00: MCL, MCR, MAC | TPL 7A ACC STS CW(2 Bloecke, Modus 7) CFE
    Bytes f = Hex("00 44 58 28 07 00 34 12 01 07  90 0F 00 2C 25 12 00 00 00  00 00 00 00 00 00 00 00"
                  "7A 3C 00 20 07 10");
    Bytes plain = Hex("2F 2F 0C 13 56 34 00 00 02 5A 15 01 04 6D 1E 0C 4F 3C 42 6C 3F 3C 4C 13 12 30 00 00 2F 2F 2F 2F");
    aes::Key k, kenc;
    aes::ParseKey(L"0F0E0D0C0B0A09080706050403020100", k);
    uint8_t in[16] = { 0x00, 0x12, 0x00, 0x00, 0x00, 0x07, 0x00, 0x34, 0x12, 7, 7, 7, 7, 7, 7, 7 };
    aes::Cmac(k, in, 16, kenc.b);
    uint8_t iv[16]{};
    Bytes enc(plain.size());
    aes::CbcEncrypt(kenc, iv, plain.data(), plain.size(), enc.data());
    f.insert(f.end(), enc.begin(), enc.end());
    f[0] = (uint8_t)(f.size() - 1);
    return f;
}

struct World {
    std::vector<Bytes> tele;
    std::vector<bool> cmode;                                  // C-Modus (beim CUL Rahmenformat B)
    World()
    {
        auto add = [this](Bytes b, bool c) {
            tele.push_back(std::move(b));
            cmode.push_back(c);
        };
        // ELL mit AES-CTR, danach ein Kompakttelegramm desselben Zaehlers (Testtelegramme aus wmbusmeters)
        add(Hex("2A442D2C998734761B168D2091D37CAC21E1D68CDAFFCD3DC452BD802913FF7B1706CA9E355D6C2701CC24"), true);
        // offen, langer Kopf
        add(Hex("2044ae4c0621050038377216711119ae4c0b076c0000000413b1f30200023b0000"), false);
        // Modus 5 (vom Simulator verschluesselt)
        add(Mode5("4E44A5116464646470077AED004005 2F2F01FD08300C13741100007C1300000000FC101300000000FC201300000000726C00000B3B00000002FD748713025A6800C4016D3B177F2ACC011300020000",
                  "000102030405060708090A0B0C0D0E0F"), false);
        add(Hex("23442D2C998734761B168D20983081B2227A6FA1F10E1B79B5EB4B17E81F930E937EE06C"), true);
        // offen, kurzer Kopf
        add(Hex("1844AE4C4455223368077A55000000041389E20100023B0000"), false);
        // Modus 7
        add(Mode7(), false);
    }
};

const World& TheWorld()
{
    static World w;
    return w;
}

// ------------------------------------------------------------------ Funk-Simulator (am Anschluss wie ein Stick)
class RadioSim : public port::Port {
public:
    RadioSim(StickType t, DWORD interval) : t_(t), interval_(interval) {}
    bool Open(int, std::wstring&) override
    {
        open_ = true;
        started_ = false;
        rx_.clear();
        in_.clear();
        next_ = 0;
        idx_ = 0;
        return true;
    }
    void Close() override { open_ = false; }
    bool IsOpen() const override { return open_; }
    bool Configure(int, port::Parity, std::wstring&) override { return true; }
    void Purge() override { rx_.clear(); }
    void SetLines(bool, bool) override {}
    int Baud() const override { return StickBaud(t_); }
    DWORD FastTimeout() const override { return 40; }

    bool Write(const uint8_t* p, size_t n, std::wstring&) override
    {
        in_.insert(in_.end(), p, p + n);
        Process();
        return true;
    }

    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override
    {
        if (!open_) return -1;
        const DWORD start = GetTickCount();
        for (;;) {
            DWORD now = GetTickCount();
            if (started_ && now >= next_) {
                Emit();
                next_ = now + interval_;
            }
            if (!rx_.empty()) {
                size_t k = std::min(n, rx_.size());
                std::copy(rx_.begin(), rx_.begin() + (ptrdiff_t)k, p);
                rx_.erase(rx_.begin(), rx_.begin() + (ptrdiff_t)k);
                return (int)k;
            }
            if (now - start >= timeoutMs) return 0;
            Sleep(std::min<DWORD>(10, timeoutMs - (now - start)));
        }
    }

private:
    void Reply(const Bytes& b) { rx_.insert(rx_.end(), b.begin(), b.end()); }

    void Process()
    {
        if (t_ == StickType::IM871A) {
            for (;;) {
                while (!in_.empty() && in_.front() != 0xA5) in_.pop_front();
                if (in_.size() < 4 || in_.size() < 4u + in_[3]) return;
                const uint8_t ep = in_[1] & 0x0F, msg = in_[2], len = in_[3];
                Bytes pl(in_.begin() + 4, in_.begin() + 4 + len);
                in_.erase(in_.begin(), in_.begin() + 4 + len);
                if (ep != 1) continue;
                if (msg == 0x01) Reply({ 0xA5, 0x01, 0x02, 0x00 });
                else if (msg == 0x0F) Reply({ 0xA5, 0x01, 0x10, 0x08, 0x33, 0x00, 0x15, 0x0A, 0x78, 0x56, 0x34, 0x12 });
                else if (msg == 0x03) {
                    rssi_ = pl.size() >= 5 && (pl[3] & 0x10) && pl[4];
                    Reply({ 0xA5, 0x01, 0x04, 0x01, 0x00 });
                    started_ = true;
                    next_ = GetTickCount() + 150;
                }
            }
        } else if (t_ == StickType::AMB8465) {
            for (;;) {
                while (!in_.empty() && in_.front() != 0xFF) in_.pop_front();
                if (in_.size() < 4 || in_.size() < 4u + in_[2]) return;
                const uint8_t cmd = in_[1], len = in_[2];
                in_.erase(in_.begin(), in_.begin() + 4 + len);
                if (cmd == 0x0A) {                            // Parameter lesen: Befehlsrahmen und RSSI an
                    Bytes r{ 0xFF, 0x8A, 0x82, 0x00, 0x80 };
                    Bytes par(0x80, 0x00);
                    par[5] = 1;
                    par[69] = 1;
                    r.insert(r.end(), par.begin(), par.end());
                    Reply(Cs(r));
                } else if (cmd == 0x04) {
                    Reply(Cs({ 0xFF, 0x84, 0x01, 0x00 }));
                    started_ = true;
                    next_ = GetTickCount() + 150;
                }
            }
        } else {
            for (;;) {
                auto nl = std::find(in_.begin(), in_.end(), (uint8_t)'\n');
                if (nl == in_.end()) return;
                std::string l(in_.begin(), nl);
                in_.erase(in_.begin(), nl + 1);
                while (!l.empty() && l.back() == '\r') l.pop_back();
                if (l == "V") Text("V 1.67 nanoCUL868\r\n");
                else if (l == "brc") Text("CMODE\r\n");
                else if (l == "brt") Text("TMODE\r\n");
                else if (l == "brs") Text("SMODE\r\n");
                else if (l == "X21") {
                    started_ = true;
                    next_ = GetTickCount() + 150;
                }
            }
        }
    }

    static Bytes Cs(Bytes b)
    {
        uint8_t cs = 0;
        for (uint8_t x : b) cs ^= x;
        b.push_back(cs);
        return b;
    }
    void Text(const char* s) { rx_.insert(rx_.end(), s, s + strlen(s)); }

    void Emit()
    {
        const World& w = TheWorld();
        const Bytes& f = w.tele[idx_ % w.tele.size()];
        const bool cmode = w.cmode[idx_ % w.tele.size()];
        ++idx_;
        const uint8_t rawRssi = (uint8_t)(150 + (idx_ * 7) % 40);
        if (t_ == StickType::IM871A) {
            Bytes r{ 0xA5, (uint8_t)(0x02 | (rssi_ ? 0x40 : 0)), 0x03, (uint8_t)(f.size() - 1) };
            r.insert(r.end(), f.begin() + 1, f.end());
            if (rssi_) r.push_back(rawRssi);
            Reply(r);
        } else if (t_ == StickType::AMB8465) {
            Bytes r{ 0xFF, 0x03, (uint8_t)f.size() };          // Laenge = Telegramm ohne L + RSSI
            r.insert(r.end(), f.begin() + 1, f.end());
            r.push_back((uint8_t)(0x20 + idx_ % 16));         // RSSI roh: /2 - 74 dBm
            Reply(Cs(r));
        } else {
            Bytes wire = cmode ? AddCrcB(f) : AddCrcA(f);
            std::string l = cmode ? "bY" : "b";
            char h[3];
            for (uint8_t b : wire) {
                sprintf_s(h, "%02X", b);
                l += h;
            }
            sprintf_s(h, "%02X", 0x2A);
            l += h;                                           // LQI
            sprintf_s(h, "%02X", (uint8_t)(0xC0 + idx_ % 16));
            l += h;                                           // RSSI (negativ)
            l += "\r\n";
            Text(l.c_str());
        }
    }

    StickType t_;
    DWORD interval_;
    bool open_ = false, started_ = false, rssi_ = true;
    std::deque<uint8_t> in_, rx_;
    DWORD next_ = 0;
    size_t idx_ = 0;
};

} // namespace

std::wstring StickName(StickType t)
{
    switch (t) {
    case StickType::IM871A: return L"IMST iM871A";
    case StickType::AMB8465: return L"Amber AMB8465";
    default: return L"CUL (culfw)";
    }
}

std::wstring LinkModeName(LinkMode m, bool de)
{
    switch (m) {
    case LinkMode::C1T1: return de ? L"C1 und T1" : L"C1 and T1";
    case LinkMode::T1: return L"T1";
    case LinkMode::C1: return L"C1";
    default: return L"S1";
    }
}

int StickBaud(StickType t) { return t == StickType::IM871A ? 57600 : t == StickType::AMB8465 ? 9600 : 38400; }

std::unique_ptr<Stick> CreateStick(StickType t, port::Port& p, bool de)
{
    switch (t) {
    case StickType::IM871A: return std::make_unique<Im871a>(p, de);
    case StickType::AMB8465: return std::make_unique<Amber>(p, de);
    default: return std::make_unique<Cul>(p, de);
    }
}

std::unique_ptr<port::Port> CreateRadioSimulator(StickType t, DWORD intervalMs) { return std::make_unique<RadioSim>(t, intervalMs); }

const std::vector<SimMeter>& SimMeters()
{
    static const std::vector<SimMeter> m = {
        { L"76348799", L"KAM", L"28F64A24988064A079AA2C807D6102AE", L"ELL mit AES-CTR, danach Kompakttelegramm" },
        { L"19117116", L"SEN", L"", L"offen, langer Kopf" },
        { L"64646464", L"DME", L"000102030405060708090A0B0C0D0E0F", L"AES-CBC, Modus 5" },
        { L"33225544", L"SEN", L"", L"offen, kurzer Kopf" },
        { L"12340007", L"JBX", L"0F0E0D0C0B0A09080706050403020100", L"AES-CBC, Modus 7 (Schlüsselableitung)" },
    };
    return m;
}

std::vector<Bytes> SimTelegrams() { return TheWorld().tele; }

} // namespace wmbus
