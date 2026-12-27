// MBusConfBox - Pruefwerkzeug fuer die Kommandozeile
//
//   mbuscli selftest [gruppe]                Protokoll, Decoder, Schreibziele, Gateways ... gegen den Simulator pruefen.
//                                            Die Gruppen sind unabhaengig und duerfen gleichzeitig laufen (mbuscli selftest ?)
//   mbuscli decode 68 ... 16                 Telegramm entschluesseln
//   mbuscli ports                            serielle Ports auflisten
//   mbuscli adapters                         USB-Seriell-Adapter, Treiberstatus und Energiesparen
//   mbuscli adapterpower <id> on|off         Energiesparen eines Adapters setzen (Administratorrechte)
//   mbuscli driversearch                     bei Windows Update nach Treibern fuer die Adapter suchen
//   mbuscli wudrivers                        alle Treiber, die Windows Update diesem PC anbietet
//   mbuscli read  <port> <baud> <adresse>    Zaehler auslesen (port SIM = Simulator)
//   mbuscli scan  <port> <baud> [sek]        Bus durchsuchen (primaer oder sekundaer)
//   mbuscli diag  <port> <baud> <adresse>    Assistent "Zaehler wird nicht gefunden"
//   mbuscli line  <port> <sekunden>          Leitungstest: lauschen, ohne zu senden
//   mbuscli quality <port> <baud> <adresse> [anzahl] [vergleich]   Verbindungstest
//   mbuscli bauds <port>                     welche Baudraten am Bus antworten
//   mbuscli serve <port> [rfc2217] [tcp-port] [alle]   Anschluss als Netzwerk-Gateway anbieten (Test)
//   mbuscli wmbus <port|SIM> <im871a|amb8465|cul> [c1t1|t1|c1|s1] [sek]   Funkzaehler empfangen
//   mbuscli wdecode <hex> [key=<schluessel>] Funktelegramm entschluesseln
//   port: COM3, SIM, tcp://host:port (transparent) oder rfc2217://host:port
//   Simulator-Fehlerbild fuer diag/line/quality/bauds: --fault <0..8>
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/master.h"
#include "../src/meters.h"
#include "../src/drivers.h"
#include "../src/diag.h"
#include "../src/aes.h"
#include "../src/relay.h"
#include "../src/wmbus.h"

using namespace mbus;

namespace {

int g_fail = 0, g_pass = 0;
bool g_verbose = false;

void Check(bool ok, const std::wstring& what)
{
    if (ok) ++g_pass;
    else ++g_fail;
    wprintf(L"%s  %s\n", ok ? L"PASS" : L"FAIL", what.c_str());
    fflush(stdout);                                             // auch in eine Datei umgeleitet sofort sichtbar
}

void PrintTelegram(const Telegram& t)
{
    if (t.h.present)
        wprintf(L"  ID %s  Hersteller %s  Version %02X  Medium %02X (%s)  Zugriff %u  Status %02X (%s)\n", t.h.idText.c_str(),
                t.h.fixed ? L"-" : ManufacturerString(t.h.man).c_str(), t.h.version, t.h.medium, MediumName(t.h.medium, true, t.h.fixed).c_str(), t.h.access,
                t.h.status, StatusText(t.h.status, true, t.h.fixed).c_str());
    int n = 0;
    for (const Record& r : t.records)
        wprintf(L"  %2d  %-28s %16s %-10s %s S%llu T%u U%u  [%s | %s]%s%s\n", ++n, r.name.c_str(), r.value.c_str(), r.unit.c_str(),
                FunctionName(r.function, true).c_str(), (unsigned long long)r.storage, r.tariff, r.subunit, HexString(r.dib).c_str(),
                HexString(r.vib).c_str(), r.note.empty() ? L"" : L"  ", r.note.c_str());
    if (!t.manufacturerData.empty()) wprintf(L"  Herstellerdaten: %s\n", HexString(t.manufacturerData).c_str());
    if (t.moreFollows) wprintf(L"  (weitere Telegramme folgen)\n");
    if (!t.error.empty()) wprintf(L"  Fehler: %s\n", t.error.c_str());
}

void PrintRadio(const wmbus::Info& i, const wmbus::Received* rx)
{
    wprintf(L"%s %s  v%02X  %s  C %02X  %s%s%s  %s\n", i.idText.c_str(), ManufacturerString(i.man).c_str(), i.version,
            MediumName(i.type, true).c_str(), i.c, i.layers.c_str(), i.mode ? (L", " + wmbus::ModeText(i, true)).c_str() : L"",
            rx && rx->haveRssi ? (L", " + std::to_wstring(rx->rssi) + L" dBm").c_str() : L"", wmbus::CryptText(i.crypt, true).c_str());
    if (i.decoded) PrintTelegram(i.tele);
    if (!i.note.empty() && (!i.decoded || i.note != i.tele.error)) wprintf(L"  Hinweis: %s\n", i.note.c_str());
}

std::wstring ExeDir()
{
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s(p, n);
    return s.substr(0, s.find_last_of(L'\\'));
}

struct Session {
    std::unique_ptr<port::Port> p;
    std::unique_ptr<Master> m;
    std::atomic<bool> cancel{ false };
    std::vector<std::wstring> log;
    bool ok = false;

    Session(const std::wstring& name, int baud, int retries = 1) : Session(port::Create(name), baud, retries) {}
    Session(std::unique_ptr<port::Port> with, int baud, int retries) : p(std::move(with))
    {
        Options o;
        o.baud = baud;
        o.retries = retries;
        m = std::make_unique<Master>(*p, o, [this](LogKind k, const std::wstring& s) {
            static const wchar_t* tag[] = { L"  ", L"->", L"<-", L"! ", L"!!" };
            log.push_back(s);
            if (g_verbose) wprintf(L"      %s %s\n", tag[(int)k], s.c_str());
        }, &cancel);
        std::wstring err;
        ok = m->Open(err);
        if (!ok) wprintf(L"Port: %s\n", err.c_str());
    }
    ~Session() { if (m) m->Close(); }
};

const Record* FindRecord(const std::vector<Telegram>& ts, const wchar_t* name, uint64_t storage = 0, unsigned subunit = 0)
{
    for (const Telegram& t : ts)
        for (const Record& r : t.records)
            if (r.name == name && r.storage == storage && r.subunit == subunit) return &r;
    return nullptr;
}

Target Prim(uint8_t a)
{
    Target t;
    t.primary = a;
    return t;
}

Target Sec(const wchar_t* s)
{
    Target t;
    std::wstring e;
    ParseTarget(s, t, e, true);
    return t;
}

// ------------------------------------------------------------------ Selbsttest: Hilfen

bool Has(const std::wstring& s, const wchar_t* part) { return s.find(part) != std::wstring::npos; }
bool LogHas(const Session& s, const wchar_t* part)
{
    return std::any_of(s.log.begin(), s.log.end(), [&](const std::wstring& l) { return Has(l, part); });
}

// Anschluss mit vorgegebenen Antworten: zeigt, was der Master sendet und wie er mit unpassenden Antworten umgeht
class ScriptPort : public port::Port {
public:
    using AnswerFn = std::function<Bytes(const Bytes& tx, int n)>;      // n = laufende Nummer des Telegramms ab 0; leer = keine Antwort
    AnswerFn answer;
    std::vector<Bytes> sent;
    int onlyBaud = 0;                                                   // != 0: andere Baudraten lehnt der Anschluss ab
    bool blindParity = false;                                           // meldet keine Paritaetsfehler (viele Gateways, macOS)
    DWORD stall = 0;                                                    // der PC steht beim naechsten Lesen so lange still (ms)

    bool Open(int baud, std::wstring&) override
    {
        baud_ = baud;
        return open_ = true;
    }
    void Close() override { open_ = false; }
    bool Configure(int baud, port::Parity, std::wstring& err) override
    {
        if (onlyBaud && baud != onlyBaud) {
            err = L"Anschluss kann nur " + std::to_wstring(onlyBaud) + L" Baud";
            return false;
        }
        baud_ = baud;
        return true;
    }
    bool Write(const uint8_t* p, size_t n, std::wstring&) override
    {
        sent.emplace_back(p, p + n);
        const Bytes r = answer ? answer(sent.back(), (int)sent.size() - 1) : Bytes{};
        rx_.insert(rx_.end(), r.begin(), r.end());
        return true;
    }
    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override
    {
        if (stall) Sleep(std::exchange(stall, 0));
        else if (!rx_.empty()) return Take(p, n);
        else Sleep(std::min<DWORD>(timeoutMs, 2));
        return 0;
    }
    void Purge() override { rx_.clear(); }
    void SetLines(bool, bool) override {}
    int Baud() const override { return baud_; }
    bool IsOpen() const override { return open_; }
    DWORD FastTimeout() const override { return 15; }
    bool SeesParity() const override { return !blindParity; }

private:
    int Take(uint8_t* p, size_t n)
    {
        n = std::min(n, rx_.size());
        std::copy(rx_.begin(), rx_.begin() + (ptrdiff_t)n, p);
        rx_.erase(rx_.begin(), rx_.begin() + (ptrdiff_t)n);
        return (int)n;
    }
    bool open_ = false;
    int baud_ = 2400;
    Bytes rx_;
};

struct Script : Session {
    ScriptPort& io;
    explicit Script(ScriptPort::AnswerFn fn, int retries = 0) : Script(new ScriptPort, std::move(fn), retries) {}

private:
    Script(ScriptPort* sp, ScriptPort::AnswerFn fn, int retries) : Session(std::unique_ptr<port::Port>(sp), 2400, retries), io(*sp) { io.answer = std::move(fn); }
};

// Simulator, dessen Anschluss beim Senden ausfaellt, sobald fail zustimmt
class FlakyPort : public port::Port {
public:
    std::function<bool(int baud, const Bytes& tx)> fail;

    bool Open(int baud, std::wstring& err) override { return sim_->Open(baud, err); }
    void Close() override { sim_->Close(); }
    bool Configure(int baud, port::Parity p, std::wstring& err) override { return sim_->Configure(baud, p, err); }
    bool Write(const uint8_t* p, size_t n, std::wstring& err) override
    {
        if (fail && fail(sim_->Baud(), Bytes(p, p + n))) {
            err = L"Testfehler";
            return false;
        }
        return sim_->Write(p, n, err);
    }
    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override { return sim_->Read(p, n, timeoutMs); }
    void Purge() override { sim_->Purge(); }
    void SetLines(bool dtr, bool rts) override { sim_->SetLines(dtr, rts); }
    DWORD TakeErrorFlags() override { return sim_->TakeErrorFlags(); }
    int Baud() const override { return sim_->Baud(); }
    bool IsOpen() const override { return sim_->IsOpen(); }
    DWORD FastTimeout() const override { return sim_->FastTimeout(); }

private:
    std::unique_ptr<port::Port> sim_ = port::CreateSimulator();
};

// C-Felder der gesendeten Telegramme, z. B. "40 73 7B"
std::wstring CFields(const std::vector<Bytes>& sent)
{
    std::wstring s;
    for (const Bytes& b : sent) s += (s.empty() ? L"" : L" ") + HexString(Bytes{ b[b[0] == 0x68 ? 4 : 1] });
    return s;
}

// Datenantwort mit variabler Struktur: Absender a, Kennung wie in der Adresszeile, danach die Datensaetze
Bytes Reply(uint8_t a, const wchar_t* id, const Bytes& records)
{
    Bytes d = Sec(id).sec.Encode();
    d.insert(d.end(), { 0x01, 0x00, 0x00, 0x00 });
    d.insert(d.end(), records.begin(), records.end());
    return MakeLong(0x08, a, 0x72, d);
}

// Gedachter Zaehler mit den Eigenheiten echter Geraete
struct FakeMeter {
    uint8_t primary;
    const wchar_t* id;
    int baud = 2400;
    // Eigenheiten
    bool anyBaud = false;       // erkennt die Baudrate selbst und antwortet mit jeder
    bool keepsBaud = false;     // bestaetigt den Baudratenbefehl, bleibt aber bei seiner
    bool ackNke = true;         // bestaetigt SND_NKE
    bool obeysNke = true;       // setzt danach das FCB zurueck
    bool selectable = true;     // hoert auf seine Sekundaeradresse
    bool data = true;           // liefert Daten
    bool header = true;         // nennt in den Daten seine Kennung
    bool oneFcb = false;        // merkt sich nur ein FCB fuer beide Richtungen
    int garbled = 0;            // so viele Datenantworten kommen zuerst gestoert
    int deaf = 0;               // so viele Telegramme mit seiner Baudrate ueberhoert er zuerst
    // Zustand
    bool selected = false;
    int fcb[2] = { 1, 1 };      // zuletzt gesehen, Lesen und Schreiben: Der vorige Auftrag endete mit 1
    int written = 0;            // ausgefuehrte Schreibbefehle
    int repeated = 0;           // fuer eine Wiederholung gehalten: bestaetigt, aber nicht ausgefuehrt
};

// Ein paar davon am selben Bus, als Antwortgeber fuer ScriptPort
struct FakeBus {
    std::vector<FakeMeter> m;
    std::vector<int> bauds;                                  // Baudrate jedes Telegramms
    int lucky = 0;                                           // bei jeder lucky-ten Ueberlagerung stimmt die Pruefsumme zufaellig
    int overlaps = 0;

    Bytes Answer(const Bytes& tx, int baud)
    {
        bauds.push_back(baud);
        const bool lng = tx[0] == 0x68;
        const uint8_t c = tx[lng ? 4 : 1], a = tx[lng ? 5 : 2], ci = lng ? tx[6] : 0;
        std::vector<Bytes> out;
        for (FakeMeter& x : m) {
            if (!x.anyBaud && x.baud != baud) continue;
            if (x.deaf) {
                --x.deaf;
                continue;
            }
            if (ci == CI_SELECT) {
                SecondaryAddress p;
                std::copy(tx.begin() + 7, tx.begin() + 11, p.id);
                p.man = (uint16_t)(tx[11] | tx[12] << 8);
                p.version = tx[13];
                p.medium = tx[14];
                x.selected = x.selectable && Matches(p, Sec(x.id).sec);
                if (x.selected) x.fcb[0] = x.fcb[1] = 0, out.push_back({ ACK });
                continue;
            }
            if (a != x.primary && a < ADDR_TEST && !(a == ADDR_NETWORK && x.selected)) continue;
            if (c == C_SND_NKE) {
                if (x.obeysNke) x.fcb[0] = x.fcb[1] = 0;
                if (a == ADDR_NETWORK) x.selected = false;
                if (x.ackNke && a != ADDR_BROADCAST) out.push_back({ ACK });
                continue;
            }
            int& last = x.fcb[x.oneFcb ? 0 : lng];
            const bool again = last == (c >> 5 & 1);
            last = c >> 5 & 1;
            if (lng) {
                ++(again ? x.repeated : x.written);
                if (!again && CIToBaud(ci) && !x.keepsBaud) x.baud = CIToBaud(ci);
                if (a != ADDR_BROADCAST) out.push_back({ ACK });
            } else if (x.data) {
                const Bytes kwh{ 0x04, 0x06, 0x2A, 0x00, 0x00, 0x00 };
                out.push_back(x.header ? Reply(x.primary, x.id, kwh) : MakeLong(0x08, x.primary, 0x78, kwh));
                if (x.garbled) --x.garbled, out.back()[out.back().size() - 2] ^= 0x10;
            }
        }
        if (out.empty()) return {};
        // Gleiche Bestaetigungen ueberlagern sich unauffaellig, Daten nicht
        if (out.size() > 1 && out[0].size() > 1 && !(lucky && ++overlaps % lucky == 0)) out[0][out[0].size() - 2] ^= 0x10;
        return out[0];
    }
    // Neuer Auftrag: ein neuer Master, dessen FCB wie immer mit 1 beginnt
    std::unique_ptr<Script> Job(int baud = 2400, bool blind = false)
    {
        auto s = std::make_unique<Script>(nullptr);
        s->io.answer = [this, p = s.get()](const Bytes& tx, int) { return Answer(tx, p->io.Baud()); };
        s->io.blindParity = blind;
        s->m->SetBaud(baud);
        return s;
    }
};

// Anschluss mit echtem Zeitverhalten: jede Antwort kommt nach ihrer eigenen Verzoegerung an
class TimedPort : public port::Port {
public:
    struct Later {
        DWORD ms;
        Bytes data;
    };
    std::function<std::vector<Later>(const Bytes& tx)> answer;
    std::vector<Bytes> sent;

    bool Open(int baud, std::wstring&) override
    {
        baud_ = baud;
        return open_ = true;
    }
    void Close() override { open_ = false; }
    bool Configure(int baud, port::Parity, std::wstring&) override
    {
        baud_ = baud;
        return true;
    }
    bool Write(const uint8_t* p, size_t n, std::wstring&) override
    {
        sent.emplace_back(p, p + n);
        const DWORD now = GetTickCount();
        for (Later& l : answer(sent.back())) wait_.push_back({ now + l.ms, l.data });
        return true;
    }
    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override
    {
        for (const DWORD start = GetTickCount();; Sleep(2)) {
            const DWORD now = GetTickCount();
            for (size_t i = 0; i < wait_.size(); ++i) {
                if ((int)(now - wait_[i].ms) < 0) continue;
                const size_t k = std::min(n, wait_[i].data.size());
                std::copy(wait_[i].data.begin(), wait_[i].data.begin() + (ptrdiff_t)k, p);
                wait_.erase(wait_.begin() + (ptrdiff_t)i);
                return (int)k;
            }
            if (now - start >= timeoutMs) return 0;
        }
    }
    void Purge() override {}                                        // was noch unterwegs ist, kommt trotzdem an
    void SetLines(bool, bool) override {}
    int Baud() const override { return baud_; }
    bool IsOpen() const override { return open_; }
    bool IsNetwork() const override { return true; }                // keine Wartezeit nach dem Oeffnen
    bool SeesParity() const override { return true; }

private:
    bool open_ = false;
    int baud_ = 2400;
    std::vector<Later> wait_;
};

void TestProtocol()
{
    // ---- Rahmen und Decoder
    {
        Bytes f = MakeShort(0x5B, 1);
        Check(HexString(f) == L"10 5B 01 5C 16", L"Kurztelegramm REQ_UD2 an 1");
        Bytes l = MakeLong(0x53, 5, 0x51, CmdSetPrimary(7));
        Check(HexString(l) == L"68 06 06 68 53 05 51 01 7A 07 2B 16", L"SND_UD Primäradresse 7 an 5: " + HexString(l));
        Frame fr;
        size_t used;
        std::wstring err;
        Check(ParseFrame(l.data(), l.size(), fr, used, err) == Parse::Ok && used == l.size() && fr.ci == 0x51, L"Langtelegramm zerlegen");
        Bytes bad = l;
        bad[9] ^= 1;
        Check(ParseFrame(bad.data(), bad.size(), fr, used, err) == Parse::Bad && err == L"checksum", L"Prüfsummenfehler erkannt");
        Check(ParseFrame(l.data(), 6, fr, used, err) == Parse::NeedMore, L"Unvollständiges Telegramm");
        uint16_t man = 0;
        Check(ManufacturerCode(L"REL", man) && ManufacturerString(man) == L"REL", L"Herstellerkennung REL hin und zurück");
        uint8_t id[4];
        Check(ParseBcdId(L"12345678", id, false) && id[0] == 0x78 && id[3] == 0x12 && BcdId(id) == L"12345678", L"BCD-Kennnummer");
        Check(ParseBcdId(L"1234FFFF", id, true) && id[0] == 0xFF && id[2] == 0x34, L"Kennnummer mit Platzhaltern");
        Check(!ParseBcdId(L"1234FFFF", id, false), L"Platzhalter ohne Erlaubnis abgelehnt");
        Target t;
        Check(ParseTarget(L"5", t, err, true) && !t.secondary && t.primary == 5, L"Adresse 5");
        Check(!ParseTarget(L"253", t, err, true), L"Adresse 253 abgelehnt");
        Check(!ParseTarget(L"251", t, err, true), L"Adresse 251 abgelehnt");
        Check(ParseTarget(L"12345678 REL v01 m07", t, err, true) && t.secondary && t.sec.version == 1 && t.sec.medium == 7 &&
                  ManufacturerString(t.sec.man) == L"REL", L"Sekundäradresse mit Hersteller/Version/Medium");
        Check(ParseTarget(L"10203040 ??? vFF mFF", t, err, true) && t.sec.man == 0xFFFF && t.sec.version == 0xFF, L"Sekundäradresse aus Text() zurücklesen");

        Telegram tg;
        // variable Struktur mit Vorzeichen-BCD, Ganzzahl, Gleitkomma, Klartext-Einheit und VIFE
        Bytes var = { 0x78, 0x56, 0x34, 0x12, 0x24, 0x40, 0x01, 0x07, 0x55, 0x00, 0x00, 0x00,
                      0x0A, 0x5B, 0x01, 0xF0,                         // Vorlauftemperatur BCD4 mit F-Vorzeichen: -1 °C... (0,1 grd Schritt bei 5B = 1 °C)
                      0x04, 0x13, 0x10, 0x27, 0x00, 0x00,             // 10000 l = 10 m³
                      0x05, 0x2B, 0x00, 0x00, 0x48, 0x41,             // 12,5 W als Gleitkomma
                      0x02, 0x7C, 0x03, 0x52, 0x43, 0x48, 0x2A, 0x00, // Klartext-Einheit "HCR", Wert 42
                      0x84, 0x10, 0x06, 0x01, 0x00, 0x00, 0x00,       // Energie Tarif 1: 1 kWh
                      0x02, 0x96, 0x22, 0x05, 0x00,                   // Volumen (VIF 16 + VIFE 22 "pro Stunde")
                      0x2F, 0x2F };
        Bytes vf = MakeLong(0x08, 1, 0x72, var);
        ParseFrame(vf.data(), vf.size(), fr, used, err);
        DecodeResponse(fr, tg, true);
        Check(tg.error.empty() && tg.records.size() == 6, L"Variable Struktur: 6 Datensätze ohne Fehler");
        if (tg.records.size() == 6) {
            Check(tg.records[0].value == L"-1" && tg.records[0].unit == L"°C", L"BCD mit negativem Vorzeichen: " + tg.records[0].value);
            Check(tg.records[1].value == L"10,000" && tg.records[1].unit == L"m³", L"Ganzzahl 32 Bit, Liter → m³: " + tg.records[1].value);
            Check(tg.records[2].value == L"0,0125" && tg.records[2].unit == L"kW" && std::abs(tg.records[2].number - 0.0125) < 1e-9,
                  L"Gleitkomma mit Exponent: " + tg.records[2].value + L" · " + tg.records[2].unit);
            Check(tg.records[3].name == L"HCR" && tg.records[3].value == L"42", L"Klartext-Einheit: " + tg.records[3].name);
            Check(tg.records[4].tariff == 1 && tg.records[4].value == L"1", L"Tarif aus DIFE");
            Check(tg.records[5].note == L"pro Stunde", L"VIFE-Zusatz: " + tg.records[5].note);
        }
        Check(tg.h.status == 0 && MediumName(7, true) == L"Wasser", L"Kopf und Mediumname");
    }

    // ---- Zählerliste: Datei
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        const std::wstring path = std::wstring(tmp) + L"mbcb-selftest-meters.csv";
        std::vector<meters::Meter> a(2);
        a[0].name = L"Wärme; \"EG\"";
        a[0].location = L"Keller";
        a[0].address = L"1";
        a[0].id = L"10203040";
        a[0].man = L"JBX";
        a[0].medium = L"04";
        a[1].name = L"Wasser";
        a[1].address = L"00012345 JBX 02 07";
        a[1].baud = 9600;
        Check(meters::Save(path, a, true), L"Zählerliste speichern");
        std::vector<meters::Meter> b;
        std::wstring err;
        bool ok = meters::Load(path, b, err, true);
        Check(ok && b.size() == 2 && b[0].name == a[0].name && b[0].location == L"Keller" && b[0].medium == L"04" && b[1].address == a[1].address &&
                  b[1].baud == 9600,
              L"Zählerliste lesen (Umlaute, Semikolon, Anführungszeichen)");
        // So speichert Excel: ANSI, führende Nullen weg, Kleinbuchstaben bleiben
        const std::string ansi = "Name;Ort;Adresse;Baudrate;Kennnummer;Hersteller;Medium\r\nK\xFC" "che;;12345;2400;12345;jbx;7\r\n";
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD w = 0;
        WriteFile(h, ansi.data(), (DWORD)ansi.size(), &w, nullptr);
        CloseHandle(h);
        ok = meters::Load(path, b, err, true);
        Check(ok && b.size() == 1 && b[0].name == L"Küche" && b[0].address == L"00012345" && b[0].id == L"00012345" && b[0].man == L"JBX" &&
                  b[0].medium == L"07",
              L"Von Excel gespeicherte Liste (ANSI, Nullen ergänzt)");
        DeleteFileW(path.c_str());
        Check(!meters::Load(path, b, err, true) && err.empty() && b.empty(), L"Fehlende Liste ist kein Fehler");
        Check(!meters::CheckAddress(L"1234FFFF", err, true) && !meters::CheckAddress(L"255", err, true) && meters::CheckAddress(L"254", err, true) &&
                  meters::CheckAddress(L"10203040 JBX 01 04", err, true),
              L"Adressprüfung für die Liste");
        auto rows = meters::CsvParse(L"a;\"b;c\";\"d\"\"e\"\r\n\r\nf;;\n", L';');
        Check(rows.size() == 2 && rows[0].size() == 3 && rows[0][1] == L"b;c" && rows[0][2] == L"d\"e" && rows[1].size() == 3 && rows[1][1].empty(),
              L"CSV zerlegen");
    }

    // ---- Verlaufsdatei (zyklisches Auslesen)
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        const std::wstring path = std::wstring(tmp) + L"mbcb-selftest-verlauf.csv";
        DeleteFileW(path.c_str());
        const std::vector<std::wstring> hdr = { L"Name;Zählerstand", L"Name;Reading" };
        Check(meters::AppendCsv(path, hdr, L"Wärme;12345\r\n") == meters::Append::Ok &&
                  meters::AppendCsv(path, { L"Name;Reading", L"Name;Zählerstand" }, L"Wärme;12346\r\n") == meters::Append::Ok,
              L"Verlauf: anlegen und anhängen (deutsche oder englische Kopfzeile)");
        std::wstring text, first;
        bool exists = false;
        Check(meters::ReadUtf8File(path, text) && text == L"Name;Zählerstand\r\nWärme;12345\r\nWärme;12346\r\n" &&
                  meters::ReadFirstLine(path, first, exists) && exists && first == L"Name;Zählerstand",
              L"Verlauf: eine Kopfzeile, Zeilen in Reihenfolge");
        Check(meters::AppendCsv(path, { L"Name;Ort;Wert" }, L"x\r\n") == meters::Append::HeaderMismatch, L"Verlauf: andere Spalten werden nicht vermischt");
        // gesperrt wie von Excel: nur Lesen erlaubt
        HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD e = 0;
        Check(lock != INVALID_HANDLE_VALUE && meters::AppendCsv(path, hdr, L"Wärme;12347\r\n", &e) == meters::Append::Failed && e == ERROR_SHARING_VIOLATION,
              L"Verlauf: in Excel geöffnete Datei meldet Sperre");
        if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        Check(meters::AppendCsv(path, hdr, L"Wärme;12347\r\n") == meters::Append::Ok && meters::ReadUtf8File(path, text) &&
                  text.size() > 10 && text.substr(text.size() - 13) == L"Wärme;12347\r\n",
              L"Verlauf: nach dem Schließen wird nachgetragen");
        DeleteFileW(path.c_str());
        Check(meters::ReadFirstLine(path, first, exists) && !exists, L"Verlauf: fehlende Datei ist neu");

        // Raster: 14:07:30 -> 14:15 (15 min), 14:15:00 -> 14:30, 23:50 -> 00:00 am naechsten Tag (60 min)
        auto at = [](int d, int h, int mi, int s) {
            SYSTEMTIME st{ 2026, 12, 0, (WORD)d, (WORD)h, (WORD)mi, (WORD)s, 0 };
            FILETIME ft;
            SystemTimeToFileTime(&st, &ft);
            return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        };
        Check(meters::NextSlot(at(17, 14, 7, 30), 15) == at(17, 14, 15, 0) && meters::NextSlot(at(17, 14, 15, 0), 15) == at(17, 14, 30, 0) &&
                  meters::NextSlot(at(17, 23, 50, 0), 60) == at(18, 0, 0, 0) && meters::NextSlot(at(17, 14, 7, 30), 1440) == at(18, 0, 0, 0) &&
                  meters::NextSlot(at(17, 14, 7, 30), 1) == at(17, 14, 8, 0),
              L"Zeitraster für das zyklische Auslesen");

        // Uhr zurueckgestellt: 15 min am Ende der Sommerzeit, taeglich um Mitternacht, kleiner Abgleich, Ruecksprung ueber mehrere Termine
        const uint64_t sec = 10000000ull, hour = 3600 * sec;
        Check(meters::SlotAfterClockBack(at(17, 3, 0, 0), hour, 15) == at(17, 2, 0, 0) && meters::SlotAfterClockBack(at(17, 4, 0, 0), hour, 60) == at(17, 3, 0, 0) &&
                  meters::SlotAfterClockBack(at(18, 0, 0, 0), hour, 1440) == at(18, 0, 0, 0) &&
                  meters::SlotAfterClockBack(at(17, 14, 15, 0), 3 * sec, 15) == at(17, 14, 15, 0) &&
                  meters::SlotAfterClockBack(at(17, 14, 15, 0), 40 * sec, 1) == at(17, 14, 15, 0) &&
                  meters::SlotAfterClockBack(at(17, 14, 15, 0), 24 * hour, 15) == at(16, 14, 15, 0) && meters::SlotAfterClockBack(0, hour, 15) == 0,
              L"Uhr zurückgestellt: der nächste Termin rückt mit");
    }

    // ---- Decoder: Sonderfaelle der Norm (1.6.2)
    {
        auto decode = [](const wchar_t* hex) {
            Bytes b;
            ParseHex(hex, b);
            Frame f;
            size_t used = 0;
            std::wstring err;
            Telegram t;
            if (ParseFrame(b.data(), b.size(), f, used, err) == Parse::Ok && used == b.size()) DecodeResponse(f, t, true);
            else t.error = L"Rahmen " + err;
            return t;
        };
        auto show = [](const Telegram& t) {
            std::wstring s = t.h.idText;
            for (const Record& r : t.records) s += L" | " + r.name + L" " + r.value + L" " + r.unit;
            return t.error.empty() ? s : s + L" | Fehler: " + t.error;
        };
        auto kwh = [](const Telegram& t, size_t i, double v) {
            return i < t.records.size() && t.records[i].name == L"Energie" && t.records[i].unit == L"kWh" && std::abs(t.records[i].number - v) < 1e-9;
        };
        Telegram t = decode(L"68 15 15 68 08 01 72 78 56 34 12 43 04 01 02 00 00 00 00 04 00 40 42 0F 00 6E 16");
        Check(t.error.empty() && t.records.size() == 1 && kwh(t, 0, 1), L"VIF 00 (0,001 Wh) ist Energie: " + show(t));
        t = decode(L"68 15 15 68 08 01 72 78 56 34 12 43 04 01 02 00 00 00 00 04 06 01 00 00 00 E4 16");
        Check(t.error.empty() && t.records.size() == 1 && kwh(t, 0, 1), L"VIF 06 (1 kWh) unverändert: " + show(t));
        t = decode(L"68 14 14 68 08 01 72 78 56 34 12 43 04 01 02 00 00 00 00 0D 06 C2 34 12 F4 16");
        Check(t.error.empty() && t.records.size() == 1 && kwh(t, 0, 1234), L"LVAR C2 ist BCD mit zwei Bytes: " + show(t));
        t = decode(L"68 17 17 68 08 01 72 78 56 34 12 43 04 01 02 00 00 00 00 0D 06 C2 34 12 01 06 2A 25 16");
        Check(t.error.empty() && t.records.size() == 2 && kwh(t, 0, 1234) && kwh(t, 1, 42), L"Datensatz nach LVAR C2 stimmt: " + show(t));
        t = decode(L"68 15 15 68 08 01 76 12 34 56 78 04 43 01 02 00 00 00 00 04 06 00 00 00 01 E8 16");
        Check(t.error.empty() && t.h.idText == L"12345678" && ManufacturerString(t.h.man) == L"ABC" && t.h.version == 1 && t.h.medium == 2 && kwh(t, 0, 1),
              L"CI 76 (MSB zuerst): Kennung und Wert: " + show(t));
        t = decode(L"68 13 13 68 08 01 77 12 34 56 78 01 00 13 13 00 00 12 34 00 00 00 56 57 16");
        Check(t.error.empty() && t.h.fixed && t.h.idText == L"12345678" && t.records.size() == 2 && t.records[0].value == L"123400" && t.records[1].value == L"5600" &&
                  t.records[0].name == L"Energie" && t.records[0].unit == L"GJ",
              L"CI 77 (feste Struktur, MSB zuerst): " + show(t));

        // selbst gebaute Datensaetze: negative und lange BCD-Zahlen, unbekannte Laengenangabe
        auto build = [](const Bytes& records) {
            const Bytes b = Reply(1, L"12345678 JBX 01 02", records);
            Frame f;
            size_t used = 0;
            std::wstring err;
            Telegram t;
            ParseFrame(b.data(), b.size(), f, used, err);
            DecodeResponse(f, t, true);
            return t;
        };
        t = build({ 0x0D, 0x06, 0xD2, 0x34, 0x12, 0x01, 0x06, 0x2A });
        Check(t.records.size() == 2 && t.records[0].value == L"-1234" && kwh(t, 1, 42), L"LVAR D2 ist negatives BCD: " + show(t));
        t = build({ 0x0D, 0x06, 0xCA, 0x90, 0x78, 0x56, 0x34, 0x12, 0x90, 0x78, 0x56, 0x34, 0x12, 0x01, 0x06, 0x2A });
        Check(t.records.size() == 2 && t.records[0].value == L"12345678901234567890" && kwh(t, 1, 42), L"BCD mit 20 Stellen ohne Rundung: " + show(t));
        t = build({ 0x0D, 0x06, 0xF1, 0x34, 0x12, 0x01, 0x06, 0x2A });
        Check(t.records.size() == 1 && Has(t.error, L"LVAR F1"), L"Unbekannte Längenangabe: melden statt raten (" + t.error + L")");
        t = build({ 0x0D, 0x06, 0xC4, 0x34, 0x12 });
        Check(!t.error.empty(), L"LVAR länger als das Telegramm: gemeldet (" + t.error + L")");

        // Ziffern, die keine sind: Rohwert zeigen, nie als Zahl weitergeben
        t = decode(L"68 13 13 68 08 01 73 78 56 34 12 01 00 05 69 EE EE EE EE 34 12 00 00 FD 16");
        meters::Summary s = meters::Summarize({ t });
        Check(t.error.empty() && t.records.size() == 2 && t.records[0].value == L"EEEEEEEE (BCD-Fehler)" && !t.records[0].numeric && t.records[1].value == L"1,234" &&
                  s.value == t.records[0].value && s.unit == L"kWh" && !s.numeric,
              L"Feste Struktur mit ungültigen Ziffern: " + show(t) + L" – Hauptwert " + s.value);

        // ---- Feste Datenstruktur (M-Bus-Dokumentation 6.2 und 8.3)
        t = decode(L"68 13 13 68 08 05 73 78 56 34 12 0A 00 E9 7E 01 00 00 00 35 01 00 00 3C 16");
        s = meters::Summarize({ t });
        Check(t.error.empty() && t.h.idText == L"12345678" && t.h.access == 10 && t.h.medium == 7 && t.records.size() == 2 && t.records[0].name == L"Volumen" &&
                  t.records[0].value == L"0,001" && t.records[0].unit == L"m³" && t.records[0].storage == 0 && t.records[1].value == L"0,135" &&
                  t.records[1].unit == L"m³" && t.records[1].storage == 1 && Has(t.records[1].note, L"Zähler 2, Stichtagswert"),
              L"Feste Struktur, Beispiel der Dokumentation (Wasser, 1 l aktuell, 135 l vom Stichtag): " + show(t));
        Check(s.quantity == L"Volumen" && s.value == L"0,001" && s.unit == L"m³" && s.dueValue == L"0,135" && s.fixed && s.numeric, L"In der Zählerliste: Stand " + s.value +
              L", Stichtag " + s.dueValue);
        t = decode(L"68 13 13 68 08 01 73 78 56 34 12 01 00 0D 4E 34 12 00 00 56 00 00 00 88 16");
        Check(t.error.empty() && t.h.medium == 4 && MediumName(4, true, true) == L"Wärme" && t.records.size() == 2 && t.records[0].value == L"123400" &&
                  t.records[0].unit == L"kJ" && t.records[1].value == L"56" && t.records[1].unit == L"MJ" && t.records[1].storage == 0,
              L"Feste Struktur, zwei Einheiten, beide aktuell: " + show(t));

        // Statusbyte und Einheiten einzeln: u1 und u2 sind die beiden Medium/Einheit-Bytes, a und b die Zaehler, wie sie im Telegramm stehen
        auto fixed = [&](uint8_t status, uint8_t u1, uint8_t u2, const Bytes& a, const Bytes& b, const Bytes& id = { 0x78, 0x56, 0x34, 0x12 }) {
            Bytes d = id;
            d.insert(d.end(), { 0x01, status, u1, u2 });
            d.insert(d.end(), a.begin(), a.end());
            d.insert(d.end(), b.begin(), b.end());
            return decode(HexString(MakeLong(0x08, 1, CI_RSP_FIX, d)).c_str());
        };
        const Bytes c1{ 0x34, 0x12, 0x00, 0x00 }, c2{ 0x56, 0x00, 0x00, 0x00 };
        t = fixed(0x01, 0x05, 0x05, { 0xFE, 0xFF, 0xFF, 0xFF }, { 0x10, 0x27, 0x00, 0x00 });
        Check(t.records.size() == 2 && kwh(t, 0, -2) && kwh(t, 1, 10000) && t.records[0].storage == 0 && StatusText(t.h.status, true, true) == L"in Ordnung",
              L"Statusbit 0: beide Zähler binär mit Vorzeichen, kein Fehler – " + show(t));
        t = fixed(0x02, 0x05, 0x2C, c1, c2);
        s = meters::Summarize({ t });
        Check(t.records.size() == 2 && kwh(t, 0, 1234) && t.records[0].storage == 1 && t.records[1].storage == 1 && s.value.empty() && s.quantity == L"Energie" &&
                  s.dueValue == L"1234" && s.unit == L"kWh" && StatusText(t.h.status, true, true) == L"in Ordnung, beide Werte vom Stichtag",
              L"Statusbit 1: beide Werte vom Stichtag, kein aktueller Stand – " + StatusText(t.h.status, true, true) + L", Stichtagswert " + s.dueValue);
        t = fixed(0xC0, 0x05, 0x05, c1, c2);
        Check(t.records.size() == 2 && kwh(t, 0, 1234) && kwh(t, 1, 56) && t.records[0].storage == 0 && StatusText(t.h.status, true, true) == L"Herstellerbits 6",
              L"Statusbits 6 und 7 gehören dem Hersteller: weiter BCD, aktuelle Werte – " + show(t));
        Check(StatusText(0x0D, true, true) == L"Batterie schwach, dauerhafter Fehler" && StatusText(0x01, true) == L"Anwendung beschäftigt" &&
                  StatusText(0x02, true) == L"Anwendungsfehler" && StatusText(0x00, true, true) == L"in Ordnung",
              L"Statustext: Fehlerbits wie in der variablen Struktur, dort unverändert – " + StatusText(0x0D, true, true));

        // Medien A bis E: hoechstwertiges Byte zuerst, obwohl das CI-Feld 73 lautet; Medium und Einheit selbst bleiben LSB zuerst
        t = fixed(0x00, 0x6C, 0xEC, { 0x00, 0x00, 0x12, 0x34 }, { 0x00, 0x00, 0x00, 0x56 }, { 0x12, 0x34, 0x56, 0x78 });
        Check(t.h.idText == L"12345678" && t.h.medium == 7 && t.records.size() == 2 && t.records[0].value == L"1234" && t.records[0].unit == L"m³" && t.records[1].value == L"56",
              L"Medium D (Wasser, Modus 2) bei CI 73: Kennnummer und Zähler umgekehrt – " + show(t));
        std::wstring bad;
        const int media[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 0x0F, 3, 4, 6, 7, 8, 0x0F };
        for (int m = 0; m < 16; ++m)
            if (const Telegram x = fixed(0, (uint8_t)((m & 3) << 6 | 0x3F), (uint8_t)((m & 12) << 4 | 0x3F), c1, c2); x.h.medium != media[m])
                bad += L" " + std::to_wstring(m) + L":" + HexString(Bytes{ x.h.medium });
        Check(bad.empty(), L"16 Medien der festen Struktur" + bad);

        // Einheiten: Zeit und Datum bleiben Ziffern; 3E = wie der andere Zaehler, aber vom Stichtag; 3F = ohne Einheit; 3A bis 3D reserviert
        struct U { uint8_t code; const wchar_t *name, *value, *unit; };
        const U units[] = {
            { 0x00, L"Zeit", L"00001234", L"h,m,s" }, { 0x01, L"Datum", L"00001234", L"T,M,J" }, { 0x02, L"Energie", L"1,234", L"kWh" }, { 0x04, L"Energie", L"123,4", L"kWh" },
            { 0x05, L"Energie", L"1234", L"kWh" }, { 0x0A, L"Energie", L"123400", L"MWh" }, { 0x0B, L"Energie", L"1234", L"kJ" }, { 0x0E, L"Energie", L"1234", L"MJ" },
            { 0x11, L"Energie", L"1234", L"GJ" }, { 0x14, L"Leistung", L"1,234", L"kW" }, { 0x17, L"Leistung", L"1234", L"kW" }, { 0x1A, L"Leistung", L"1234", L"MW" },
            { 0x1D, L"Leistung", L"1234", L"kJ/h" }, { 0x20, L"Leistung", L"1234", L"MJ/h" }, { 0x25, L"Leistung", L"123400", L"GJ/h" }, { 0x26, L"Volumen", L"0,001234", L"m³" },
            { 0x29, L"Volumen", L"1,234", L"m³" }, { 0x2C, L"Volumen", L"1234", L"m³" }, { 0x2F, L"Volumenstrom", L"0,001234", L"m³/h" }, { 0x32, L"Volumenstrom", L"1,234", L"m³/h" },
            { 0x37, L"Volumenstrom", L"123400", L"m³/h" }, { 0x38, L"Temperatur", L"1,234", L"°C" }, { 0x39, L"Heizkostenverteiler", L"1234", L"Einheiten" },
            { 0x3A, L"Zähler 1", L"1234", L"Einheitencode 3A" }, { 0x3F, L"Zähler 1", L"1234", L"" },
        };
        bad.clear();
        for (const U& x : units) {
            const Telegram y = fixed(0, x.code, 0x3F, c1, c2);
            if (y.records.size() != 2 || y.records[0].name != x.name || y.records[0].value != x.value || y.records[0].unit != x.unit || y.records[0].numeric != (x.code > 1) ||
                y.records[0].storage)
                bad += L" [" + HexString(Bytes{ x.code }) + L": " + show(y) + L"]";
        }
        Check(bad.empty(), L"25 Einheitencodes der festen Struktur" + bad);
        t = fixed(0x00, 0x3E, 0x05, c1, c2);
        s = meters::Summarize({ t });
        Check(t.records.size() == 2 && kwh(t, 0, 1234) && t.records[0].storage == 1 && kwh(t, 1, 56) && t.records[1].storage == 0 && s.value == L"56" && s.dueValue == L"1234",
              L"Code 3E beim ersten Zähler: Stand aus dem zweiten, Stichtagswert aus dem ersten – " + s.value + L" / " + s.dueValue);
        t = fixed(0x00, 0x3E, 0x3E, c1, c2);
        Check(t.records.size() == 2 && t.records[0].unit == L"Einheitencode 3E" && t.records[0].value == L"1234" && t.records[0].storage == 0, L"Zweimal 3E: keine Einheit geraten – " + show(t));
        t = fixed(0x00, 0x05, 0x06, c1, c2);
        s = meters::Summarize({ t });
        Check(s.value == L"1234" && s.dueValue.empty(), L"Zwei aktuelle Werte: kein Stichtagswert");
        // Der Hauptwert richtet sich nach dem Medium, nicht nach der Reihenfolge: Waermezaehler mit Volumen vor Energie, Wasserzaehler mit Durchfluss vor Volumen
        s = meters::Summarize({ fixed(0x00, 0x2C, 0x45, c1, c2) });
        const meters::Summary w = meters::Summarize({ fixed(0x00, 0xF2, 0x6C, c1, c2) });
        Check(s.quantity == L"Energie" && s.value == L"56" && s.unit == L"kWh" && w.quantity == L"Volumen" && w.value == L"56" && w.unit == L"m³",
              L"Hauptwert nach Medium: Wärme " + s.quantity + L" " + s.value + L" " + s.unit + L", Wasser " + w.quantity + L" " + w.value + L" " + w.unit);
        t = fixed(0x00, 0x39, 0x3E, c1, c2);
        s = meters::Summarize({ t });
        Check(s.quantity == L"Heizkostenverteiler" && s.value == L"1234" && s.dueValue == L"56" && s.unit == L"Einheiten", L"Heizkostenverteiler mit fester Struktur: " + s.value + L" / " + s.dueValue);

        // Rohe Bytes: Welche Telegramme darin koennen einen Zaehler aendern?
        Bytes tx{ 0x55, 0x55, 0x68, 0x10 };
        Bytes broken = MakeLong(0x53, 9, CI_DATA_SEND, CmdSetPrimary(7));
        broken[7] ^= 1;
        for (const Bytes& b : { broken, MakeLong(0x53, 253, CI_SELECT, Bytes(8, 0xFF)), MakeShort(0x5B, 5), Bytes{ ACK }, MakeLong(0x08, 5, CI_RSP_VAR, Bytes(12, 0)),
                                MakeLong(0x73, 254, CI_DATA_SEND, CmdSetPrimary(7)), MakeLong(0x53, 6, BaudCI(9600), {}), MakeShort(C_SND_NKE, 255) })
            tx.insert(tx.end(), b.begin(), b.end());
        std::wstring all, change;
        for (const Frame& x : FramesIn(tx)) {
            all += L" " + HexString(Bytes{ x.c, x.a });
            if (CanChange(x)) change += L" " + HexString(Bytes{ x.c, x.a, x.ci });
        }
        Check(all == L" 53 FD 5B 05 00 00 08 05 73 FE 53 06 40 FF" && change == L" 73 FE 51 53 06 BD", L"Rohe Bytes: gültige Telegramme" + all + L", ändern können" + change);
        t = build({ 0x0C, 0x06, 0x1A, 0x45, 0x00, 0x00, 0x0C, 0x13, 0x34, 0x12, 0x00, 0x00 });
        s = meters::Summarize({ t });
        Check(t.records.size() == 2 && s.quantity == L"Energie" && s.value == L"0000451A (BCD-Fehler)" && s.unit == L"kWh" && !s.numeric,
              L"Zählerstand nicht lesbar: kein anderer Wert an seiner Stelle – " + s.quantity + L" " + s.value);

        // Klartext-Einheit mit VIFE (Beispiel der Norm: 45,64 %RH), Korrekturfaktoren
        t = build({ 0x02, 0xFC, 0x03, 0x48, 0x52, 0x25, 0x74, 0xD4, 0x11, 0x01, 0x06, 0x2A });
        Check(t.error.empty() && t.records.size() == 2 && t.records[0].name == L"%RH" && t.records[0].value == L"45,64" && kwh(t, 1, 42),
              L"Klartext-Einheit mit Faktor, der nächste Datensatz stimmt: " + show(t));
        t = build({ 0x02, 0x7C, 0x03, 0x48, 0x52, 0x25, 0x2A, 0x00, 0x01, 0x06, 0x2A });
        Check(t.error.empty() && t.records.size() == 2 && t.records[0].name == L"%RH" && t.records[0].value == L"42" && kwh(t, 1, 42), L"Klartext-Einheit ohne Faktor: " + show(t));
        t = build({ 0x02, 0xFC, 0x05, 0x48, 0x52 });
        Check(Has(t.error, L"Klartext-VIF unvollständig"), L"Klartext-Einheit abgeschnitten: " + t.error);
        t = decode(L"68 16 16 68 08 01 72 78 56 34 12 43 04 01 02 00 00 00 00 04 86 74 40 E2 01 00 FA 16");
        s = meters::Summarize({ t });
        Check(kwh(t, 0, 1234.56) && t.records[0].note.empty() && s.value == L"1234,56" && s.unit == L"kWh", L"Korrekturfaktor 10^-2 eingerechnet: " + show(t));
        t = build({ 0x04, 0x93, 0x77, 0x40, 0xE2, 0x01, 0x00, 0x04, 0x86, 0x7D, 0x40, 0xE2, 0x01, 0x00, 0x04, 0x86, 0xF0, 0x7D, 0x40, 0xE2, 0x01, 0x00,
                    0x04, 0x86, 0xF4, 0x22, 0x40, 0xE2, 0x01, 0x00 });
        Check(t.records.size() == 4 && t.records[0].value == L"1234,56" && t.records[0].unit == L"m³" && kwh(t, 1, 123456000) && kwh(t, 2, 123.456) && kwh(t, 3, 1234.56) &&
                  t.records[3].note == L"pro Stunde",
              L"Faktoren 10, 1000, 10^-6 · 1000 und 10^-2 je Stunde: " + show(t));
    }

    // ---- Telegrammlaenge, Zahlen und Datum aus Eingabefeldern
    {
        const Bytes big = MakeLong(0x53, 1, CI_DATA_SEND, Bytes(MAX_DATA, 0x2F));
        Frame f;
        size_t used = 0;
        std::wstring err;
        Check(big.size() == MAX_DATA + 9 && big[1] == 0xFF && ParseFrame(big.data(), big.size(), f, used, err) == Parse::Ok && f.data.size() == MAX_DATA &&
                  MakeLong(0x53, 1, CI_DATA_SEND, Bytes(MAX_DATA + 1, 0x2F)).empty(),
              L"Langtelegramm: 252 Datenbytes gehen, 253 werden abgelehnt");

        unsigned long long v = 0;
        Check(ParseUInt(L" 42 ", v, 100) && v == 42 && ParseUInt(L"18446744073709551615", v, ~0ULL) && v == ~0ULL && ParseUInt(L"007", v, 9) && v == 7,
              L"Ganze Zahlen lesen, bis 64 Bit");
        Check(!ParseUInt(L"18446744073709551616", v, ~0ULL) && !ParseUInt(L"99999999999999999999999", v, ~0ULL) && !ParseUInt(L"101", v, 100),
              L"Überlauf und Bereich: abgelehnt statt abgeschnitten");
        Check(!ParseUInt(L"", v, 9) && !ParseUInt(L"  ", v, 9) && !ParseUInt(L"-1", v, 9) && !ParseUInt(L"4 2", v, 99) && !ParseUInt(L"0x1", v, 99),
              L"Leere Eingabe, Vorzeichen, Leerzeichen in der Zahl: abgelehnt");

        relay::Date d;
        Check(relay::ParseDateText(L"31.12.2099", d, false) && d.valid && d.year == 2099 && relay::ParseDateText(L" 1.1.26 ", d, false) && d.year == 2026 &&
                  relay::ParseDateText(L"29.02.2028 9:05", d, true) && d.day == 29 && d.hour == 9 && d.minute == 5,
              L"Datum lesen: 2000 bis 2099, zweistelliges Jahr, Schaltjahr, Uhrzeit");
        Check(!relay::ParseDateText(L"01.01.2101", d, false) && !relay::ParseDateText(L"01.01.2100", d, false) && !relay::ParseDateText(L"31.12.1999", d, false) &&
                  !relay::ParseDateText(L"01.01.2127", d, false),
              L"Jahr 2101 wird abgelehnt statt als 2001 gespeichert");
        Check(!relay::ParseDateText(L"29.02.2027", d, false) && !relay::ParseDateText(L"31.04.2026", d, false) && !relay::ParseDateText(L"17.12.2026 24:00", d, true) &&
                  !relay::ParseDateText(L"17.12.2026", d, true) && !relay::ParseDateText(L"17.12.2026 9:05 x", d, true) && !d.valid,
              L"Ungültiges Datum und Rest hinter der Eingabe: abgelehnt");
    }

    // ---- CSV: Zeilenende, Datei nur mit BOM, Sichern
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        const std::wstring path = std::wstring(tmp) + L"mbcb-selftest-anhang.csv";
        auto put = [&path](const std::string& b) {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            DWORD w = 0;
            WriteFile(h, b.data(), (DWORD)b.size(), &w, nullptr);
            CloseHandle(h);
        };
        std::wstring text;
        const std::vector<std::wstring> hdr = { L"Name;Wert" };
        put("\xEF\xBB\xBFName;Wert\r\nalt;1");
        Check(meters::AppendCsv(path, hdr, L"neu;2\r\n") == meters::Append::Ok && meters::ReadUtf8File(path, text) && text == L"Name;Wert\r\nalt;1\r\nneu;2\r\n",
              L"Anhängen an eine Zeile ohne Zeilenende: die Zeilen bleiben getrennt");
        put("Name;Wert");
        Check(meters::AppendCsv(path, hdr, L"neu;2\r\n") == meters::Append::Ok && meters::ReadUtf8File(path, text) && text == L"Name;Wert\r\nneu;2\r\n",
              L"Anhängen an eine Datei, die nur aus der Kopfzeile ohne Zeilenende besteht");
        put("Name;Wert\nalt;1\n");
        Check(meters::AppendCsv(path, hdr, L"neu;2\r\n") == meters::Append::Ok && meters::ReadUtf8File(path, text) && text == L"Name;Wert\nalt;1\nneu;2\r\n",
              L"Vorhandenes Zeilenende (LF): keine Leerzeile");
        put("\xEF\xBB\xBF");
        bool ok = meters::AppendCsv(path, hdr, L"neu;2\r\n") == meters::Append::Ok && meters::ReadUtf8File(path, text) && text == L"Name;Wert\r\nneu;2\r\n";
        put("");
        ok = ok && meters::AppendCsv(path, hdr, L"neu;2\r\n") == meters::Append::Ok && meters::ReadUtf8File(path, text) && text == L"Name;Wert\r\nneu;2\r\n";
        Check(ok, L"Leere Datei oder nur BOM: Kopfzeile kommt dazu, die BOM nur einmal");
        ok = meters::WriteUtf8File(path, L"a;b\r\n") && meters::ReadUtf8File(path, text) && text == L"a;b\r\n" &&
             GetFileAttributesW((path + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES;
        Check(ok, L"Datei ersetzen: Zwischendatei bleibt nicht liegen");
        DeleteFileW(path.c_str());
        Check(!meters::WriteUtf8File(std::wstring(tmp) + L"mbcb-gibt-es-nicht\\x.csv", L"a"), L"Speichern in einen fehlenden Ordner: Fehler wird gemeldet");
    }

    // ---- Zaehlerliste: Kennung der Ablesung gegen den Eintrag
    {
        meters::Meter mt;
        mt.id = L"10203040";
        mt.man = L"JBX";
        meters::Summary su;
        su.header = true;
        su.id = L"10203040";
        su.man = L"JBX";
        bool ok = meters::IdentityMismatch(mt, su, true).empty();
        su.id = L"20304050";
        std::wstring s = meters::IdentityMismatch(mt, su, true);
        ok = ok && Has(s, L"20304050") && Has(s, L"10203040");
        Check(ok, L"Anderer Zähler unter der Adresse: " + s);
        su.id = mt.id;
        su.man = L"REL";
        s = meters::IdentityMismatch(mt, su, true);
        Check(Has(s, L"REL") && Has(s, L"JBX"), L"Gleiche Kennnummer, anderer Hersteller: " + s);
        mt.id.clear();
        mt.man.clear();
        su.id = L"20304050";
        ok = meters::IdentityMismatch(mt, su, true).empty();
        mt.id = L"10203040";
        su.header = false;
        Check(ok && meters::IdentityMismatch(mt, su, true).empty(), L"Ohne Kennung auf einer Seite: kein Widerspruch");
    }
}

void TestScan()
{
    // ---- Bus-Suche
    {
        Session s(L"SIM", 2400, 1);
        std::vector<Found> f;
        Result r = ScanPrimary(*s.m, 0, 10, true, [&](const Found& x) { f.push_back(x); }, nullptr);
        bool p1 = false, p4 = false, coll0 = false;
        for (const Found& x : f) {
            if (x.primary == 1 && x.haveSec && BcdId(x.sec.id) == L"10203040") p1 = true;
            if (x.primary == 4 && x.haveSec && x.sec.medium == 2) p4 = true;
            if (x.primary == 0 && !x.note.empty()) coll0 = true;
        }
        Check(r == Result::Ok && f.size() == 5 && p1 && p4 && coll0, L"Primärsuche 0–10: 5 Treffer, Kollision an 0 gemeldet");

        f.clear();
        int probes = 0;
        r = ScanSecondary(*s.m, L"FFFFFFFF", SecondaryAddress{}, [&](const Found& x) { f.push_back(x); },
                          [&](int, int, const std::wstring&) { ++probes; });
        std::vector<std::wstring> ids;
        for (const Found& x : f) ids.push_back(BcdId(x.sec.id));
        std::sort(ids.begin(), ids.end());
        std::wstring all;
        for (auto& i : ids) all += i + L" ";
        Check(r == Result::Ok && ids.size() == 9 && ids[0] == L"10203040" && ids[1] == L"12345601" && ids[2] == L"12345602" &&
                  ids[8] == L"76543202",
              L"Sekundärsuche: 9 Zähler gefunden (" + all + L")");

        f.clear();
        SecondaryAddress flt;
        ManufacturerCode(L"REL", flt.man);
        r = ScanSecondary(*s.m, L"FFFFFFFF", flt, [&](const Found& x) { f.push_back(x); }, nullptr);
        ids.clear();
        for (const Found& x : f) ids.push_back(BcdId(x.sec.id));
        std::sort(ids.begin(), ids.end());
        Check(r == Result::Ok && ids.size() == 4 && ids[0] == L"24681301" && ids[1] == L"30405060" && ids[3] == L"76543202",
              L"Sekundärsuche nur Hersteller REL: 4 Geräte");
    }
}

void TestBus()
{
    // ---- Simulator: Auslesen
    {
        Session s(L"SIM", 2400);
        std::vector<Telegram> ts;
        Result r = s.m->ReadAll(Prim(1), true, true, ts);
        Check(r == Result::Ok && ts.size() == 1, L"Wärmezähler an Adresse 1 lesen");
        const Record* e = FindRecord(ts, L"Energie");
        Check(e && e->value == L"12345" && e->unit == L"kWh", L"Energie 12345 kWh");
        const Record* v = FindRecord(ts, L"Volumen");
        Check(v && v->value == L"987,65", L"Volumen 987,65 m³");
        const Record* fl = FindRecord(ts, L"Vorlauftemperatur");
        Check(fl && fl->value == L"65,2", L"Vorlauftemperatur 65,2 °C");
        const Record* st = FindRecord(ts, L"Energie", 1);
        Check(st && st->value == L"11000", L"Stichtagswert (Speicher 1)");
        const Record* dt = FindRecord(ts, L"Datum", 1);
        Check(dt && dt->value == L"31.12.2025", L"Stichtagsdatum");

        ts.clear();
        r = s.m->ReadAll(Prim(4), true, true, ts);
        Check(r == Result::Ok && ts.size() == 2, L"Stromzähler: zwei Telegramme über FCB-Wechsel");
        const Record* u = FindRecord(ts, L"Spannung");
        Check(u && u->value == L"230,1" && u->unit == L"V", L"Spannung 230,1 V");
        const Record* c = FindRecord(ts, L"Strom");
        Check(c && c->value == L"5,34", L"Strom 5,34 A");
        const Record* w = FindRecord(ts, L"Energie");
        Check(w && w->value == L"12345,678", L"Energie 12345,678 kWh (Wh-Auflösung)");

        ts.clear();
        r = s.m->ReadAll(Prim(4), true, false, ts);
        Check(r == Result::Ok && ts.size() == 1 && ts[0].moreFollows, L"Nur erstes Telegramm, Hinweis auf weitere");

        ts.clear();
        r = s.m->ReadAll(Prim(99), true, true, ts);
        Check(r == Result::NoReply, L"Adresse 99: keine Antwort");

        ts.clear();
        r = s.m->ReadAll(Sec(L"20304050"), true, true, ts);
        Check(r == Result::Ok && ts.size() == 1 && ts[0].h.idText == L"20304050", L"Lesen über Sekundäradresse");

        ts.clear();
        r = s.m->ReadAll(Sec(L"99999999"), true, true, ts);
        Check(r == Result::NoReply, L"Unbekannte Sekundäradresse: keine Antwort");

        ts.clear();
        r = s.m->ReadAll(Prim(0), true, true, ts);
        Check(r == Result::Invalid || r == Result::Collision, L"Zwei Zähler an Adresse 0: Kollision erkannt");
    }

    // ---- Schreiben
    {
        Session s(L"SIM", 2400);
        Target t = Sec(L"12345601");
        Check(s.m->Address(t) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetPrimary(7)) == Result::Ok, L"Primäradresse 7 über Sekundäradresse setzen");
        std::vector<Telegram> ts;
        Check(s.m->ReadAll(Prim(7), true, true, ts) == Result::Ok && ts[0].h.idText == L"12345601", L"Zähler meldet sich jetzt an Adresse 7");

        uint8_t id[4];
        ParseBcdId(L"87654321", id, false);
        Check(s.m->SndUd(7, CI_DATA_SEND, CmdSetId(id)) == Result::Ok, L"Kennnummer 87654321 schreiben");
        ts.clear();
        Check(s.m->ReadAll(Prim(7), true, true, ts) == Result::Ok && ts[0].h.idText == L"87654321", L"Neue Kennnummer gelesen");

        SecondaryAddress sa;
        ParseBcdId(L"87654321", sa.id, false);
        sa.medium = 0x06;
        Check(s.m->SndUd(7, CI_DATA_SEND, CmdSetSecondary(sa)) == Result::Ok, L"Kennnummer + Medium (Hersteller/Version unverändert)");
        ts.clear();
        Check(s.m->ReadAll(Prim(7), true, true, ts) == Result::Ok && ts[0].h.medium == 0x06 && ManufacturerString(ts[0].h.man) == L"JBX",
              L"Medium geändert, Hersteller unverändert");

        Bytes rec = { 0x0C, 0x13 };
        rec.insert(rec.end(), { 0x11, 0x47, 0x00, 0x00 });     // 4711 BCD
        Check(s.m->SndUd(3, CI_DATA_SEND, rec) == Result::Ok, L"Zählerstand 4711 l am Impulsadapter schreiben");
        ts.clear();
        s.m->ReadAll(Prim(3), true, true, ts);
        const Record* v = FindRecord(ts, L"Volumen");
        Check(v && v->value == L"4,711", L"Zählerstand gelesen: " + (v ? v->value : L"-"));

        size_t before = ts.empty() ? 0 : ts[0].records.size();
        Check(s.m->SndUd(3, CI_APP_RESET, { 0x20 }) == Result::Ok, L"Application Reset 20 (kurzes Telegramm)");
        ts.clear();
        s.m->ReadAll(Prim(3), true, true, ts);
        Check(!ts.empty() && ts[0].records.size() < before, L"Kurzes Telegramm hat weniger Datensätze");
        s.m->SndUd(3, CI_APP_RESET, { 0x30 });

        Check(s.m->SndNke(255) == Result::Ok, L"Rundruf an 255 ohne Antwort");

        Check(s.m->ChangeBaud(Prim(2), 9600) == Result::Ok && s.m->Baud() == 9600, L"Baudrate von Zähler 2 auf 9600 umstellen");
    }
    {
        Session s(L"SIM", 2400);
        std::vector<Telegram> ts;
        Check(s.m->ReadAll(Prim(2), true, true, ts) == Result::NoReply, L"Mit 2400 Baud antwortet Zähler 2 nicht mehr");
    }
    {
        Session s(L"SIM", 9600);
        std::vector<Telegram> ts;
        Check(s.m->ReadAll(Prim(2), true, true, ts) == Result::Ok, L"Mit 9600 Baud antwortet Zähler 2");
        Check(s.m->ChangeBaud(Prim(2), 2400) == Result::Ok, L"Zähler 2 zurück auf 2400 Baud");
    }
    {
        Session s(L"SIM", 2400);
        Check(s.m->SndUd(7, CI_DATA_SEND, CmdSetSecondary(Sec(L"12345601 JBX 02 07").sec)) == Result::Ok && s.m->SndUd(7, CI_DATA_SEND, CmdSetPrimary(0)) == Result::Ok,
              L"Zähler 12345601 wieder wie am Anfang");
    }

    // ---- Baudrate suchen
    {
        Session s(L"SIM", 2400);
        Check(s.m->ChangeBaud(Prim(2), 9600) == Result::Ok, L"Zähler 2 für die Suche auf 9600 Baud");
    }
    {
        Session s(L"SIM", 2400, 1);
        int b = 0;
        Check(FindBaud(*s.m, Prim(2), b, nullptr) == Result::Ok && b == 9600 && s.m->Baud() == 9600, L"Baudrate-Suche Primäradresse 2: 9600");
        s.m->SetBaud(2400);
        b = 0;
        Check(FindBaud(*s.m, Sec(L"20304050"), b, nullptr) == Result::Ok && b == 9600, L"Baudrate-Suche über die Sekundäradresse: 9600");
        s.m->SetBaud(2400);
        b = 0;
        int steps = 0;
        Result r = FindBaud(*s.m, Prim(99), b, [&](int, int, const std::wstring&) { ++steps; });
        Check(r == Result::NoReply && b == 0 && s.m->Baud() == 2400 && steps == 9, L"Adresse 99: keine Baudrate, die alte gilt wieder");
        Check(FindBaud(*s.m, Prim(255), b, nullptr) == Result::Invalid, L"Rundruf 255 wird nicht gesucht");

        meters::Meter mt;
        mt.address = L"2";
        mt.baud = 2400;
        std::vector<Telegram> ts;
        int nb = 0;
        std::wstring err;
        r = meters::ReadMeter(*s.m, mt, true, true, false, ts, nb, err);
        Check(r == Result::NoReply && nb == 0, L"Zählerliste ohne Baudrate-Suche: keine Antwort mit 2400 Baud");
        r = meters::ReadMeter(*s.m, mt, true, true, true, ts, nb, err);
        Check(r == Result::Ok && nb == 9600 && !ts.empty() && ts[0].h.idText == L"20304050", L"Zählerliste findet die neue Baudrate selbst und liest");
        mt.address = L"1234FFFF";
        Check(meters::ReadMeter(*s.m, mt, true, true, true, ts, nb, err) == Result::Invalid && !err.empty(), L"Platzhalter in der Liste abgelehnt");
        s.m->SetBaud(9600);
        Check(s.m->ChangeBaud(Prim(2), 2400) == Result::Ok, L"Zähler 2 wieder auf 2400 Baud");
    }

    // ---- Zählerliste: Hauptwert und Stichtag
    {
        Session s(L"SIM", 2400);
        std::vector<Telegram> ts;
        s.m->ReadAll(Prim(1), true, true, ts);
        meters::Summary su = meters::Summarize(ts);
        Check(su.header && su.id == L"10203040" && su.man == L"JBX" && su.medium == 4, L"Kennung der Ablesung");
        Check(su.quantity == L"Energie" && su.value == L"12345" && su.unit == L"kWh", L"Wärmezähler: Hauptwert Energie " + su.value + L" " + su.unit);
        Check(su.dueValue == L"11000" && su.dueDate == L"31.12.2025", L"Wärmezähler: Stichtag " + su.dueValue + L" am " + su.dueDate);
        Check(!su.meterTime.empty(), L"Uhrzeit des Zählers: " + su.meterTime);
        ts.clear();
        s.m->ReadAll(Prim(2), true, true, ts);
        su = meters::Summarize(ts);
        Check(su.quantity == L"Volumen" && su.value == L"456,789" && su.unit == L"m³" && su.dueValue == L"411,110",
              L"Wasserzähler: Volumen " + su.value + L" m³, Stichtag " + su.dueValue);
        ts.clear();
        s.m->ReadAll(Prim(4), true, true, ts);
        su = meters::Summarize(ts);
        Check(su.quantity == L"Energie" && su.value == L"12345,678" && su.dueValue.empty() && su.medium == 2,
              L"Stromzähler über zwei Telegramme: " + su.value + L" " + su.unit);
    }

    // ---- Echo des Pegelwandlers, Abbrechen
    {
        SetEnvironmentVariableW(L"MBCB_SIM_ECHO", L"1");
        Session s(L"SIM", 2400);
        std::vector<Telegram> ts;
        Result r = s.m->ReadAll(Prim(1), true, true, ts);
        bool echoNote = false;
        for (auto& l : s.log)
            if (l.find(L"Echo") != std::wstring::npos) echoNote = true;
        Check(r == Result::Ok && echoNote, L"Pegelwandler mit Echo: Echo ausgeblendet");
        SetEnvironmentVariableW(L"MBCB_SIM_ECHO", nullptr);
    }
    {
        Session s(L"SIM", 2400, 2);
        s.cancel = true;
        std::vector<Telegram> ts;
        Check(s.m->ReadAll(Prim(1), true, true, ts) == Result::Cancelled, L"Abbrechen wird beachtet");
    }
}

void TestTargets()
{
    // ---- Treffer der Bus-Suche: nur eindeutige taugen als Ziel
    Session s(L"SIM", 2400);
    std::vector<Found> f;
    auto add = [&f](const Found& x) { f.push_back(x); };
    ScanPrimary(*s.m, 0, 2, true, add, nullptr);
    Check(f.size() == 3 && f[0].ambiguous && FoundAddress(f[0]).empty() && !f[1].ambiguous && FoundAddress(f[1]) == L"1", L"Primärsuche: zwei Zähler an 0 ergeben keine Adresse");
    f.clear();
    ScanSecondary(*s.m, L"1234FFFF", SecondaryAddress{}, add, nullptr);
    Check(f.size() == 2 && FoundAddress(f[0]) == L"12345601 JBX 02 07" && FoundAddress(f[1]) == L"12345602 JBX 02 16",
          L"Sekundärsuche: vollständige Adresse mit Hersteller, Version, Medium");

    // ---- Schreiben: abgelehnte Ziele, ohne dass ein Schreibtelegramm hinausgeht
    auto refused = [&s](const Target& t, const wchar_t* what, const wchar_t* part) {
        s.log.clear();
        const Result r = s.m->AddressForWrite(t);
        Check(r == Result::Refused && Has(s.m->Why(), part) && !LogHas(s, L"SND_UD CI") && LogHas(s, L"Nicht gesendet"), std::wstring(what) + L": " + s.m->Why());
    };
    refused(Sec(L"1234FFFF"), L"Platzhalter in der Kennnummer", L"Platzhalter");
    refused(Prim(0), L"Adresse 0 mit zwei Zählern", L"mehrere Zähler");
    refused(Prim(254), L"Testadresse 254 mit mehreren Zählern", L"mehrere Zähler");
    Target t = Prim(1), x;
    t.sec = Sec(L"20304050 JBX 02 07").sec;
    refused(t, L"Anderer Zähler als zuletzt gelesen", L"erwartet 20304050 JBX 02 07, gelesen 10203040 JBX 01 04");
    t.sec = Sec(L"10203040 JBX 01 04").sec;
    Check(s.m->AddressForWrite(t, &x) == Result::Ok && x.primary == 1 && AddressText(x.sec) == L"10203040 JBX 01 04", L"Erwarteter Zähler an Adresse 1: erlaubt");
    Check(s.m->AddressForWrite(Prim(2), &x) == Result::Ok && AddressText(x.sec) == L"20304050 JBX 02 07", L"Ein Zähler an Adresse 2: erlaubt, Kennung bekannt");
    Check(s.m->AddressForWrite(Sec(L"10203040 * * *"), &x) == Result::Ok && AddressText(x.sec) == L"10203040 JBX 01 04" &&
              LogHas(s, L"Auswahl 10203040 JBX v01 m04"),
          L"Nur Kennnummer angegeben: auf den einen Zähler eingeengt, der antwortet");
    Check(s.m->AddressForWrite(Prim(99)) == Result::NoReply && s.m->AddressForWrite(Sec(L"99999999")) == Result::NoReply, L"Niemand da: keine Antwort statt Schreiben");

    // zwei Zaehler mit gleicher Kennnummer: erst Hersteller, Version und Medium unterscheiden sie
    uint8_t id[4];
    ParseBcdId(L"12345601", id, false);
    Check(s.m->AddressForWrite(Sec(L"12345602 JBX 02 16")) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetId(id)) == Result::Ok, L"Zweiter Zähler bekommt dieselbe Kennnummer");
    f.clear();
    ScanSecondary(*s.m, L"12345601", SecondaryAddress{}, add, nullptr);
    Check(f.size() == 1 && f[0].ambiguous && FoundAddress(f[0]).empty(), L"Gleiche Kennnummer: Treffer nennt keine Adresse zum Übernehmen");
    refused(Sec(L"12345601"), L"Kennnummer doppelt vergeben", L"mehrere Zähler");
    {
        // beide im Gleichtakt: Die Pruefsumme der Ueberlagerung stimmt je nach Zaehlerstand und Uhrzeit zufaellig, die Paritaet nicht
        Frame fr;
        int clean = 0, flagged = 0;
        const bool sel = s.m->Select(Sec(L"12345601").sec) == Result::Ok;
        for (int k = 0; k < 128; ++k) {
            clean += s.m->ReqUd2(ADDR_NETWORK, fr, 0) == Result::Ok;
            flagged += s.m->Last().uart != 0;
        }
        Check(sel && !clean && flagged == 128, L"128 überlagerte Antworten: keine gilt als fehlerfrei, jede fällt an der Parität auf");
    }
    Check(s.m->ChangeBaud(Sec(L"12345601"), 9600) == Result::Refused && s.m->ChangeBaud(Prim(0), 9600) == Result::Refused && s.m->Baud() == 2400,
          L"Baudrate ändern: mehrdeutiges Ziel abgelehnt");
    ParseBcdId(L"12345602", id, false);
    Check(s.m->AddressForWrite(Sec(L"12345601 JBX 02 16")) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetId(id)) == Result::Ok,
          L"Vollständige Sekundäradresse trifft genau einen der beiden");
    f.clear();
    ScanSecondary(*s.m, L"1234FFFF", SecondaryAddress{}, add, nullptr);
    Check(f.size() == 2 && FoundAddress(f[0]) == L"12345601 JBX 02 07" && FoundAddress(f[1]) == L"12345602 JBX 02 16", L"Der andere Zähler blieb unverändert");

    // ---- Rundruf: gesendet, aber nicht bestaetigt
    s.log.clear();
    Result r = s.m->ChangeBaud(Prim(255), 9600);
    Check(r == Result::Ok && s.m->Last().blind && s.m->Baud() == 9600 && LogHas(s, L"bestätigt kein Zähler"), L"Baudrate per Rundruf: gilt als nicht bestätigt");
    std::vector<Telegram> ts;
    Check(s.m->ReadAll(Prim(1), true, true, ts) == Result::Ok && !s.m->Last().blind, L"Ob er umgestellt hat, zeigt das Auslesen");
    Check(s.m->ChangeBaud(Prim(255), 2400) == Result::Ok && s.m->SndNke(1) == Result::Ok, L"Rundruf zurück auf 2400 Baud");
}

void TestReplies()
{
    const Bytes ack{ ACK }, kwh{ 0x04, 0x06, 0x2A, 0x00, 0x00, 0x00 };          // Energie 42 kWh
    const wchar_t *idA = L"12345678 JBX 01 07", *idB = L"87654321 JBX 01 07";
    auto isReq = [](const Bytes& tx) { return tx[0] == 0x10 && (tx[1] & 0xCF) == 0x4B; };
    std::vector<Telegram> ts;
    Frame fr;

    // ---- FCB: Schreiben und Lesen zaehlen getrennt, nach SND_NKE beginnen beide mit 1
    {
        Script s([&](const Bytes& tx, int) { return isReq(tx) ? Reply(5, idA, kwh) : ack; });
        bool ok = s.m->SndNke(5) == Result::Ok && s.m->SndUd(5, CI_DATA_SEND, CmdSetPrimary(5)) == Result::Ok && s.m->ReqUd2(5, fr) == Result::Ok &&
                  s.m->ReqUd2(5, fr) == Result::Ok && s.m->SndUd(5, CI_DATA_SEND, CmdSetPrimary(5)) == Result::Ok;
        Check(ok && CFields(s.io.sent) == L"40 73 7B 5B 53", L"FCB nach SND_NKE: Schreiben beginnt mit 73, Lesen mit 7B (" + CFields(s.io.sent) + L")");
        s.io.sent.clear();
        Target x;
        ok = s.m->AddressForWrite(Prim(5), &x) == Result::Ok && s.m->SndUd(s.m->Addr(x), CI_DATA_SEND, CmdSetPrimary(5)) == Result::Ok;
        Check(ok && CFields(s.io.sent) == L"40 7B 40 73", L"Schreiben nach der Rückfrage: kein Zähler hält es für eine Wiederholung (" + CFields(s.io.sent) + L")");
        s.io.sent.clear();
        ok = s.m->Select(Sec(idA).sec) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetPrimary(5)) == Result::Ok;
        Check(ok && CFields(s.io.sent) == L"53 73", L"Schreiben nach der Auswahl: C-Feld 73 (" + CFields(s.io.sent) + L")");
    }

    // ---- Antwort eines anderen Zaehlers
    {
        Script s([&](const Bytes& tx, int) { return isReq(tx) ? Reply(6, idB, kwh) : ack; });
        ts.clear();
        bool ok = s.m->ReadAll(Prim(5), true, true, ts) == Result::Invalid && ts.empty() && s.m->Last().fault == Fault::Unexpected &&
                  Has(s.m->Why(), L"Absenderadresse 6") && LogHas(s, L"Antwort verworfen");
        Check(ok, L"Falscher Absender: " + s.m->Why());
        ok = s.m->ReadAll(Sec(idA), true, true, ts) == Result::Invalid && ts.empty() && Has(s.m->Why(), L"87654321 JBX 01 07") && Has(s.m->Why(), L"12345678 JBX 01 07");
        Check(ok, L"Falsche Kennung nach der Auswahl: " + s.m->Why());
        Check(s.m->ReadAll(Sec(L"8765FFFF"), true, true, ts) == Result::Ok && ts.size() == 1, L"Auswahl mit Platzhaltern: passende Kennung gilt");
        ts.clear();
        Check(s.m->ReadAll(Prim(254), true, true, ts) == Result::Ok && ts.size() == 1 && ts[0].address == 6, L"Testadresse 254: Antwort trägt die eigene Adresse, gilt");
        ok = s.m->AddressForWrite(Prim(5)) == Result::Refused && Has(s.m->Why(), L"Absenderadresse 6");
        Check(ok, L"Schreiben, wenn ein anderer antwortet: " + s.m->Why());
    }
    {
        // verspaetete Antwort auf eine fruehere Anfrage, danach die richtige
        Script s([&](const Bytes& tx, int n) { return !isReq(tx) ? ack : n == 1 ? Reply(6, idB, kwh) : Reply(5, idA, kwh); }, 1);
        ts.clear();
        Check(s.m->ReadAll(Prim(5), true, true, ts) == Result::Ok && ts.size() == 1 && ts[0].h.idText == L"12345678" && CFields(s.io.sent) == L"40 7B 7B",
              L"Verspätete fremde Antwort: verworfen, die Wiederholung (gleiches FCB) liefert die richtige");
    }
    {
        Script s([&](const Bytes& tx, int) { return isReq(tx) ? Reply(5, idA, kwh) : ack; });
        s.io.stall = 60;
        ts.clear();
        Check(s.m->ReadAll(Prim(5), false, true, ts) == Result::Ok && ts.size() == 1 && s.io.sent.size() == 1,
              L"PC steht länger still, als die Antwort dauern darf: Sie liegt schon im Puffer und zählt");
    }
    {
        Script s([&](const Bytes& tx, int) { return isReq(tx) ? ack : Reply(5, idA, kwh); });
        const bool nke = s.m->SndNke(5) == Result::Invalid && s.m->Last().fault == Fault::Unexpected;
        Check(nke && s.m->ReqUd2(5, fr) == Result::Invalid && s.m->Last().fault == Fault::Unexpected && Has(s.m->Why(), L"nur eine Bestätigung"),
              L"Bestätigung statt Daten und umgekehrt: nicht verwechselt");
    }

    // ---- mehrere Geraete an einer Adresse, Geraete ohne Daten
    {
        Script s([&](const Bytes& tx, int) {
            if (!isReq(tx)) return ack;
            Bytes b = Reply(5, idA, kwh), c = Reply(5, idB, kwh);
            b.insert(b.end(), c.begin(), c.end());
            return b;
        });
        const bool ok = s.m->AddressForWrite(Prim(5)) == Result::Refused && Has(s.m->Why(), L"mindestens zwei Geräte");
        Check(ok, L"Zwei vollständige Antworten: " + s.m->Why());
    }
    {
        // Ueberlagerung zweier Zaehler, deren Pruefsumme zufaellig stimmt: Eine solche Kennung gibt es nicht
        const wchar_t* mix = L"12345678 JBX 01 06";
        const Bytes one = Reply(5, mix, kwh);
        Bytes bad = one;
        bad[bad.size() - 2] ^= 0x10;
        auto then = [&](const Bytes& next) {                                    // die erste Datenantwort ist one, alle weiteren sind next
            return [&, next, k = std::make_shared<int>(0)](const Bytes& tx, int) { return !isReq(tx) ? ack : (*k)++ ? next : one; };
        };
        Script a(then(bad)), b(then(Reply(5, idA, kwh))), c(then(one)), d(then(ack)), e(then({})), com(then(bad));
        for (Script* s : { &a, &b, &c, &d, &e }) s->io.blindParity = true;
        bool ok = a.m->AddressForWrite(Prim(5)) == Result::Refused && Has(a.m->Why(), L"keine fehlerfreie Antwort (Prüfsumme falsch)");
        Check(ok, L"Gateway, zweite Antwort gestört: " + a.m->Why());
        ok = b.m->AddressForWrite(Prim(5)) == Result::Refused && Has(b.m->Why(), L"mindestens zwei Geräte") &&
             LogHas(b, L"verschiedener Kennung (12345678 JBX 01 06, 12345678 JBX 01 07)");
        Check(ok, L"Gateway, zweite Antwort mit anderer Kennung: " + b.m->Why());
        ok = c.m->AddressForWrite(Prim(5)) == Result::Ok && CFields(c.io.sent) == L"40 7B 5B" && d.m->AddressForWrite(Prim(5)) == Result::Ok &&
             e.m->AddressForWrite(Prim(5)) == Result::Ok;
        Check(ok, L"Gateway, zweite Antwort gleich, nur bestätigt oder ausgeblieben: Schreiben erlaubt");
        Check(com.m->AddressForWrite(Prim(5)) == Result::Ok && CFields(com.io.sent) == L"40 7B", L"COM-Anschluss meldet Paritätsfehler: eine Antwort genügt");
        Script s([&](const Bytes& tx, int n) { return isReq(tx) ? one : n ? Bytes{} : ack; });
        ok = s.m->AddressForWrite(Sec(L"12345678")) == Result::Refused && Has(s.m->Why(), L"Mit dieser vollständigen Adresse ausgewählt, antwortet aber kein Zähler");
        Check(ok, L"Antwort eines Zählers, den es nicht gibt: " + s.m->Why());

        // Suche am Gateway: zwei Zaehler, deren gemeinsame Antwort beim ersten Mal stimmig aussieht
        const wchar_t *id1 = L"12345671 JBX 01 07", *id2 = L"12345672 JBX 01 07", *both = L"12345670 JBX 01 07";
        Bytes torn = Reply(0, both, kwh);
        torn[torn.size() - 2] ^= 0x10;
        bool sel1 = true, sel2 = true, first = true;
        Script g([&](const Bytes& tx, int) -> Bytes {
            if (tx[0] == 0x68 && tx[6] == CI_SELECT) {
                SecondaryAddress p;
                std::copy(tx.begin() + 7, tx.begin() + 11, p.id);
                sel1 = Matches(p, Sec(id1).sec);
                sel2 = Matches(p, Sec(id2).sec);
                return sel1 || sel2 ? ack : Bytes{};
            }
            if (!isReq(tx)) return ack;
            if (sel1 && sel2) return std::exchange(first, false) ? Reply(0, both, kwh) : torn;
            return sel1 || sel2 ? Reply(0, sel1 ? id1 : id2, kwh) : Bytes{};
        });
        g.io.blindParity = true;
        std::vector<Found> found;
        auto add = [&found](const Found& x) { found.push_back(x); };
        ScanPrimary(*g.m, 0, 0, true, add, nullptr);
        Check(found.size() == 1 && found[0].ambiguous && FoundAddress(found[0]).empty(), L"Gateway, Primärsuche: zwei Zähler an 0 ergeben keine Adresse");
        found.clear();
        first = true;
        ScanSecondary(*g.m, L"1234567F", SecondaryAddress{}, add, nullptr);
        Check(found.size() == 2 && FoundAddress(found[0]) == id1 && FoundAddress(found[1]) == id2, L"Gateway, Sekundärsuche: findet beide Zähler statt eines, den es nicht gibt");
    }
    {
        Script s([&](const Bytes& tx, int) { return isReq(tx) ? Bytes{} : ack; });
        Check(s.m->AddressForWrite(Prim(5)) == Result::Refused && s.m->Unsure() == DOUBT_TARGET && Has(s.m->Why(), L"es kamen aber keine Daten") &&
                  s.m->AddressForWrite(Prim(5), nullptr, -1, DOUBT_TARGET) == Result::Ok,
              L"Gerät ohne Messwerte: über die Primäradresse schreibbar, nach Rückfrage – " + s.m->Why());
        Target t = Prim(5);
        t.sec = Sec(idA).sec;
        Check(s.m->AddressForWrite(t) == Result::Refused && s.m->AddressForWrite(Prim(254)) == Result::Refused && s.m->AddressForWrite(Sec(L"12345678")) == Result::Refused,
              L"Ohne Daten kein Schreiben an erwartete Kennung, 254 oder unvollständige Sekundäradresse");
    }

    // ---- Zaehler ohne Ende, zu langes Telegramm
    {
        Bytes more = kwh;
        more.push_back(0x1F);
        Script s([&](const Bytes& tx, int) { return isReq(tx) ? Reply(5, idA, more) : ack; });
        ts.clear();
        const Result r = s.m->ReadAll(Prim(5), true, true, ts);
        Check(r == Result::Ok && ts.size() == (size_t)Master::MAX_TELEGRAMS && Has(ts.back().error, L"nach 16 Telegrammen") && meters::Summarize(ts).note == ts.back().error,
              L"Mehr als 16 Telegramme: als unvollständig gemeldet – " + ts.back().error);
        s.io.sent.clear();
        const bool ok = s.m->SndUd(5, CI_DATA_SEND, Bytes(MAX_DATA + 1, 0x2F)) == Result::Refused && s.io.sent.empty() && Has(s.m->Why(), L"252");
        Check(ok, L"Zu viele Datenbytes: " + s.m->Why());
    }

    // ---- Baudrate aendern
    {
        // reply: Bestaetigung ja/nein; take: der Zaehler uebernimmt die neue Baudrate; alive: er antwortet danach noch
        auto change = [&](bool reply, bool take, bool alive, Script& s) {
            auto meter = std::make_shared<int>(2400);
            s.io.answer = [&s, &ack, &kwh, idA, isReq, meter, reply, take, alive](const Bytes& tx, int) -> Bytes {
                if (*meter != s.io.Baud()) return {};
                if (const int b = tx[0] == 0x68 ? CIToBaud(tx[6]) : 0) {
                    *meter = !alive ? 0 : take ? b : *meter;
                    return reply ? ack : Bytes{};
                }
                return isReq(tx) ? Reply(5, idA, kwh) : ack;
            };
            return s.m->ChangeBaud(Prim(5), 9600);
        };
        Script a(nullptr), b(nullptr), c(nullptr), d(nullptr), e(nullptr);
        Check(change(true, true, true, a) == Result::Ok && a.m->Baud() == 9600, L"Baudrate ändern: bestätigt und übernommen");
        Check(change(false, true, true, b) == Result::Ok && b.m->Baud() == 9600, L"Baudrate ändern: Bestätigung verloren, der Zähler antwortet trotzdem mit 9600 Baud");
        bool ok = change(true, false, true, c) == Result::NoReply && c.m->Baud() == 2400 && Has(c.m->Why(), L"nicht übernommen");
        Check(ok, L"Bestätigt, aber nicht übernommen: " + c.m->Why());
        ok = change(false, false, true, d) == Result::NoReply && d.m->Baud() == 2400 && Has(d.m->Why(), L"antwortet weiter mit 2400 Baud");
        Check(ok, L"Weder bestätigt noch übernommen: " + d.m->Why());
        ok = change(true, true, false, e) == Result::NoReply && Has(e.m->Why(), L"ist offen") && Has(e.m->Why(), L"2400 und 9600 Baud");
        Check(ok, L"Danach stumm: " + e.m->Why());
        Script g([&](const Bytes& tx, int) { return isReq(tx) ? Reply(5, idA, kwh) : ack; });
        g.io.onlyBaud = 2400;
        ok = g.m->ChangeBaud(Prim(5), 9600) == Result::Refused && g.io.sent.empty() && g.m->Baud() == 2400;
        Check(ok, L"Anschluss kann die Baudrate nicht: Zähler bleibt unberührt – " + g.m->Why());
        Check(g.m->AddressForWrite(Prim(255)) == Result::Ok && g.io.sent.empty(), L"Rundruf 255: ohne Vorabfrage");
    }
}

// Schreiben an genau einen Zaehler: was die Rueckfrage erkennt, wie der Befehl ankommt, Baudratenwechsel
void TestWrites()
{
    const wchar_t *idA = L"12345678 JBX 01 07", *idB = L"87654321 JBX 01 07";
    const Bytes cmd = CmdSetPrimary(7);
    auto write = [&cmd](Script& s, const Target& t, Target* used = nullptr, int accept = DOUBT_NONE) {
        Target x;
        Result r = s.m->AddressForWrite(t, &x, -1, accept);
        if (used) *used = x;
        return r == Result::Ok ? s.m->SndUd(s.m->Addr(x), CI_DATA_SEND, cmd) : r;
    };

    // ---- Zwei Auftraege nacheinander: Jeder Befehl wird ausgefuehrt, keiner fuer eine Wiederholung gehalten
    {
        std::wstring bad;
        for (int kind = 0; kind < 20; ++kind) {
            const bool noNke = kind >= 16;                  // kennt SND_NKE nicht: Sein FCB beginnt nur nach einer Auswahl neu
            FakeMeter x{ 7, idA };
            x.oneFcb = kind & 1;
            x.selectable = noNke || !(kind & 2);
            x.ackNke = !noNke && !(kind & 4);
            x.obeysNke = !noNke;
            const bool blind = kind & (noNke ? 2 : 8);
            Target targets[] = { Prim(7), Prim(254), Sec(idA), Sec(L"12345678"), Prim(255) };
            for (const Target& t : targets) {
                if (t.secondary && !x.selectable) continue;
                if (noNke && t.primary == ADDR_BROADCAST) continue;             // ein Rundruf waehlt niemanden aus
                FakeBus bus{ { x }, {} };
                int ok = 0;
                for (int job = 0; job < 2; ++job) ok += write(*bus.Job(2400, blind), t) == Result::Ok;
                if (ok != 2 || bus.m[0].written != 2 || bus.m[0].repeated)
                    bad += L" [Art " + std::to_wstring(kind) + L", " + t.Text() + L": " + std::to_wstring(ok) + L" bestätigt, " + std::to_wstring(bus.m[0].written) + L" ausgeführt]";
            }
        }
        Check(bad.empty(), L"Zwei Aufträge nacheinander, 20 Arten von Zählern: jeder Befehl wird ausgeführt" + bad);
    }

    // ---- 254: geschrieben wird ueber die Kennung dessen, der geantwortet hat
    {
        FakeBus bus{ { { 7, idA } }, {} };
        Target used;
        auto s = bus.Job();
        Check(write(*s, Prim(254), &used) == Result::Ok && used.secondary && AddressText(used.sec) == idA && LogHas(*s, L"Geschrieben wird über die Sekundäradresse"),
              L"Testadresse 254: Der Befehl geht an die Sekundäradresse des Zählers, der geantwortet hat");
        bus.m[0].selectable = false;
        Check(write(*bus.Job(), Prim(254), &used) == Result::Ok && !used.secondary && used.primary == 254, L"Kennt er seine Sekundäradresse nicht, bleibt es bei 254");
        // wie ein Impulsadapter mit zwei Eingaengen, der nach SND_NKE wieder mit dem ersten antwortet
        int port = 1;
        Script p([&](const Bytes& tx, int) {
            if (tx[0] == 0x10 && tx[1] == C_SND_NKE) port = 0;
            return tx[0] == 0x68 && tx[6] == CI_SELECT ? Bytes{} : tx[0] == 0x10 && tx[1] != C_SND_NKE ? Reply(port ? 12 : 11, port ? idB : idA, {}) : Bytes{ ACK };
        });
        const bool ok = write(p, Prim(254)) == Result::Refused && !LogHas(p, L"SND_UD CI") && Has(p.m->Why(), L"Primäradresse 12, nach SND_NKE das mit Primäradresse 11");
        Check(ok, L"254, nach SND_NKE antwortet ein anderer: " + p.m->Why());
    }

    // ---- Zwillinge: gleiche vollstaendige Sekundaeradresse
    {
        FakeBus bus{ { { 5, idA }, { 6, idA } }, {} };
        auto s = bus.Job();
        bool ok = write(*s, Sec(idA)) == Result::Refused && !bus.m[0].written && !bus.m[1].written && Has(s->m->Why(), L"nach Primäradressen zeigt, ob mehrere Zähler diese Kennung tragen");
        Check(ok, L"Zwei Zähler mit derselben vollständigen Sekundäradresse: " + s->m->Why());
        ok = write(*bus.Job(), Prim(6)) == Result::Ok && !bus.m[0].written && bus.m[1].written == 1;
        Check(ok, L"Über die eigene Primäradresse ist einer der beiden zu erreichen");
        std::wstring why;
        for (int n = 2; n <= 4; ++n)
            for (bool blind : { false, true }) {
                FakeBus b{ { { 1, idA }, { 2, idA } }, {} };
                b.lucky = n;
                auto j = b.Job(2400, blind);
                const Result r = write(*j, Sec(idA));
                ok = ok && r == Result::Refused && !b.m[0].written && !b.m[1].written;
                if (j->m->Unsure() == DOUBT_TARGET) why = j->m->Why();
            }
        Check(ok && Has(why, L"mal gestörte (Prüfsumme falsch), mal fehlerfreie"), L"Zwillinge, jede zweite bis vierte Überlagerung scheinbar fehlerfrei: " + why);
        ok = true;
        for (int n = 2; n <= 4; ++n)
            for (bool blind : { false, true }) {
                FakeBus b{ { { 5, idA }, { 6, idA } }, {} };
                b.m[0].garbled = 1;
                b.lucky = n;
                auto j = b.Job(2400, blind);
                ok = ok && write(*j, Prim(5)) == Result::Refused && j->m->Unsure() == DOUBT_TARGET && !b.m[0].written && !b.m[1].written;
            }
        Check(ok, L"Primäradresse nach gestörter Antwort: nicht über eine Sekundäradresse, auf die auch der Zwilling hört");
        FakeBus one{ { { 5, idA } }, {} };
        ok = true;
        for (int n = 1; n <= 3; ++n) {
            one.m[0].garbled = n;
            ok = ok && write(*one.Job(), Sec(idA)) == Result::Ok && one.m[0].written == n;
        }
        Check(ok, L"Ein Zähler auf gestörter Leitung: nach drei fehlerfreien Antworten in Folge ohne Rückfrage");
    }
    {
        // dasselbe im Simulator: Der zweite neue Zaehler bekommt Adresse 5 und danach die Kennung des ersten
        Session s(L"SIM", 2400);
        Target x;
        const Target twin = Sec(L"12345601 JBX 02 07");
        bool ok = s.m->AddressForWrite(Sec(L"12345602"), &x) == Result::Ok && s.m->SndUd(s.m->Addr(x), CI_DATA_SEND, CmdSetPrimary(5)) == Result::Ok &&
                  s.m->AddressForWrite(Prim(5), &x) == Result::Ok && s.m->SndUd(5, CI_DATA_SEND, CmdSetSecondary(twin.sec)) == Result::Ok;
        Check(ok, L"Simulator: Zwilling mit Adresse 5 angelegt");
        s.log.clear();
        ok = s.m->AddressForWrite(twin, &x) == Result::Refused && s.m->ChangeBaud(twin, 9600) == Result::Refused && !LogHas(s, L"SND_UD CI") && !LogHas(s, L"Baudrate 9600");
        Check(ok, L"Simulator, Zwillinge: nichts geschrieben – " + s.m->Why());
        ok = s.m->AddressForWrite(Prim(5), &x) == Result::Ok && s.m->SndUd(5, CI_DATA_SEND, CmdSetSecondary(Sec(L"12345602 JBX 02 16").sec)) == Result::Ok &&
             s.m->AddressForWrite(Prim(5), &x) == Result::Ok && s.m->SndUd(5, CI_DATA_SEND, CmdSetPrimary(0)) == Result::Ok;
        Check(ok, L"Simulator wieder wie am Anfang");
    }

    // ---- Der zweite Zaehler schweigt zeitweise
    {
        const Bytes a = Reply(5, idA, {}), b = Reply(5, idB, {});
        Bytes both = a, bad = a;
        both.insert(both.end(), b.begin(), b.end());
        bad[bad.size() - 2] ^= 0x10;
        auto isReq = [](const Bytes& tx) { return tx[0] == 0x10 && (tx[1] & 0xCF) == 0x4B; };
        int req = 0;
        Script s([&](const Bytes& tx, int) { return !isReq(tx) ? Bytes{ ACK } : req++ ? a : both; }, 3);
        bool ok = write(s, Prim(5)) == Result::Refused && req == 1 && Has(s.m->Why(), L"mindestens zwei Geräte") && s.m->Unsure() == DOUBT_NONE;
        Check(ok, L"Zwei vollständige Antworten, danach nur noch eine: der Beweis zählt, nicht die Wiederholung – " + s.m->Why());
        req = 0;
        Script t([&](const Bytes& tx, int) { return !isReq(tx) ? Bytes{ ACK } : req++ < 3 ? bad : Bytes{}; }, 3);
        ok = write(t, Prim(5)) == Result::Refused && Has(t.m->Why(), L"keine fehlerfreie Antwort (Prüfsumme falsch)") && t.m->Unsure() == DOUBT_NONE;
        Check(ok, L"Dreimal gestört, dann keine Antwort: " + t.m->Why());

        FakeBus bus{ { { 5, idA } }, {} };
        bus.m[0].garbled = 2;
        Target used;
        Check(write(*bus.Job(), Prim(5), &used) == Result::Ok && used.secondary && AddressText(used.sec) == idA && bus.m[0].written == 1,
              L"Zweimal gestört, dann fehlerfrei: geschrieben wird über die Sekundäradresse");
        bus.m[0].garbled = 2;
        bus.m[0].selectable = false;
        auto u = bus.Job();
        ok = write(*u, Prim(5)) == Result::Refused && u->m->Unsure() == DOUBT_TARGET && bus.m[0].written == 1;
        Check(ok, L"Kennt er sie nicht, entscheidet der Benutzer: " + u->m->Why());
        bus.m[0].garbled = 2;
        Check(write(*bus.Job(), Prim(5), &used, DOUBT_TARGET) == Result::Ok && !used.secondary && bus.m[0].written == 2, L"Nach seiner Zustimmung geht der Befehl an die Primäradresse");
    }
    {
        FakeBus bus{ { { 5, idA }, { 5, idB } }, {} };
        bus.m[0].data = bus.m[1].data = false;
        auto s = bus.Job();
        const bool ok = write(*s, Prim(5)) == Result::Refused && s->m->Unsure() == DOUBT_TARGET && !bus.m[0].written && !bus.m[1].written;
        Check(ok, L"Zwei Geräte bestätigen, keines liefert Daten: " + s->m->Why());
    }
    {
        // Anschluss mit echtem Zeitverhalten: Der zweite Zaehler antwortet spaet, aber noch in der erlaubten Zeit
        auto* tp = new TimedPort;
        tp->answer = [&](const Bytes& tx) -> std::vector<TimedPort::Later> {
            if (tx[1] == C_SND_NKE) return { { 5, { ACK } } };
            return { { 5, Reply(5, idA, {}) }, { 150, Reply(5, idB, {}) } };
        };
        Session s(std::unique_ptr<port::Port>(tp), 2400, 0);
        Target x;
        const bool ok = s.m->AddressForWrite(Prim(5), &x) == Result::Refused && tp->sent.size() == 2 && Has(s.m->Why(), L"mindestens zwei Geräte");
        Check(ok, L"Zweite Antwort erst nach 150 ms bei 2400 Baud: " + s.m->Why());
    }

    // ---- Eigenes Telegramm, Byte fuer Byte vorgegeben: Vorabfrage ohne SND_NKE und Auswahl, das Telegramm gilt nicht als Wiederholung
    {
        auto raw = [&cmd](Script& s, uint8_t a, uint8_t c, int accept = DOUBT_NONE) {
            Frame rx;
            const Result r = s.m->CheckRawTarget(a, (c & 0x20) != 0, accept);
            return r == Result::Ok ? s.m->Raw(MakeLong(c, a, CI_DATA_SEND, cmd), true, rx) : r;
        };
        std::wstring bad;
        for (int kind = 0; kind < 16; ++kind) {
            const bool data = !(kind & 1), blind = kind & 2, garbled = kind & 8;
            const uint8_t c = kind & 4 ? 0x53 : 0x73;
            FakeBus bus{ { { 5, idA } }, {} };
            bus.m[0].oneFcb = true;                         // merkt sich ein FCB fuer beide Richtungen: Die letzte Abfrage entscheidet
            bus.m[0].fcb[0] = c >> 5 & 1;
            bus.m[0].data = data;
            bus.m[0].garbled = garbled;
            auto s = bus.Job(2400, blind);
            Result r = raw(*s, 5, c);
            std::wstring sent = CFields(s->io.sent);
            if (!data || garbled) {
                if (r != Result::Refused || s->m->Unsure() != DOUBT_TARGET || bus.m[0].written + bus.m[0].repeated) bad += L" [nicht gefragt " + std::to_wstring(kind) + L"]";
                s = bus.Job(2400, blind);
                r = raw(*s, 5, c, DOUBT_TARGET);
                sent += L" / " + CFields(s->io.sent);
            }
            if (r != Result::Ok || bus.m[0].written != 1 || bus.m[0].repeated || Has(sent, L"40")) bad += L" [" + std::to_wstring(kind) + L": " + sent + L"]";
        }
        Check(bad.empty(), L"Eigenes Telegramm mit C 53 und 73, mit und ohne Paritätserkennung, auch nach Zustimmung: einmal ausgeführt" + bad);
        FakeBus two{ { { 5, idA }, { 5, idB } }, {} };
        auto s = two.Job();
        bool ok = raw(*s, 5, 0x73) == Result::Refused && s->m->Unsure() == DOUBT_TARGET && !two.m[0].written && !two.m[1].written;
        Check(ok && !LogHas(*s, L"SND_UD"), L"Zwei Zähler an der Adresse: erst fragen – " + s->m->Why());
        s = two.Job();
        ok = raw(*s, 9, 0x73) == Result::Refused && s->m->Unsure() == DOUBT_TARGET && Has(s->m->Why(), L"kam keine Antwort");
        Check(ok, L"Niemand antwortet: erst fragen – " + s->m->Why());
        Script ack([](const Bytes&, int) { return Bytes{ ACK }; });
        ok = raw(ack, 5, 0x73) == Result::Refused && ack.m->Unsure() == DOUBT_TARGET && Has(ack.m->Why(), L"nur eine Bestätigung (E5)");
        Check(ok, L"Nur E5 statt Daten: erst fragen – " + ack.m->Why());
        Script all(nullptr);
        Check(all.m->CheckRawTarget(255, true) == Result::Ok && all.io.sent.empty(), L"Rundruf 255: keine Vorabfrage");
        auto* tp = new TimedPort;
        tp->answer = [&](const Bytes&) -> std::vector<TimedPort::Later> { return { { 5, Reply(5, idA, {}) }, { 150, Reply(5, idB, {}) } }; };
        Session t(std::unique_ptr<port::Port>(tp), 2400, 0);
        ok = t.m->CheckRawTarget(5, true) == Result::Refused && t.m->Unsure() == DOUBT_NONE && t.m->CheckRawTarget(5, true, DOUBT_TARGET) == Result::Refused;
        Check(ok, L"Zwei Geräte nachgewiesen: auch mit Zustimmung nicht gesendet – " + t.m->Why());
    }

    // ---- Auf einen Schreibbefehl kommen Daten statt der Bestaetigung: nicht wiederholen
    {
        int writes = 0;
        Script s([&](const Bytes& tx, int) { return tx[0] == 0x68 ? ++writes, Reply(6, idB, {}) : tx[1] == C_SND_NKE ? Bytes{ ACK } : Reply(5, idA, {}); }, 3);
        const bool ok = write(s, Prim(5)) == Result::Invalid && writes == 1 && Has(s.m->Why(), L"wiederholt wird er nicht");
        Check(ok, L"Daten als Antwort auf einen Schreibbefehl: " + s.m->Why());
    }

    // ---- Baudrate aendern
    {
        FakeBus bus{ { { 7, idA } }, {} };
        bus.m[0].ackNke = false;
        auto s = bus.Job();
        Check(s->m->ChangeBaud(Prim(7), 9600) == Result::Ok && bus.m[0].baud == 9600 && s->m->Baud() == 9600, L"Baudrate ändern: Zähler, der SND_NKE nicht bestätigt");
        bool ok = true;
        for (bool obeys : { true, false }) {
            bus.m[0].selectable = false;
            bus.m[0].obeysNke = obeys;
            for (int k = 0; k < 2; ++k)
                ok = ok && bus.Job(9600)->m->ChangeBaud(Prim(7), 2400) == Result::Ok && bus.m[0].baud == 2400 && bus.Job()->m->ChangeBaud(Prim(7), 9600) == Result::Ok &&
                     bus.m[0].baud == 9600;
        }
        Check(ok, L"… und der seine Sekundäradresse nicht kennt: mehrmals hintereinander, mit und ohne Zurücksetzen des FCB");
        auto w = bus.Job(9600);
        Check(write(*w, Prim(7)) == Result::Ok && LogHas(*w, L"zeigt nur das Auslesen danach"), L"Schreiben ohne bestätigtes SND_NKE: Hinweis im Protokoll");
    }
    for (bool selectable : { true, false }) {
        // Der gefragte Zaehler bleibt bei 2400 Baud, ein anderer laeuft schon mit 9600
        FakeBus bus{ { { 1, idA }, { 2, idB, 9600 } }, {} };
        bus.m[0].keepsBaud = true;
        bus.m[0].selectable = selectable;
        auto s = bus.Job();
        const Result r = s->m->ChangeBaud(Prim(254), 9600);
        const bool ok = r == (selectable ? Result::NoReply : Result::Refused) && s->m->Baud() == 2400 && !bus.m[1].written &&
                        Has(s->m->Why(), selectable ? L"nicht übernommen" : L"schon ein anderes Gerät (87654321 JBX 01 07)");
        Check(ok, L"254, am Bus läuft ein anderer mit 9600 Baud: " + s->m->Why());
    }
    {
        FakeBus bus{ { { 0, idA }, { 0, idB, 9600 } }, {} };
        auto s = bus.Job();
        bool ok = s->m->ChangeBaud(Prim(0), 9600) == Result::Refused && s->m->Baud() == 2400 && bus.m[0].baud == 2400 && Has(s->m->Why(), L"nicht mehr trennen");
        Check(ok, L"Gleiche Primäradresse mit zwei Baudraten: " + s->m->Why());
        ok = bus.Job()->m->ChangeBaud(Sec(idA), 9600) == Result::Ok && bus.m[0].baud == 9600 && bus.Job(9600)->m->ChangeBaud(Sec(idA), 2400) == Result::Ok &&
             bus.m[0].baud == 2400 && bus.m[1].baud == 9600;
        Check(ok, L"Über die Sekundäradresse trifft es nur den einen");
    }
    {
        // Der zweite schweigt auf die Vorabfrage und antwortet erst danach
        FakeBus bus{ { { 7, idA }, { 7, idB, 9600 } }, {} };
        bus.m[0].keepsBaud = true;
        bus.m[1].deaf = 2;
        auto s = bus.Job();
        const bool ok = s->m->ChangeBaud(Prim(7), 9600) == Result::Invalid && s->m->Baud() == 2400 && Has(s->m->Why(), L"nicht übernommen") &&
                        LogHas(*s, L"antwortet ein anderer Zähler: erwartet 12345678 JBX 01 07, gelesen 87654321 JBX 01 07");
        Check(ok, L"Mit der neuen Baudrate antwortet ein anderer: gilt nicht als umgestellt – " + s->m->Why());
    }
    {
        FakeBus bus{ { { 7, idA } }, {} };
        bus.m[0].anyBaud = true;
        bool ok = true;
        for (const Target& t : { Prim(7), Prim(254), Sec(idA) }) {
            auto s = bus.Job();
            ok = ok && s->m->ChangeBaud(t, 9600) == Result::Ok && LogHas(*s, L"Es ist derselbe Zähler");
        }
        Check(ok, L"Zähler, der die Baudrate selbst erkennt: gilt nicht als zweites Gerät");
        bus.m[0].header = false;
        auto s = bus.Job();
        ok = s->m->ChangeBaud(Prim(7), 9600) == Result::Refused && s->m->Unsure() == DOUBT_BAUD;
        Check(ok && bus.Job()->m->ChangeBaud(Prim(7), 9600, DOUBT_BAUD) == Result::Ok, L"… ohne Kennung entscheidet der Benutzer: " + s->m->Why());
    }

    // ---- Anschluss, der nur eine Baudrate kann (Gateway): betrifft nur die Zaehler mit anderer Baudrate
    {
        FakeBus bus{ { { 7, idA } }, {} };
        auto s = bus.Job();
        s->io.onlyBaud = 2400;
        meters::Meter mt;
        mt.address = L"7";
        mt.baud = 9600;
        std::vector<Telegram> ts;
        int nb = 0;
        std::wstring err;
        bool ok = meters::ReadMeter(*s->m, mt, true, true, true, ts, nb, err) == Result::Invalid && Has(err, L"9600 Baud dieses Zählers");
        Check(ok, L"Zählerliste: nur dieser Zähler fällt aus – " + err);
        mt.baud = 2400;
        Check(meters::ReadMeter(*s->m, mt, true, true, true, ts, nb, err) == Result::Ok && ts.size() == 1, L"Zählerliste: der nächste wird gelesen");
        int b = 0;
        Check(FindBaud(*s->m, Prim(9), b, nullptr) == Result::NoReply && LogHas(*s, L"Nicht geprüft, weil der Anschluss sie nicht kann: 9600, 300,") && s->m->Baud() == 2400,
              L"Baudrate-Suche: prüft, was der Anschluss kann, und sagt es");
        std::vector<diag::BaudSeen> seen;
        ok = diag::BaudPresence(*s->m, seen, nullptr) == Result::Ok && seen.size() == 1 && seen[0].answered && Has(diag::PresenceFinding(seen, 2400, true).detail, L"") ;
        Check(ok, L"Baudraten am Bus: ebenso");
        bus.m[0].ackNke = false;
        Check(FindBaud(*bus.Job()->m, Prim(7), b, nullptr) == Result::NoReply && FindBaud(*bus.Job()->m, Prim(7), b, nullptr, 0, true) == Result::Ok && b == 2400,
              L"Gründliche Suche findet auch einen Zähler, der SND_NKE nicht bestätigt");
    }

    // ---- Suche: erst gestoert, dann fehlerfrei
    {
        FakeBus bus{ { { 0, idA }, { 0, idB } }, {} };
        bus.m[0].garbled = 1;
        std::vector<Found> f;
        auto add = [&f](const Found& x) { f.push_back(x); };
        // Der zweite schweigt auf die Platzhaltersuche, wird aber durch das Verzweigen gefunden
        bus.m[1].data = false;
        auto s = std::make_unique<Script>(nullptr, 1);
        s->io.answer = [&](const Bytes& tx, int) {
            if (tx[0] == 0x68 && tx[6] == CI_SELECT) bus.m[1].data = tx[10] != 0xFF;
            return bus.Answer(tx, 2400);
        };
        ScanSecondary(*s->m, L"FFFFFFFF", SecondaryAddress{}, add, nullptr);
        Check(f.size() == 2 && FoundAddress(f[0]) == idA && FoundAddress(f[1]) == idB, L"Sekundärsuche: erst gestört, dann fehlerfrei – sucht weiter und findet beide");
        f.clear();
        FakeBus one{ { { 3, idA } }, {} };
        one.m[0].garbled = 1;
        auto p = std::make_unique<Script>(nullptr, 1);
        p->io.answer = [&](const Bytes& tx, int) { return one.Answer(tx, 2400); };
        ScanPrimary(*p->m, 3, 3, true, add, nullptr);
        Check(f.size() == 1 && !f[0].ambiguous && Has(f[0].note, L"erst nach einer gestörten Antwort"), L"Primärsuche: Hinweis bei gestörter Antwort – " + (f.empty() ? L"-" : f[0].note));
    }
}

void TestLine()
{
    // ---- Fehlersuche (Simulator mit nachgestellten Fehlerbildern): Leitung, Pegel 0, andere Zentrale
    {
        using port::SimFault;
        std::vector<diag::Finding> f;
        auto add = [&f](const diag::Finding& x) { f.push_back(x); };
        Session s(L"SIM", 2400, 1);
        port::SetSimulatorFault(SimFault::None);
        diag::LineStats ls;
        Check(diag::LineTest(*s.m, 600, ls, nullptr) == Result::Ok && diag::Judge(ls) == diag::LineVerdict::Quiet, L"Leitungstest: ruhig");
        port::SetSimulatorFault(SimFault::Noise);
        bool noisy = diag::LineTest(*s.m, 2500, ls, nullptr) == Result::Ok && diag::Judge(ls) == diag::LineVerdict::Noise && ls.bytes > 0;
        Check(noisy, L"Leitungstest: Störimpulse erkannt (" + std::to_wstring(ls.bytes) + L" Zeichen)");
        port::SetSimulatorFault(SimFault::Short);
        bool low = diag::LineTest(*s.m, 600, ls, nullptr) == Result::Ok && diag::Judge(ls) == diag::LineVerdict::Low && ls.lowMs >= 400 && ls.lowAtEnd;
        Check(low, L"Leitungstest: Pegel 0 erkannt (" + std::to_wstring(ls.lowMs) + L" von " + std::to_wstring(ls.ms) + L" ms)");
        const diag::Finding lf = diag::LineFinding(ls, true);
        Check(lf.level == diag::Level::Error && lf.result.find(L"Kurzschluss") == std::wstring::npos &&
                  lf.detail.find(L"Kurzschluss, Überlast und Zähler scheiden aus") != std::wstring::npos,
              L"Leitungstest: Pegel 0 ohne Vermutung, mit Eingrenzung");
        Check(diag::Assistant(*s.m, Prim(1), 2400, add, nullptr) == Result::Ok && f.size() == 2 && f.back().level == diag::Level::Error,
              L"Assistent: Pegel 0 beendet die Prüfung");
        {
            // Nullbytes statt einer Antwort sind keine (gestoerte) Antwort: kein erfundenes Geraet, keine Vermutung
            diag::Quality ql;
            Check(diag::QualityTest(*s.m, Prim(1), 5, ql, nullptr) == Result::Ok && ql.fault[(int)Fault::Low] == 5 && ql.ok == 0,
                  L"Verbindungstest: Pegel 0 statt Antwort erkannt");
            const diag::Finding qf = diag::QualityFinding(Prim(1), ql, true);
            Check(qf.level == diag::Level::Error && qf.detail.find(L"gestört") == std::wstring::npos &&
                      qf.detail.find(L"nur Nullbytes") != std::wstring::npos && qf.detail.find(L"scheiden aus") != std::wstring::npos,
                  L"Verbindungstest: Pegel 0 ohne „gestört“, mit Eingrenzung");
            std::vector<diag::BaudSeen> seen;
            Check(diag::BaudPresence(*s.m, seen, nullptr) == Result::Ok && seen.size() == 8 &&
                      std::all_of(seen.begin(), seen.end(), [](const diag::BaudSeen& x) { return x.low && !x.answered; }),
                  L"Baudraten am Bus: Pegel 0 ist keine Antwort");
            const diag::Finding pf = diag::PresenceFinding(seen, 2400, true);
            Check(pf.level == diag::Level::Error && pf.fix == diag::Fix::None && pf.result == L"Pegel 0 statt Antwort bei jeder Baudrate" &&
                      pf.detail.find(L"verschiedenen Baudraten") == std::wstring::npos,
                  L"Baudraten am Bus: meldet Pegel 0 statt Geräten");
            std::vector<Found> sf;
            Check(ScanPrimary(*s.m, 0, 5, true, [&](const Found& x) { sf.push_back(x); }, nullptr) == Result::Ok && sf.empty(),
                  L"Primärsuche bei Pegel 0: keine erfundenen Geräte");
            Check(ScanSecondary(*s.m, L"FFFFFFFF", SecondaryAddress{}, [&](const Found& x) { sf.push_back(x); }, nullptr) == Result::Ok && sf.empty(),
                  L"Sekundärsuche bei Pegel 0: endet sofort ohne Treffer");
        }

        {
            diag::LineStats cs;
            Bytes b = { 0x00, 0xFF, 0x10, 0x5B, 0x01, 0x5C, 0x16, 0x37 };
            const Bytes rsp = MakeLong(0x08, 1, 0x72, { 0x78, 0x56, 0x34, 0x12, 0x93, 0x15, 0x01, 0x07, 0x00, 0x00, 0x00, 0x00 });
            b.insert(b.end(), rsp.begin(), rsp.end());
            b.push_back(0x68);                                  // abgebrochener Anfang
            diag::CountFrames(b.data(), b.size(), cs);
            Check(cs.requests == 1 && cs.replies == 1 && cs.frameBytes == 5 + (int)rsp.size() && cs.firstFrame == L"10 5B 01 5C 16",
                  L"Telegrammsuche: Anfrage und Antwort zwischen Störzeichen gefunden");
        }
        port::SetSimulatorFault(SimFault::OtherMaster);
        bool traffic = diag::LineTest(*s.m, 1500, ls, nullptr) == Result::Ok && diag::Judge(ls) == diag::LineVerdict::Traffic && ls.replies >= 1 &&
                       ls.requests == 0;
        Check(traffic, L"Leitungstest: Antworten ohne Anfrage erkannt (" + std::to_wstring(ls.replies) + L")");
        f.clear();
        Check(diag::Assistant(*s.m, Prim(1), 2400, add, nullptr) == Result::Ok && f.size() > 2 && f[0].level == diag::Level::Warn &&
                  f[0].result.find(L"ohne dass MBusConfBox fragt") != std::wstring::npos,
              L"Assistent: meldet die andere Zentrale und prüft weiter");
        port::SetSimulatorFault(SimFault::None);
    }
}

void TestDiag()
{
    // ---- Fehlersuche: Verbindungstest, Baudraten, Assistent
    {
        using port::SimFault;
        std::vector<diag::Finding> f;
        auto add = [&f](const diag::Finding& x) { f.push_back(x); };
        auto has = [&f](diag::Fix fix) {
            for (const auto& x : f)
                if (x.fix == fix) return &x;
            return (const diag::Finding*)nullptr;
        };
        Session s(L"SIM", 2400, 1);
        port::SetSimulatorFault(SimFault::None);
        diag::Quality q;
        Check(diag::QualityTest(*s.m, Prim(1), 20, q, nullptr) == Result::Ok && q.ok == 20 && q.replyN == 20 &&
                  diag::QualityFinding(Prim(1), q, true).level == diag::Level::Ok,
              L"Verbindungstest Zähler 1: 20 von 20 fehlerfrei");
        s.m->ResetCounters(2400);
        std::vector<Telegram> ts;
        s.m->ReadAll(Prim(1), true, true, ts);
        Check(s.m->GetCounters().attempts == 2 && s.m->GetCounters().ok == 2 && s.m->GetCounters().replyN == 2, L"Statistik zählt jeden Versuch");

        port::SetSimulatorFault(SimFault::Loose);
        bool loose = diag::QualityTest(*s.m, Prim(4), 40, q, nullptr) == Result::Ok && q.ok > 10 && q.ok < 40 && q.fault[(int)Fault::NoReply] > 0 &&
                     diag::QualityFinding(Prim(4), q, true).level == diag::Level::Warn;
        Check(loose, L"Wackelkontakt an Zähler 4: " + std::to_wstring(q.ok) + L" von 40 fehlerfrei");

        port::SetSimulatorFault(SimFault::Slow);
        Check(diag::QualityTest(*s.m, Prim(2), 4, q, nullptr) == Result::Ok && q.ok == 4 && q.replyMin >= 200 &&
                  diag::QualityFinding(Prim(2), q, true).result.find(L"langsam") != std::wstring::npos,
              L"Langsamer Zähler 2 erkannt");

        port::SetSimulatorFault(SimFault::WrongBaud);
        f.clear();
        Check(diag::Assistant(*s.m, Prim(3), 2400, add, nullptr) == Result::Ok && has(diag::Fix::MeterBaud) && has(diag::Fix::MeterBaud)->from == 300 &&
                  has(diag::Fix::MeterBaud)->baud == 2400 && s.m->Baud() == 2400,
              L"Assistent: Zähler 3 antwortet mit 300 statt 2400 Baud");
        std::vector<diag::BaudSeen> seen;
        Check(diag::BaudPresence(*s.m, seen, nullptr) == Result::Ok && seen.size() == 8 && s.m->Baud() == 2400, L"Baudraten am Bus: alle 8 geprüft");
        int answered = 0;
        bool at300 = false, at2400 = false;
        for (auto& b : seen)
            if (b.answered) ++answered, at300 |= b.baud == 300, at2400 |= b.baud == 2400;
        diag::Finding pf = diag::PresenceFinding(seen, 2400, true);
        Check(answered == 2 && at300 && at2400 && pf.level == diag::Level::Warn && pf.fix == diag::Fix::ScanPrimary && pf.baud == 300,
              L"Baudraten am Bus: 2400 und 300 Baud");
        s.m->SetBaud(300);
        Check(s.m->ChangeBaud(Prim(3), 2400) == Result::Ok, L"Abhilfe: Zähler 3 auf 2400 Baud");
        port::SetSimulatorFault(SimFault::None);

        f.clear();
        Check(diag::Assistant(*s.m, Prim(1), 2400, add, nullptr) == Result::Ok && f.back().level == diag::Level::Ok && has(diag::Fix::UseAddress) &&
                  has(diag::Fix::UseAddress)->text == L"10203040 JBX 01 04",
              L"Assistent: Zähler 1 in Ordnung, Sekundäradresse 10203040 JBX 01 04");
        f.clear();
        Check(diag::Assistant(*s.m, Prim(9), 2400, add, nullptr) == Result::Ok && has(diag::Fix::ScanPrimary) && f.back().level != diag::Level::Ok,
              L"Assistent: Adresse 9 frei, mehrere Geräte am Bus");

        port::SetSimulatorFault(SimFault::Single);
        f.clear();
        Check(diag::Assistant(*s.m, Prim(1), 2400, add, nullptr) == Result::Ok && has(diag::Fix::PrimaryAddr) && has(diag::Fix::PrimaryAddr)->from == 2 &&
                  has(diag::Fix::PrimaryAddr)->value == 1,
              L"Assistent: einzelner Zähler hat Adresse 2 statt 1");
        port::SetSimulatorFault(SimFault::None);

        // doppelte Primaeradresse 1: Zaehler 12345602 (bisher Adresse 0) bekommt Adresse 1
        Check(s.m->Address(Sec(L"12345602")) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetPrimary(1)) == Result::Ok, L"Zweiter Zähler an Adresse 1");
        f.clear();
        // ohne Beweis (zweites vollstaendiges Telegramm) keine Behauptung, sondern der Versuch, der entscheidet
        Check(diag::Assistant(*s.m, Prim(1), 2400, add, nullptr) == Result::Ok && f.back().level == diag::Level::Error &&
                  f.back().fix == diag::Fix::ScanSecondary && f.back().result.find(L"Bestätigung sauber") != std::wstring::npos &&
                  f.back().detail.find(L"mehr als einen Zähler mit Primäradresse 1, ist sie doppelt vergeben") != std::wstring::npos,
              L"Assistent: doppelte Primäradresse 1 – Suche entscheidet");
        Check(s.m->Address(Sec(L"12345602")) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetPrimary(0)) == Result::Ok, L"Zweiter Zähler zurück an 0");

        f.clear();
        Check(diag::Assistant(*s.m, Sec(L"10203040 REL 01 04"), 2400, add, nullptr) == Result::Ok && has(diag::Fix::UseAddress) &&
                  has(diag::Fix::UseAddress)->text == L"10203040 JBX 01 04" && f.back().level == diag::Level::Error,
              L"Assistent: Sekundäradresse mit falschem Hersteller");
        f.clear();
        Check(diag::Assistant(*s.m, Sec(L"99999999"), 2400, add, nullptr) == Result::Ok && has(diag::Fix::ScanSecondary), L"Assistent: unbekannte Kennnummer");
    }
}

void TestCompare()
{
    // ---- Vergleich der Baudraten: Der Zaehler steht danach wieder auf der alten, auch wenn unterwegs der Anschluss ausfaellt
    {
        // lange Leitung: Zaehler 1 steht auf 9600 Baud und antwortet dort oft gestoert
        port::SetSimulatorFault(port::SimFault::LongLine);
        Session s(L"SIM", 9600, 3);
        std::vector<diag::Finding> f;
        Result r = diag::QualityCompare(*s.m, Prim(1), 30, [&f](const diag::Finding& x) { f.push_back(x); }, nullptr);
        bool rec = r == Result::Ok && !f.empty() && f.back().fix == diag::Fix::MeterBaud && f.back().baud == 2400 && f.back().from == 9600 &&
                   f.back().result.find(L"nicht verglichen") == std::wstring::npos;
        Check(rec, L"Baudraten-Vergleich empfiehlt 2400 Baud: " + (f.empty() ? L"-" : f.back().result));
        Check(s.m->Baud() == 9600 && s.m->SndNke(1) == Result::Ok, L"Zähler 1 steht nach dem Vergleich wieder auf 9600 Baud");
        port::SetSimulatorFault(port::SimFault::None);
        Session s2(L"SIM", 2400, 1);
        Check(s2.m->SndNke(1) == Result::Ok, L"Fehlerbild aus: Zähler 1 wieder auf 2400 Baud");
    }
    std::vector<diag::Finding> f;
    auto add = [&f](const diag::Finding& x) { f.push_back(x); };
    auto text = [&f] { return f.empty() ? std::wstring(L"-") : f.back().check + L": " + f.back().result; };
    auto at = [](int baud) {
        Session s(L"SIM", baud, 0);
        return s.m->SndNke(1) == Result::Ok;
    };
    auto flaky = [](Session*& s, std::function<bool(int, const Bytes&)> fail) {
        auto p = std::make_unique<FlakyPort>();
        p->fail = std::move(fail);
        s = new Session(std::move(p), 2400, 1);
        return std::unique_ptr<Session>(s);
    };
    Session* s = nullptr;
    // moved: Der Zaehler hat den Befehl fuer 300 Baud bekommen
    auto moves = [](bool& moved, const Bytes& tx) { return moved = moved || (tx[0] == 0x68 && tx[6] == BaudCI(300)); };
    {
        int n = 0;
        bool moved = false;
        auto own = flaky(s, [&](int baud, const Bytes& tx) { return moves(moved, tx) && baud == 300 && tx[0] == 0x10 && tx[1] != C_SND_NKE && ++n == 3; });
        const Result r = diag::QualityCompare(*s->m, Prim(1), 6, add, nullptr);
        Check(r == Result::PortError && n >= 3 && !f.empty() && Has(f.back().result, L"Fehler an der Schnittstelle bei 300 Baud") &&
                  Has(f.back().detail, L"steht wieder auf 2400 Baud") && at(2400),
              L"Einmaliger Sendefehler bei 300 Baud: Zähler zurückgestellt, Ergebnis gemeldet – " + text());
    }
    f.clear();
    {
        int n = 0;
        auto own = flaky(s, [&n](int baud, const Bytes&) { return baud == 300 && !n++; });
        const Result r = diag::QualityCompare(*s->m, Prim(1), 6, add, nullptr);
        Check(r == Result::PortError && !f.empty() && Has(f.back().detail, L"noch nicht umgestellt") && s->m->Baud() == 2400 && at(2400),
              L"Sendefehler vor dem Umstellen: Zähler unberührt – " + text());
    }
    f.clear();
    {
        bool dead = false, moved = false;
        auto own = flaky(s, [&](int baud, const Bytes& tx) { return dead = dead || (moves(moved, tx) && baud == 300 && tx[0] == 0x10 && tx[1] != C_SND_NKE); });
        const Result r = diag::QualityCompare(*s->m, Prim(1), 6, add, nullptr);
        Check(r == Result::PortError && !f.empty() && f.back().level == diag::Level::Error && Has(f.back().check, L"Zurückstellen auf 2400 Baud") &&
                  Has(f.back().result, L"2400 oder 300 Baud") && !at(2400) && at(300),
              L"Anschluss bleibt weg: beide möglichen Baudraten genannt – " + text());
        Session fix(L"SIM", 300);
        Check(fix.m->ChangeBaud(Prim(1), 2400) == Result::Ok && at(2400), L"Zähler 1 wieder auf 2400 Baud");
    }
    f.clear();
    {
        int n = 0;
        auto own = flaky(s, [&n, &s](int baud, const Bytes&) {
            if (baud == 300 && ++n == 4) s->cancel = true;
            return false;
        });
        const Result r = diag::QualityCompare(*s->m, Prim(1), 6, add, nullptr);
        Check(r == Result::Cancelled && at(2400), L"Abbruch während des Tests mit 300 Baud: Zähler zurückgestellt");
    }
    f.clear();
    {
        Session one(L"SIM", 2400, 1);
        const Result r = diag::QualityCompare(*one.m, Prim(1), 6, add, nullptr);
        Check(r == Result::Ok && f.size() == 4 && one.m->Baud() == 2400 && at(2400), L"Vergleich ohne Störung: drei Baudraten und eine Empfehlung – " + text());
        f.clear();
        one.log.clear();
        // Adresse mit zwei Zaehlern: nichts umstellen
        const Result r2 = diag::QualityCompare(*one.m, Prim(0), 4, add, nullptr);
        Check(r2 == Result::Ok && Has(f.back().result, L"übersprungen") && !LogHas(one, L"vorübergehend"), L"Adresse mit zwei Zählern: " + text());
    }
    f.clear();
    {
        // Mit 300 Baud antwortet unter 254 nur Zaehler 3; mit 2400 hoeren alle anderen
        port::SetSimulatorFault(port::SimFault::WrongBaud);
        Session w(L"SIM", 300, 1);
        const Result r = diag::QualityCompare(*w.m, Prim(254), 4, add, nullptr);
        bool ok = r == Result::Ok && !f.empty() && f.back().level == diag::Level::Ok && w.m->Baud() == 300 && w.m->SndNke(3) == Result::Ok && w.m->SndNke(1) == Result::NoReply;
        Check(ok && w.m->SetBaud(2400) && w.m->SndNke(1) == Result::Ok && w.m->SndNke(2) == Result::Ok && w.m->SndNke(13) == Result::Ok && w.m->SndNke(3) == Result::NoReply,
              L"Vergleich über 254: Die Zähler mit 2400 Baud bleiben, wie sie sind – " + text());
        port::SetSimulatorFault(port::SimFault::None);
    }
    const wchar_t *idA = L"12345678 JBX 01 07", *idB = L"87654321 JBX 01 07";
    f.clear();
    {
        FakeBus bus{ { { 0, idA }, { 0, idB, 9600 } }, {} };
        auto p = bus.Job();
        const Result r = diag::QualityCompare(*p->m, Prim(0), 4, add, nullptr);
        Check(r == Result::Ok && bus.m[0].baud == 2400 && bus.m[1].baud == 9600 && !bus.m[1].written && Has(f.back().result, L"9600 Baud: nicht verglichen") &&
                  Has(f.back().result, L"300 Baud: 100 %"),
              L"Gleiche Adresse mit 9600 Baud: diese Baudrate bleibt aus – " + text());
    }
    for (int lost : { 0, 4800 }) {
        // Der Befehl fuer 300 Baud bringt den Zaehler durcheinander: Er ist stumm bzw. antwortet mit 4800. Mit 1200 hoert unter seiner Adresse ein anderer
        FakeBus bus{ { { 7, idA }, { 7, idB, 1200 } }, {} };
        auto p = bus.Job();
        p->io.answer = [&bus, lost, q = p.get()](const Bytes& tx, int) {
            const Bytes b = bus.Answer(tx, q->io.Baud());
            if (bus.m[0].baud == 300) bus.m[0].baud = lost;
            return b;
        };
        f.clear();
        const Result r = diag::QualityCompare(*p->m, Prim(7), 4, add, nullptr);
        const bool ok = lost ? r == Result::Ok && bus.m[0].baud == 2400 && Has(f.back().result, L"300 Baud: nicht verglichen")
                             : r == Result::NoReply && Has(f.back().check, L"Zurückstellen auf 2400 Baud");
        Check(ok && bus.m[1].baud == 1200 && !bus.m[1].written && p->m->Baud() == 2400,
              std::wstring(lost ? L"Zähler antwortet danach mit 4800 Baud: an der Kennung erkannt und zurückgestellt – " : L"Zähler danach stumm: ein anderer unter seiner Adresse bleibt unberührt – ") + text());
    }
    f.clear();
    for (int kind = 0; kind < 3; ++kind) {
        // bestaetigt SND_NKE nicht; kennt dazu seine Sekundaeradresse nicht; erkennt die Baudrate selbst
        FakeBus bus{ { { 7, idA } }, {} };
        bus.m[0].ackNke = kind == 2;
        bus.m[0].selectable = kind != 1;
        bus.m[0].anyBaud = kind == 2;
        f.clear();
        const Result r = diag::QualityCompare(*bus.Job()->m, Prim(7), 4, add, nullptr);
        Check(r == Result::Ok && bus.m[0].baud == 2400 && f.size() == (kind ? 4u : 5u) && !Has(f.back().result, L"nicht verglichen"),
              std::wstring(kind == 0 ? L"Vergleich, Zähler ohne Bestätigung auf SND_NKE" : kind == 1 ? L"Vergleich, dazu ohne Sekundäradresse" : L"Vergleich, Zähler mit eigener Baudratenerkennung") +
                  L": gemessen und zurückgestellt – " + text());
    }
    f.clear();
    {
        // gestoerte Antworten, keine Sekundaeradresse: erst auf Wunsch des Benutzers
        FakeBus bus{ { { 7, idA } }, {} };
        bus.m[0].selectable = false;
        int n = 0;
        auto job = [&] {
            auto p = bus.Job();
            p->io.answer = [&, q = p.get()](const Bytes& tx, int) {
                Bytes b = bus.Answer(tx, q->io.Baud());
                if (q->io.Baud() == 2400 && b.size() > 1 && ++n % 2) b[b.size() - 2] ^= 0x10;        // jede zweite Datenantwort
                return b;
            };
            return p;
        };
        Result r = diag::QualityCompare(*job()->m, Prim(7), 10, add, nullptr);
        const diag::Finding ask = f.empty() ? diag::Finding{} : f.back();
        Check(r == Result::Ok && ask.fix == diag::Fix::CompareAnyway && ask.accept == DOUBT_TARGET && ask.value == 10 && ask.baud == 2400 && !bus.m[0].written,
              L"Vergleich auf gestörter Leitung ohne Sekundäradresse: fragt erst – " + ask.detail);
        f.clear();
        r = diag::QualityCompare(*job()->m, ask.target, ask.value, add, nullptr, ask.accept);
        Check(r == Result::Ok && bus.m[0].baud == 2400 && f.back().fix == diag::Fix::MeterBaud, L"… und läuft nach der Zustimmung – " + text());
    }
}

void TestRadio()
{
    // ---- AES, CMAC und Pruefsumme der Funk-Sicherungsschicht (Pruefwerte aus FIPS-197, SP 800-38A, RFC 4493)
    {
        auto hex = [](const wchar_t* h) {
            Bytes b;
            ParseHex(h, b);
            return b;
        };
        aes::Key k;
        Check(aes::ParseKey(L"00:01:02:03 04-05-06-07 08090A0B0C0D0E0F", k) && aes::KeyText(k) == L"000102030405060708090A0B0C0D0E0F",
              L"AES-Schlüssel mit Trennzeichen lesen");
        Check(!aes::ParseKey(L"0001020304", k), L"AES-Schlüssel zu kurz abgelehnt");
        aes::ParseKey(L"000102030405060708090A0B0C0D0E0F", k);
        Bytes pt = hex(L"00112233445566778899AABBCCDDEEFF"), ct(16), back(16);
        Check(aes::EncryptBlock(k, pt.data(), ct.data()) && ct == hex(L"69C4E0D86A7B0430D8CDB78070B4C55A"), L"AES-128 (FIPS-197)");
        Check(aes::DecryptBlock(k, ct.data(), back.data()) && back == pt, L"AES-128 rückwärts");
        aes::ParseKey(L"2B7E151628AED2A6ABF7158809CF4F3C", k);
        Bytes iv = hex(L"000102030405060708090A0B0C0D0E0F");
        pt = hex(L"6BC1BEE22E409F96E93D7E117393172A");
        Check(aes::CbcEncrypt(k, iv.data(), pt.data(), 16, ct.data()) && ct == hex(L"7649ABAC8119B246CEE98E9B12E9197D"), L"AES-CBC (SP 800-38A)");
        Check(aes::CbcDecrypt(k, iv.data(), ct.data(), 16, back.data()) && back == pt, L"AES-CBC rückwärts");
        uint8_t mac[16];
        Check(aes::Cmac(k, nullptr, 0, mac) && Bytes(mac, mac + 16) == hex(L"BB1D6929E95937287FA37D129B756746"), L"AES-CMAC, leere Nachricht (RFC 4493)");
        Check(aes::Cmac(k, pt.data(), 16, mac) && Bytes(mac, mac + 16) == hex(L"070A16B46B4D4144F79BDD9DD04A287C"), L"AES-CMAC, 16 Byte (RFC 4493)");
        const char* nine = "123456789";
        Check(wmbus::Crc16((const uint8_t*)nine, 9) == 0xC2B7, L"CRC der Funk-Sicherungsschicht (Prüfwert C2B7)");
    }

    // ---- Funktelegramme entschluesseln und auswerten
    {
        auto hex = [](const wchar_t* h) {
            Bytes b;
            ParseHex(h, b);
            return b;
        };
        auto key = [](const wchar_t* t) {
            aes::Key k;
            aes::ParseKey(t, k);
            return k;
        };
        auto rec = [](const wmbus::Info& i, const wchar_t* name, uint64_t storage = 0) -> const Record* {
            for (const Record& r : i.tele.records)
                if (r.name == name && r.storage == storage && r.function == 0) return &r;
            return nullptr;
        };
        const aes::Key kam = key(L"28F64A24988064A079AA2C807D6102AE");
        const Bytes full = hex(L"2A442D2C998734761B168D2091D37CAC21E1D68CDAFFCD3DC452BD802913FF7B1706CA9E355D6C2701CC24");
        const Bytes compact = hex(L"23442D2C998734761B168D20983081B2227A6FA1F10E1B79B5EB4B17E81F930E937EE06C");
        wmbus::Decoder dec;
        wmbus::Info i = dec.Decode(compact, &kam, true);
        Check(i.ok && !i.decoded && i.compact && i.crypt == wmbus::Crypt::Decrypted, L"Kompakttelegramm ohne bekannten Aufbau: Hinweis – " + i.note);
        i = dec.Decode(full, nullptr, true);
        Check(i.ok && i.ell && i.crypt == wmbus::Crypt::NoKey && !i.decoded, L"ELL-verschlüsselt ohne Schlüssel erkannt");
        aes::Key wrong = key(L"28F64A24988064A079AA2C807D6102AF");
        i = dec.Decode(full, &wrong, true);
        Check(i.crypt == wmbus::Crypt::WrongKey, L"Falscher Schlüssel erkannt (Prüfsumme der Nutzdaten)");
        i = dec.Decode(full, &kam, true);
        const Record* v = rec(i, L"Volumen");
        const Record* t = rec(i, L"Volumen", 1);
        Check(i.decoded && i.crypt == wmbus::Crypt::Decrypted && i.idText == L"76348799" && ManufacturerString(i.man) == L"KAM" && v &&
                  v->value == L"6,408" && t && t->value == L"6,408",
              L"Kamstrup (ELL, AES-CTR): Stand " + (v ? v->value : L"-") + L" m³, Stichtag " + (t ? t->value : L"-"));
        i = dec.Decode(compact, &kam, true);
        v = rec(i, L"Volumen");
        Check(i.decoded && i.compact && v && v->value == L"6,409", L"Kompakttelegramm mit gemerktem Aufbau: " + (v ? v->value : L"-") + L" m³");

        {
            // Klartext-Einheit mit Faktor, erst vollstaendig, dann kompakt
            const Bytes head{ 0x44, 0x2D, 0x2C, 0x78, 0x56, 0x34, 0x12, 0x01, 0x07 }, form{ 0x02, 0xFC, 0x03, 0x48, 0x52, 0x25, 0x74, 0x0C, 0x06 };
            auto frame = [&head](Bytes tail) {
                Bytes b{ (uint8_t)(head.size() + tail.size()) };
                b.insert(b.end(), head.begin(), head.end());
                b.insert(b.end(), tail.begin(), tail.end());
                return b;
            };
            const uint16_t fs = wmbus::Crc16(form.data(), form.size());
            const wmbus::Info a = dec.Decode(frame({ 0x78, 0x02, 0xFC, 0x03, 0x48, 0x52, 0x25, 0x74, 0xD4, 0x11, 0x0C, 0x06, 0x42, 0x00, 0x00, 0x00 }), nullptr, true);
            const wmbus::Info c = dec.Decode(frame({ 0x79, (uint8_t)fs, (uint8_t)(fs >> 8), 0, 0, 0xD5, 0x11, 0x43, 0x00, 0x00, 0x00 }), nullptr, true);
            const std::vector<Record>&ra = a.tele.records, &rc = c.tele.records;
            Check(a.decoded && ra.size() == 2 && ra[0].value == L"45,64" && ra[1].value == L"42" && c.decoded && rc.size() == 2 && rc[0].value == L"45,65" && rc[1].value == L"43",
                  L"Funk: Klartext-Einheit auch im Kompakttelegramm – " + (rc.empty() ? c.note : rc[0].value + L" " + rc[0].name));
        }
        i = dec.Decode(hex(L"2044AE4C0621050038377216711119AE4C0B076C0000000413B1F30200023B0000"), nullptr, true);
        v = rec(i, L"Volumen");
        Check(i.decoded && i.crypt == wmbus::Crypt::None && i.idText == L"19117116" && v && v->value == L"193,457",
              L"Unverschlüsselt (langer TPL-Kopf): " + (v ? v->value : L"-") + L" m³");

        Bytes apator = hex(L"6E4401068888888805077A85006085BC2630713819512EB4CD87FBA554FB43F67CF9654A68EE8E194088160DF752E716238292E8AF1AC2"
                           L"0986202EE561D743602466915E42F1105D9C6782A54504E4F099E65A7656B930C73A30775122D2FDF074B5035CFAA7E0050BF32FAAE03A77");
        aes::Key zero{};
        i = dec.Decode(apator, &zero, true);
        Check(i.mode == 5 && i.crypt == wmbus::Crypt::Decrypted && i.encBytes == 96, L"Apator (Modus 5, Schlüssel 0): entschlüsselt");

        // Telegramme des Funk-Simulators: Modus 5 und Modus 7 mit eigenen Schluesseln
        std::vector<Bytes> sim = wmbus::SimTelegrams();
        const auto& meters = wmbus::SimMeters();
        int okCount = 0;
        for (const Bytes& f : sim) {
            wmbus::Info x = dec.Decode(f, nullptr, true);
            const wmbus::KeyEntry* ke = nullptr;
            std::vector<wmbus::KeyEntry> keys;
            for (const auto& m : meters) keys.push_back({ m.id, m.man, m.key, m.what });
            ke = wmbus::FindKey(keys, x.idText, ManufacturerString(x.man));
            aes::Key kk;
            const bool have = ke && aes::ParseKey(ke->key, kk);
            x = dec.Decode(f, have ? &kk : nullptr, true);
            if (x.decoded && x.tele.error.empty() && (x.crypt == wmbus::Crypt::Decrypted || x.crypt == wmbus::Crypt::None)) ++okCount;
            if (x.mode == 5 && x.idText == L"64646464") {
                const Record* vv = rec(x, L"Volumen");
                Check(x.crypt == wmbus::Crypt::Decrypted && vv && vv->value == L"1,174", L"Modus 5 (AES-CBC) hin und zurück: " + (vv ? vv->value : L"-") + L" m³");
            }
            if (x.mode == 7) {
                const Record* vv = rec(x, L"Volumen");
                Check(x.afl && x.crypt == wmbus::Crypt::Decrypted && vv && vv->value == L"3,456",
                      L"Modus 7 (abgeleiteter Schlüssel, AFL) hin und zurück: " + (vv ? vv->value : L"-") + L" m³");
            }
        }
        Check(okCount == (int)sim.size(), L"Alle Telegramme des Funk-Simulators lesbar (" + std::to_wstring(okCount) + L"/" + std::to_wstring(sim.size()) + L")");

        // Pruefsummen Format A und B
        for (const Bytes& f : sim) {
            Bytes a = wmbus::AddCrcA(f), b = wmbus::AddCrcB(f), plain = f;
            wmbus::Crc ka, kb, kn;
            bool okA = wmbus::StripCrc(a, ka) && ka == wmbus::Crc::FormatA && a == f;
            bool okB = wmbus::StripCrc(b, kb) && kb == wmbus::Crc::FormatB && b == f;
            bool okN = wmbus::StripCrc(plain, kn) && plain == f;
            if (!okA || !okB || !okN) {
                Check(false, L"Prüfsummen Format A/B: " + HexString(f));
                break;
            }
            if (&f == &sim.back()) Check(true, L"Prüfsummen Format A und B einfügen und wieder entfernen");
        }
        Bytes bad = wmbus::AddCrcA(sim[1]);
        bad[5] ^= 1;
        wmbus::Crc kb;
        Check(!wmbus::StripCrc(bad, kb), L"Gekipptes Bit: Prüfsumme falsch erkannt");

        // Schluesselliste
        wchar_t tmp[MAX_PATH], file[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        GetTempFileNameW(tmp, L"mbk", 0, file);
        std::vector<wmbus::KeyEntry> keys = { { L"76348799", L"KAM", L"28F64A24988064A079AA2C807D6102AE", L"Küche; Wasser" } }, back;
        Check(wmbus::SaveKeys(file, keys) && wmbus::LoadKeys(file, back) && back.size() == 1 && back[0].name == L"Küche; Wasser" &&
                  wmbus::FindKey(back, L"76348799", L"KAM") && !wmbus::FindKey(back, L"76348799", L"JBX"),
              L"Schlüsselliste speichern und lesen");
        DeleteFileW(file);
    }

    // ---- USB-Funksticks (gegen den Funk-Simulator)
    for (int st = 0; st < (int)wmbus::StickType::Count; ++st) {
        const auto type = (wmbus::StickType)st;
        auto port = wmbus::CreateRadioSimulator(type, 40);
        std::wstring err, info;
        port->Open(wmbus::StickBaud(type), err);
        auto stick = wmbus::CreateStick(type, *port, true);
        bool started = stick->Start(wmbus::LinkMode::C1T1, info, err);
        std::vector<wmbus::Received> got;
        const DWORD t0 = GetTickCount();
        while (started && got.size() < 6 && GetTickCount() - t0 < 4000) {
            std::vector<wmbus::Received> r;
            if (!stick->Poll(r, 100)) break;
            got.insert(got.end(), r.begin(), r.end());
        }
        std::vector<Bytes> sim = wmbus::SimTelegrams();
        bool same = got.size() >= 6;
        for (size_t k = 0; same && k < 6; ++k) same = got[k].frame == sim[k] && got[k].haveRssi && got[k].rssi < 0 && got[k].rssi > -120;
        Check(started && same, wmbus::StickName(type) + L": Empfang eingestellt (" + info + L"), " + std::to_wstring(got.size()) +
                                   L" Telegramme unverändert mit RSSI" + (err.empty() ? L"" : L" – " + err));
        port->Close();
    }

    // ---- Pruefsummen der Sicherungsschicht: jede Laenge, auch solche, die es nach der Norm nicht gibt
    {
        auto frame = [](size_t n) {
            Bytes f(n);
            for (size_t k = 0; k < n; ++k) f[k] = (uint8_t)(k * 37 + n * 11 + 5);
            f[0] = (uint8_t)(n - 1);
            return f;
        };
        bool same = true;
        for (size_t n = 1; n <= 256; ++n) {
            const Bytes f = frame(n);
            Bytes g = f;
            wmbus::Crc k;
            const bool r = wmbus::StripCrc(g, k);
            same = same && r && k == wmbus::Crc::None && g == f;
        }
        Check(same, L"Telegramme ohne Prüfsumme, 1 bis 256 Byte: unverändert, auch 129 und 130");
        size_t a = 0, b = 0, bad = 0;
        for (size_t n = 11; n <= 256; ++n) {
            const Bytes f = frame(n);
            wmbus::Crc k;
            Bytes g = wmbus::AddCrcA(f);
            if (wmbus::StripCrc(g, k) && k == wmbus::Crc::FormatA && g == f) ++a;
            else ++bad;
            if (n + (n > 126 ? 4 : 2) > 256) continue;                // Format B zaehlt die Pruefsummen im Laengenfeld mit
            g = wmbus::AddCrcB(f);
            if (wmbus::StripCrc(g, k) && k == wmbus::Crc::FormatB && g == f) ++b;
            else ++bad;
        }
        Check(!bad && a == 246 && b == 242, L"Prüfsummen einfügen und entfernen: Format A " + std::to_wstring(a) + L", Format B " + std::to_wstring(b) + L" Längen");
    }
}

void TestGateway()
{
    // ---- Netzwerk-Gateway (ueber eine Bruecke zum Simulator, nur auf diesem PC)
    {
        port::Bridge tr, rfc;
        std::wstring err;
        bool okT = tr.Start(0, false, false, [] { return port::CreateSimulator(); }, err);
        bool okR = rfc.Start(0, true, false, [] { return port::CreateSimulator(); }, err);
        Check(okT && okR, L"Brücken für den Test gestartet" + (err.empty() ? L"" : L": " + err));
        if (okT && okR) {
            const std::wstring tn = L"tcp://127.0.0.1:" + std::to_wstring(tr.LocalPort());
            const std::wstring rn = L"rfc2217://127.0.0.1:" + std::to_wstring(rfc.LocalPort());
            port::NetAddress na;
            Check(port::ParseNetworkName(L"tcp://[fe80::1]:10001", na) && na.host == L"fe80::1" && na.port == 10001 && !na.rfc2217 &&
                      port::ParseNetworkName(L"RFC2217://gw.local:4001", na) && na.rfc2217 && na.host == L"gw.local" &&
                      !port::ParseNetworkName(L"tcp://host", na) && !port::ParseNetworkName(L"tcp://host:70000", na),
                  L"Gateway-Adressen lesen");
            {
                Session s(tn, 2400);
                std::vector<Telegram> ts;
                Check(s.ok && s.m->ReadAll(Prim(1), true, true, ts) == Result::Ok && ts.size() == 1 && ts[0].h.idText == L"10203040",
                      L"Gateway transparent: Zähler 1 gelesen");
                std::vector<Found> f;
                Result r = ScanPrimary(*s.m, 1, 4, true, [&](const Found& x) { f.push_back(x); }, nullptr);
                Check(r == Result::Ok && f.size() == 4, L"Gateway transparent: Primärsuche 1–4");
                Check(!ts.empty() && ts[0].address == 1, L"Antwort trägt die Primäradresse im A-Feld");
                // transparentes Gateway: Baudrate nur im Gateway einstellbar, der Zaehler darf nicht unerreichbar werden
                Check(s.m->FixedBaud() && s.m->SetBaud(2400) && !s.m->SetBaud(9600) && s.m->Baud() == 2400,
                      L"Gateway transparent: Schnittstelle bleibt auf 2400 Baud");
                Check(s.m->ChangeBaud(Prim(1), 9600) == Result::Refused && !s.m->Why().empty(), L"Gateway transparent: Zähler wird nicht umgestellt");
                int fb = 0;
                Check(FindBaud(*s.m, Prim(1), fb, nullptr) == Result::NoReply && fb == 0, L"Gateway transparent: Baudrate-Suche übersprungen");
                ts.clear();
                Check(s.m->ReadAll(Prim(1), true, true, ts) == Result::Ok, L"Gateway transparent: Zähler 1 danach weiter erreichbar");
            }
            {
                std::wstring text;
                bool ok = port::TestNetwork(rn, 2400, text, true) == port::NetTest::Ok && text.find(L"2400 Baud") != std::wstring::npos;
                Check(ok, L"Gateway-Test RFC 2217: " + text);
                ok = port::TestNetwork(tn, 2400, text, true) == port::NetTest::Ok && text.find(L"Transparent") != std::wstring::npos;
                Check(ok, L"Gateway-Test transparent: " + text);
                ok = port::TestNetwork(L"rfc2217://127.0.0.1:" + std::to_wstring(tr.LocalPort()), 2400, text, true) == port::NetTest::Failed &&
                     text.find(L"transparent") != std::wstring::npos;
                Check(ok, L"RFC 2217 an einem transparenten Gateway: verständlicher Fehler – " + text);
            }
            {
                Session s(rn, 2400);
                std::vector<Telegram> ts;
                Check(s.ok && s.m->ReadAll(Prim(4), true, true, ts) == Result::Ok && ts.size() == 2, L"Gateway RFC 2217: Zähler 4 (zwei Telegramme)");
                Check(s.m->ChangeBaud(Prim(1), 9600) == Result::Ok && s.m->Baud() == 9600, L"Gateway RFC 2217: Zähler 1 auf 9600 Baud, Gateway folgt");
                ts.clear();
                Check(s.m->ReadAll(Prim(1), true, true, ts) == Result::Ok, L"Gateway RFC 2217: Zähler 1 mit 9600 Baud gelesen");
                Check(s.m->ChangeBaud(Prim(1), 2400) == Result::Ok && s.m->Baud() == 2400, L"Gateway RFC 2217: zurück auf 2400 Baud");
            }
            {
                // Verbindung bricht ab: der naechste Zugriff meldet einen Portfehler statt zu haengen
                Session s(tn, 2400);
                tr.Stop();
                std::vector<Telegram> ts;
                Result r = s.m->ReadAll(Prim(1), true, true, ts);
                Check(r == Result::PortError || r == Result::NoReply, std::wstring(L"Gateway weg: ") + ResultText(r, true));
            }
            Session dead(L"tcp://127.0.0.1:" + std::to_wstring(tr.LocalPort()), 2400);
            Check(!dead.ok, L"Gateway nicht erreichbar: Fehlermeldung beim Öffnen");
        }
        rfc.Stop();
    }

    // ---- Gateway, das Einstellungen nicht bestaetigt oder nur eine Baudrate kann
    {
        port::Bridge b;
        std::wstring err, text;
        const bool up = b.Start(0, true, false, [] { return port::CreateSimulator(); }, err);
        Check(up, L"Brücke mit Eigenheiten gestartet" + (err.empty() ? L"" : L": " + err));
        const std::wstring name = L"rfc2217://127.0.0.1:" + std::to_wstring(b.LocalPort());
        std::vector<Telegram> ts;
        if (up) {
            b.Emulate(true, 0);
            bool ok = port::TestNetwork(name, 2400, text, true) == port::NetTest::Unconfirmed && Has(text, L"Baudrate nicht bestätigt");
            Check(ok, L"Gateway ohne Bestätigung: " + text);
            {
                Session s(name, 2400);
                Check(s.ok && LogHas(s, L"nicht bestätigt") && s.m->ReadAll(Prim(2), true, true, ts) == Result::Ok, L"Ohne Bestätigung: Hinweis im Protokoll, Lesen geht trotzdem");
            }
            b.Emulate(false, 2400);
            ok = port::TestNetwork(name, 2400, text, true) == port::NetTest::Ok && port::TestNetwork(name, 9600, text, true) == port::NetTest::Failed &&
                 Has(text, L"meldet 2400 Baud, verlangt waren 9600 Baud");
            Check(ok, L"Gateway kann nur 2400 Baud: " + text);
            {
                Session s(name, 2400);
                const Result r = s.ok ? s.m->ChangeBaud(Prim(2), 9600) : Result::PortError;
                Check(r == Result::Refused && LogHas(s, L"meldet 2400 Baud") && !LogHas(s, L"Baudrate 9600 an 2"), L"Zähler nicht umgestellt, wenn das Gateway nicht folgen kann: " + s.m->Why());
                ts.clear();
                Check(s.m->ReadAll(Prim(2), true, true, ts) == Result::Ok && s.m->Baud() == 2400, L"Zähler 2 antwortet weiter mit 2400 Baud");
            }
            wprintf(L"      erwartete Meldung: ");
            Session no(name, 9600);
            Check(!no.ok, L"Öffnen mit einer Baudrate, die das Gateway nicht kann: Fehler statt stiller Fehleinstellung");
        }
    }
}

void TestRelay()
{
    // ---- Relay-Impulsadapter PadPuls (Simulator: M2 an 11/12, M1 an 13)
    {
        Session s(L"SIM", 2400);
        auto read = [&](uint8_t a, relay::State& st, std::wstring& why) {
            std::vector<Telegram> ts;
            Result r = s.m->ReadAll(Prim(a), true, true, ts);
            return r == Result::Ok && relay::Parse(ts, st, why, true);
        };
        relay::State st;
        std::wstring why;
        bool ok = read(11, st, why) && st.model == relay::Model::M2 && st.counter == 4512 && st.vif == 0x14 && st.numerator == 1 &&
                  st.denominator == 1 && st.port == 0 && st.sampleLong && st.haveDue && st.dueValue == 4100 && st.nextDue.valid && !st.WriteProtected();
        Check(ok, L"PadPuls M2 Kanal 1 gelesen: " + relay::CounterText(st.counter, st.vif, true) + L", " +
                      relay::PulseText(st.numerator, st.denominator, st.vif, true));
        Check(relay::PulseText(1, 1, 0x14, true) == L"1 Impuls = 10 l" && relay::CounterText(4512, 0x14, true) == L"4512 × 10 l = 45120 l",
              L"Impulswertigkeit und Stand als Text (Beispiel aus dem Handbuch)");
        relay::State st2;
        ok = read(12, st2, why) && st2.port == 1 && st2.vif == 0x06 && st2.denominator == 64 &&
             relay::PulseText(1, 64, 0x06, true) == L"1 Impuls = 1/64 × 1 kWh = 0,015625 kWh";
        Check(ok, L"PadPuls M2 Kanal 2: " + relay::PulseText(st2.numerator, st2.denominator, st2.vif, true));
        relay::State no;
        ok = !read(3, no, why) && why.find(L"kein PadPuls") != std::wstring::npos;
        Check(ok, L"Anderes Relay-Gerät abgelehnt: " + why);

        relay::Settings w;
        w.model = st.model;
        w.port = st.port;
        w.primary = 11;
        memcpy(w.id, st.id, 4);
        w.man = st.man;
        w.version = st.version;
        w.medium = st.medium;
        w.vif = 0x13;
        w.counter = 45120;
        w.numerator = 10;
        w.denominator = 1;
        w.sampleLong = true;
        Bytes d;
        Check(relay::BuildWrite(w, d, why, true) && d.size() == 26 && d[0] == 0x01 && d[1] == 0x7F && d[16] == 0x0C && d[17] == 0x13 && d.back() == 0x01 &&
                  d[d.size() - 4] == 0x0F,
              L"Einstell-Telegramm M2: Zählerstand an Position 24, Anhang 0F");
        Check(s.m->SndUd(11, CI_DATA_SEND, d) == Result::Ok && read(11, st, why) && st.counter == 45120 && st.vif == 0x13 && st.numerator == 10,
              L"PadPuls M2: neue Einheit 1 l, Stand 45120, 10 Impulse = 1 l geschrieben und gelesen");
        w.writeTime = true;
        w.now = { 2026, 12, 17, 9, 30, true };
        w.nextDue = { 2027, 6, 30, 0, 0, true };
        ok = relay::BuildWrite(w, d, why, true) && d.size() == 36 && s.m->SndUd(11, CI_DATA_SEND, d) == Result::Ok && read(11, st, why) &&
             st.nextDue.day == 30 && st.nextDue.month == 6 && st.nextDue.year == 2027 && st.now.year == 2026 && st.now.month == 12 && st.now.day == 17;
        Check(ok, L"PadPuls M2: Uhrzeit und nächster Stichtag geschrieben (" + relay::DateText(st.now, true) + L", " + relay::DateText(st.nextDue, false) + L")");
        Check(s.m->SndUd(11, CI_DATA_SEND, { 0x01, 0x7A, 0x21 }) == Result::Ok && read(11, st, why), L"Ohne Anhang 0F ändert der PadPuls nichts");
        w.writeTime = false;
        w.numerator = 0;
        w.denominator = 300;
        ok = !relay::BuildWrite(w, d, why, true);
        Check(ok, L"Unzulässiger Nenner abgelehnt: " + why);
        Check(s.m->SndUd(11, 0x54, {}) == Result::Ok && read(11, st, why) && st.dueValue == 45120, L"Einfrieren: Stichtagswert = aktueller Stand");
        ok = s.m->SndUd(11, CI_APP_RESET, { 0x30 }) == Result::Ok && read(11, st, why) && st.longMode && st.monthly == 15 && st.fabNo == L"00765432" &&
             st.software == L"2.2" && st.errFlags == 0;
        Check(ok, L"Langtelegramm: Fabriknummer " + st.fabNo + L", " + std::to_wstring(st.monthly) + L" Monatswerte, Version " + st.software);
        Check(s.m->SndUd(11, CI_APP_RESET, { 0x20 }) == Result::Ok && read(11, st, why) && !st.longMode, L"Zurück zum Kurztelegramm");

        relay::State m1;
        ok = read(13, m1, why) && m1.model == relay::Model::M1 && m1.counter == 1234567 && m1.vif == 0x14;
        Check(ok, L"PadPuls M1 gelesen: " + relay::CounterText(m1.counter, m1.vif, true));
        relay::Settings w1;
        w1.model = relay::Model::M1;
        w1.primary = 13;
        memcpy(w1.id, m1.id, 4);
        w1.man = m1.man;
        w1.version = m1.version;
        w1.medium = m1.medium;
        w1.vif = 0x15;
        w1.counter = 2000000;
        w1.numerator = 2;
        w1.denominator = 3;
        Check(relay::BuildWrite(w1, d, why, true) && d.size() == 25 && s.m->SndUd(13, CI_DATA_SEND, d) == Result::Ok && read(13, m1, why) &&
                  m1.counter == 2000000 && m1.vif == 0x15 && m1.numerator == 2 && m1.denominator == 3,
              L"PadPuls M1: Stand, Einheit 100 l und Impulswertigkeit 2/3 geschrieben");
        Check(s.m->SndUd(13, CI_DATA_SEND, { 0x0F, 0x55 }) == Result::Ok && read(13, m1, why) && m1.WriteProtected(), L"PadPuls M1: Schreibschutz gesetzt");
        w1.counter = 5;
        Check(relay::BuildWrite(w1, d, why, true) && s.m->SndUd(13, CI_DATA_SEND, d) == Result::Ok && read(13, m1, why) && m1.counter == 2000000,
              L"PadPuls M1: geschützt, Schreiben wird ignoriert");
        Check(s.m->SndUd(12, CI_DATA_SEND, { 0x0F, 0x55 }) == Result::Ok && read(11, st, why) && st.WriteProtected() && read(12, st2, why) && st2.WriteProtected(),
              L"PadPuls M2: Schreibschutz gilt für beide Kanäle");
    }

    // ---- PadPuls: Aus einer unvollstaendigen Antwort entstehen nie Einstellungen zum Schreiben
    {
        Session s(L"SIM", 2400);
        for (uint8_t a : { (uint8_t)11, (uint8_t)13 }) {
            Frame f;
            const bool got = s.m->SndNke(a) == Result::Ok && s.m->ReqUd2(a, f) == Result::Ok;
            auto decode = [&f](Bytes data) {
                const Bytes b = MakeLong(f.c, f.a, f.ci, data);
                Frame g;
                size_t used = 0;
                std::wstring err;
                Telegram t;
                ParseFrame(b.data(), b.size(), g, used, err);
                DecodeResponse(g, t, true);
                return t;
            };
            auto accept = [](const std::vector<Telegram>& ts, std::wstring& why) {
                relay::State st;
                why.clear();
                return relay::Parse(ts, st, why, true) || st.ok;
            };
            auto parse = [&](size_t n, std::wstring& why) { return accept({ decode(Bytes(f.data.begin(), f.data.begin() + (ptrdiff_t)n)) }, why); };
            // beim M2 ist das letzte Byte nur der Zustand der Eingaenge
            const size_t need = got ? f.data.size() - (a == 11 ? 1 : 0) : 0;
            size_t rejected = 0;
            std::wstring why, first;
            for (size_t n = 0; n < need; ++n) {
                if (!parse(n, why) && !why.empty()) ++rejected;
                if (n + 1 == need) first = why;
            }
            Check(got && need > 20 && rejected == need && parse(need, why),
                  (a == 11 ? L"PadPuls M2: " : L"PadPuls M1: ") + std::to_wstring(rejected) + L" abgeschnittene Antworten abgelehnt – " + first);
            if (!got) continue;
            // vollstaendiges Telegramm, aber ein weiteres fehlt (DIF 1F statt 0F) oder kam nur teilweise an
            Bytes more = f.data;
            more[more.size() - (a == 11 ? 5 : 4)] |= 0x10;
            const Telegram full = decode(f.data), next = decode(more), cut = decode(Bytes(f.data.begin(), f.data.begin() + 15));
            std::wstring w1, w2;
            const bool ok = full.error.empty() && next.moreFollows && !next.manufacturerData.empty() && !cut.error.empty() && accept({ full }, why) &&
                            !accept({ next }, w1) && !accept({ full, cut }, w2) && Has(w1, L"weitere Telegramme") && Has(w2, L"unvollständig");
            Check(ok, L"Weiteres Telegramm fehlt oder ist unvollständig: abgelehnt – " + w1 + L" / " + w2);
        }
        // Ziffern, die keine sind: Stand und Impulswertigkeit wuerden sonst so zurueckgeschrieben
        {
            Frame f;
            s.m->SndNke(11);
            s.m->ReqUd2(11, f);
            auto parse = [&f](size_t at, uint8_t v, relay::State& st, std::wstring& why) {
                Bytes d = f.data;
                if (at) d[at] = v;
                Frame g = f;
                g.data = d;
                Telegram t;
                DecodeResponse(g, t, true);
                why.clear();
                return relay::Parse({ t }, st, why, true);
            };
            // Zaehlerstand ab 14, Stichtagswert hinter 4C und Einheit, Zaehler der Impulswertigkeit an vorletzter Stelle vor Nenner und Zustand
            size_t dueAt = 18;
            while (dueAt < f.data.size() && !(f.data[dueAt] == 0x4C && f.data[dueAt + 1] == f.data[13])) ++dueAt;
            relay::State st;
            std::wstring w1, w2, w3;
            const bool same = parse(0, 0, st, w1) && st.haveDue;
            const bool counter = parse(14, 0x1A, st, w1), pulse = parse(f.data.size() - 3, 0x1A, st, w2);
            const bool due = parse(dueAt + 2, 0xFF, st, w3) && !st.haveDue && w3.empty();
            Check(same && !counter && Has(w1, L"Zählerstand nicht lesbar: ") && Has(w1, L"1A (BCD-Fehler)") && !pulse && Has(w2, L"Impulswertigkeit nicht lesbar: Zähler 1A") && due,
                  L"PadPuls mit ungültigen Ziffern: abgelehnt – " + w1 + L" / " + w2);
        }
        relay::Settings w;
        w.primary = 11;
        w.vif = 0x13;
        w.writeTime = true;
        w.now = { 2101, 1, 1, 0, 0, true };
        w.nextDue = { 2027, 6, 30, 0, 0, true };
        Bytes d;
        std::wstring why;
        const bool bad = relay::BuildWrite(w, d, why, true);
        w.now.year = 2099;
        std::wstring none;
        Check(!bad && Has(why, L"2099") && relay::BuildWrite(w, d, none, true), L"Uhrzeit im Jahr 2101 wird nicht geschrieben: " + why);
    }
}

// Gruppen des Selbsttests: Jede bringt alles mit, was sie braucht, und hinterlaesst den Simulator, wie sie ihn vorfand
struct TestGroup {
    const wchar_t* name;
    void (*run)();
};
const TestGroup kTests[] = {
    { L"protokoll", TestProtocol }, { L"suche", TestScan },       { L"bus", TestBus },
    { L"ziele", TestTargets },      { L"antworten", TestReplies }, { L"schreiben", TestWrites }, { L"leitung", TestLine },
    { L"fehlersuche", TestDiag },   { L"vergleich", TestCompare }, { L"funk", TestRadio },
    { L"gateway", TestGateway },    { L"impulsadapter", TestRelay },
};

int SelfTest(const std::wstring& only)
{
    bool any = false;
    for (const TestGroup& g : kTests) {
        if (!only.empty() && only != g.name) continue;
        any = true;
        wprintf(L"---- %s\n", g.name);
        const DWORD t0 = GetTickCount();
        g.run();
        wprintf(L"---- %s: %.1f s\n\n", g.name, (GetTickCount() - t0) / 1000.0);
    }
    if (!any) {
        wprintf(L"Gruppen:");
        for (const TestGroup& g : kTests) wprintf(L" %s", g.name);
        wprintf(L"\n");
        return 2;
    }
    wprintf(L"%d bestanden, %d fehlgeschlagen\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    _setmode(_fileno(stdout), _O_U8TEXT);
    std::vector<std::wstring> a(argv + 1, argv + argc);
    if (!a.empty() && a[0] == L"-v") {
        g_verbose = true;
        a.erase(a.begin());
    }
    if (a.empty()) {
        wprintf(L"mbuscli selftest [gruppe] | decode <hex> | ports | read <port> <baud> <adresse> | scan <port> <baud> [sek]\n"
                L"        diag <port> <baud> <adresse> | line <port> [s] | quality <port> <baud> <adresse> [n] [vergleich] | bauds <port>\n"
                L"        serve <port> [rfc2217] [tcp-port] [alle] | wmbus <port|SIM> <im871a|amb8465|cul> [c1t1|t1|c1|s1] [s]\n"
                L"        wdecode <hex> [key=<schlüssel>]\n"
                L"        Simulator-Fehlerbild: --fault 0..8\n");
        return 2;
    }
    if (a[0] == L"selftest") return SelfTest(a.size() > 1 ? a[1] : L"");
    // Simulator-Fehlerbild fuer die Diagnosebefehle
    for (size_t i = 0; i + 1 < a.size(); ++i)
        if (a[i] == L"--fault") {
            port::SetSimulatorFault((port::SimFault)std::clamp(_wtoi(a[i + 1].c_str()), 0, (int)port::SimFault::Count - 1));
            a.erase(a.begin() + i, a.begin() + i + 2);
            break;
        }
    auto print = [](const diag::Finding& f) {
        wprintf(L"[%s] %s: %s\n", diag::LevelText(f.level, true), f.check.c_str(), f.result.c_str());
        if (g_verbose && !f.detail.empty()) wprintf(L"        %s\n", f.detail.c_str());
        std::wstring fx = diag::FixText(f, true);
        if (!fx.empty()) wprintf(L"        Abhilfe: %s\n", fx.c_str());
    };
    if (a[0] == L"line" && a.size() >= 2) {
        Session s(a[1], 2400);
        if (!s.ok) return 1;
        diag::LineStats st;
        Result r = diag::LineTest(*s.m, (DWORD)(std::max(1, a.size() > 2 ? _wtoi(a[2].c_str()) : 5) * 1000), st, nullptr);
        for (auto& l : s.log) wprintf(L"  %s\n", l.c_str());
        print(diag::LineFinding(st, true));
        return r == Result::Ok ? 0 : 1;
    }
    if (a[0] == L"bauds" && a.size() >= 2) {
        Session s(a[1], 2400, 0);
        if (!s.ok) return 1;
        std::vector<diag::BaudSeen> seen;
        Result r = diag::BaudPresence(*s.m, seen, nullptr);
        print(diag::PresenceFinding(seen, 2400, true));
        return r == Result::Ok ? 0 : 1;
    }
    if ((a[0] == L"diag" || a[0] == L"quality") && a.size() >= 4) {
        Session s(a[1], _wtoi(a[2].c_str()), 1);
        if (!s.ok) return 1;
        Target t;
        std::wstring err;
        if (!ParseTarget(a[3], t, err, true)) {
            wprintf(L"%s\n", err.c_str());
            return 2;
        }
        Result r;
        if (a[0] == L"diag") {
            r = diag::Assistant(*s.m, t, _wtoi(a[2].c_str()), print, nullptr);
        } else {
            const int n = a.size() > 4 ? std::max(1, _wtoi(a[4].c_str())) : 20;
            if (a.size() > 5) {
                r = diag::QualityCompare(*s.m, t, n, print, nullptr);
            } else {
                diag::Quality q;
                r = diag::QualityTest(*s.m, t, n, q, nullptr);
                print(diag::QualityFinding(t, q, true));
            }
        }
        wprintf(L"Ergebnis: %s\n", ResultText(r, true));
        return r == Result::Ok ? 0 : 1;
    }
    if (a[0] == L"serve" && a.size() >= 2) {
        bool rfc = false, any = false;
        int tcp = 10001;
        for (size_t i = 2; i < a.size(); ++i) {
            if (_wcsicmp(a[i].c_str(), L"rfc2217") == 0) rfc = true;
            else if (_wcsicmp(a[i].c_str(), L"alle") == 0 || _wcsicmp(a[i].c_str(), L"any") == 0) any = true;
            else tcp = _wtoi(a[i].c_str());
        }
        const std::wstring name = a[1];
        std::wstring err;
        port::Bridge b;
        if (!b.Start(tcp, rfc, any, [name] { return port::Create(name); }, err)) {
            wprintf(L"%s\n", err.c_str());
            return 1;
        }
        wprintf(L"%s ist als Gateway erreichbar: %s://%s:%d  (Ende mit der Eingabetaste)\n", name.c_str(), rfc ? L"rfc2217" : L"tcp",
                any ? L"<IP dieses PCs>" : L"127.0.0.1", b.LocalPort());
        getwchar();
        b.Stop();
        return 0;
    }
    if (a[0] == L"wdecode" && a.size() >= 2) {
        std::wstring hex, keyText;
        for (size_t i = 1; i < a.size(); ++i) {
            if (_wcsnicmp(a[i].c_str(), L"key=", 4) == 0) keyText = a[i].substr(4);
            else hex += a[i] + L" ";
        }
        Bytes b;
        if (!ParseHex(hex, b)) {
            wprintf(L"Ungültige Hexzahlen\n");
            return 2;
        }
        wmbus::Crc kind;
        if (!wmbus::StripCrc(b, kind)) {
            wprintf(L"Prüfsumme der Sicherungsschicht falsch\n");
            return 1;
        }
        aes::Key k;
        const bool haveKey = !keyText.empty() && aes::ParseKey(keyText, k);
        if (!keyText.empty() && !haveKey) {
            wprintf(L"Schlüssel: 32 Hexziffern\n");
            return 2;
        }
        wmbus::Decoder dec;
        wmbus::Info i = dec.Decode(b, haveKey ? &k : nullptr, true);
        if (kind != wmbus::Crc::None) wprintf(L"Prüfsummen Format %s entfernt\n", kind == wmbus::Crc::FormatA ? L"A" : L"B");
        PrintRadio(i, nullptr);
        return i.decoded ? 0 : 1;
    }
    if (a[0] == L"wmbus" && a.size() >= 3) {
        wmbus::StickType t = wmbus::StickType::Count;
        if (_wcsicmp(a[2].c_str(), L"im871a") == 0) t = wmbus::StickType::IM871A;
        else if (_wcsicmp(a[2].c_str(), L"amb8465") == 0 || _wcsicmp(a[2].c_str(), L"amber") == 0) t = wmbus::StickType::AMB8465;
        else if (_wcsicmp(a[2].c_str(), L"cul") == 0) t = wmbus::StickType::CUL;
        if (t == wmbus::StickType::Count) {
            wprintf(L"Stick: im871a, amb8465 oder cul\n");
            return 2;
        }
        wmbus::LinkMode m = wmbus::LinkMode::C1T1;
        if (a.size() > 3) {
            if (_wcsicmp(a[3].c_str(), L"t1") == 0) m = wmbus::LinkMode::T1;
            else if (_wcsicmp(a[3].c_str(), L"c1") == 0) m = wmbus::LinkMode::C1;
            else if (_wcsicmp(a[3].c_str(), L"s1") == 0) m = wmbus::LinkMode::S1;
        }
        const DWORD secs = (DWORD)std::max(1, a.size() > 4 ? _wtoi(a[4].c_str()) : 30);
        const bool sim = port::IsSimulator(a[1]);
        std::unique_ptr<port::Port> p = sim ? wmbus::CreateRadioSimulator(t) : port::CreateSerial(a[1]);
        std::wstring err, info;
        if (!p->Open(wmbus::StickBaud(t), err) || !p->Configure(wmbus::StickBaud(t), port::Parity::None, err)) {
            wprintf(L"Port: %s\n", err.c_str());
            return 1;
        }
        auto stick = wmbus::CreateStick(t, *p, true);
        if (!stick->Start(m, info, err)) {
            wprintf(L"%s\n", err.c_str());
            return 1;
        }
        wprintf(L"%s, Empfang %s, %lu s\n", info.c_str(), wmbus::LinkModeName(m, true).c_str(), secs);
        std::vector<wmbus::KeyEntry> keys;
        if (sim)
            for (const auto& sm : wmbus::SimMeters()) keys.push_back({ sm.id, sm.man, sm.key, sm.what });
        else
            wmbus::LoadKeys(ExeDir() + L"\\MBusConfBox-wmbus.csv", keys);
        wmbus::Decoder dec;
        const DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < secs * 1000) {
            std::vector<wmbus::Received> rx;
            if (!stick->Poll(rx, 200)) {
                wprintf(L"Anschluss getrennt\n");
                return 1;
            }
            for (const auto& r : rx) {
                wmbus::Info i = dec.Decode(r.frame, nullptr, true);
                aes::Key k;
                const wmbus::KeyEntry* ke = wmbus::FindKey(keys, i.idText, ManufacturerString(i.man));
                if (ke && aes::ParseKey(ke->key, k)) i = dec.Decode(r.frame, &k, true);
                PrintRadio(i, &r);
            }
        }
        return 0;
    }
    if (a[0] == L"wudrivers") {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT hr = S_OK;
        auto l = drivers::ListOffered(&hr);
        if (FAILED(hr)) wprintf(L"Suche fehlgeschlagen: 0x%08lX\n", (unsigned long)hr);
        for (const auto& [t, h] : l) wprintf(L"%s\n    %s\n", t.c_str(), h.c_str());
        wprintf(L"%u Treiber angeboten\n", (unsigned)l.size());
        CoUninitialize();
        return 0;
    }
    if (a[0] == L"adapterpower") {
        if (a.size() < 3 || (a[2] != L"on" && a[2] != L"off")) {
            wprintf(L"mbuscli adapterpower <instanz-id> on|off   (braucht Administratorrechte)\n");
            return 2;
        }
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT hr = drivers::SetPower(a[1], a[2] == L"on");
        CoUninitialize();
        if (hr == S_FALSE) wprintf(L"Der Treiber bietet den Schalter nicht an\n");
        else if (FAILED(hr)) wprintf(L"Fehler 0x%08lX%s\n", (unsigned long)hr, hr == (HRESULT)0x80041003 ? L" (Zugriff verweigert - Administratorrechte noetig)" : L"");
        else wprintf(L"gesetzt\n");
        return hr == S_OK ? 0 : 1;
    }
    if (a[0] == L"adapters" || a[0] == L"driversearch") {
        auto list = drivers::Scan();
        if (list.empty()) wprintf(L"keine Seriell-Adapter gefunden\n");
        bool search = a[0] == L"driversearch";
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ULONGLONG t0 = GetTickCount64();
        HRESULT phr = drivers::ReadPower(list);
        wprintf(L"Energiesparen gelesen in %llu ms (0x%08lX)\n", GetTickCount64() - t0, (unsigned long)phr);
        for (const auto& d : list) {
            const wchar_t* pw = d.power == drivers::Adapter::Power::On ? L"an" : d.power == drivers::Adapter::Power::Off ? L"aus" : L"-";
            wprintf(L"%-6s %-40s %-22s %-10s Problem %lu  Treiber %s %s  Energiesparen %s\n", d.port.empty() ? L"-" : d.port.c_str(), d.name.c_str(),
                    d.chip ? d.chip->name : L"?", d.UsbId().c_str(), (unsigned long)(d.hasProblem ? d.problem : 0), d.driverProvider.c_str(), d.driverVersion.c_str(), pw);
            wprintf(L"         %s\n", d.instanceId.c_str());
            for (const auto& h : d.hardwareIds) wprintf(L"         %s\n", h.c_str());
            if (search && d.IsUsb()) {
                auto r = drivers::SearchDriver(d.MatchIds());
                if (r.code == drivers::WuResult::Ok) wprintf(L"       Windows Update bietet: %s\n", r.title.c_str());
                else if (r.code == drivers::WuResult::NotFound) wprintf(L"       Windows Update bietet nichts (Neueres) an\n");
                else wprintf(L"       Suche fehlgeschlagen: 0x%08lX\n", (unsigned long)r.hr);
            }
        }
        CoUninitialize();
        return 0;
    }
    if (a[0] == L"ports") {
        for (const port::PortInfo& p : port::Enumerate()) wprintf(L"%s\t%s\n", p.name.c_str(), p.label.c_str());
        return 0;
    }
    if (a[0] == L"decode") {
        std::wstring hex;
        for (size_t i = 1; i < a.size(); ++i) hex += a[i] + L" ";
        Bytes b;
        if (!ParseHex(hex, b)) {
            wprintf(L"Ungültige Hexzahlen\n");
            return 2;
        }
        Frame f;
        size_t used;
        std::wstring err;
        Parse r = ParseFrame(b.data(), b.size(), f, used, err);
        if (r != Parse::Ok) {
            wprintf(L"Telegramm ungültig: %s\n", r == Parse::NeedMore ? L"unvollständig" : err.c_str());
            return 1;
        }
        Telegram t;
        DecodeResponse(f, t, true);
        PrintTelegram(t);
        return t.error.empty() ? 0 : 1;
    }
    if ((a[0] == L"read" || a[0] == L"scan") && a.size() >= 3) {
        g_verbose = true;
        Session s(a[1], _wtoi(a[2].c_str()), 3);
        if (!s.ok) return 1;
        if (a[0] == L"read") {
            Target t;
            std::wstring err;
            if (a.size() < 4 || !ParseTarget(a[3], t, err, true)) {
                wprintf(L"%s\n", err.c_str());
                return 2;
            }
            std::vector<Telegram> ts;
            Result r = s.m->ReadAll(t, true, true, ts);
            for (auto& tg : ts) PrintTelegram(tg);
            wprintf(L"Ergebnis: %s\n", ResultText(r, true));
            return r == Result::Ok ? 0 : 1;
        }
        bool sec = a.size() > 3;
        auto found = [](const Found& f) {
            wprintf(L"GEFUNDEN  primär %3u  %s  %s\n", f.primary, f.haveSec || f.viaSecondary ? f.sec.Text().c_str() : L"-", f.note.c_str());
        };
        Result r = sec ? ScanSecondary(*s.m, L"FFFFFFFF", SecondaryAddress{}, found, nullptr) : ScanPrimary(*s.m, 0, 250, true, found, nullptr);
        wprintf(L"Ergebnis: %s\n", ResultText(r, true));
        return r == Result::Ok ? 0 : 1;
    }
    wprintf(L"Unbekannter Befehl\n");
    return 2;
}
