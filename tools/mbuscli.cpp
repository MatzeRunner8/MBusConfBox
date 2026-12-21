// MBusConfBox - Pruefwerkzeug fuer die Kommandozeile
//
//   mbuscli selftest                         Protokoll, Decoder und Bus-Suche gegen den Simulator pruefen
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
}

void PrintTelegram(const Telegram& t)
{
    if (t.h.present)
        wprintf(L"  ID %s  Hersteller %s  Version %02X  Medium %02X (%s)  Zugriff %u  Status %02X (%s)\n", t.h.idText.c_str(),
                t.h.fixed ? L"-" : ManufacturerString(t.h.man).c_str(), t.h.version, t.h.medium, MediumName(t.h.medium, true).c_str(), t.h.access,
                t.h.status, StatusText(t.h.status, true).c_str());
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

    Session(const std::wstring& name, int baud, int retries = 1)
    {
        p = port::Create(name);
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

int SelfTest()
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

        // feste Datenstruktur (CI 73): ID 12345678, Zugriff 1, Status 0 (BCD), Zaehler 1 = 1234, Zaehler 2 = 56
        Bytes fix = MakeLong(0x08, 1, 0x73, { 0x78, 0x56, 0x34, 0x12, 0x01, 0x00, 0x13, 0x13, 0x34, 0x12, 0, 0, 0x56, 0, 0, 0 });
        ParseFrame(fix.data(), fix.size(), fr, used, err);
        Telegram tg;
        DecodeResponse(fr, tg, true);
        Check(tg.h.fixed && tg.h.idText == L"12345678" && tg.records.size() == 2 && tg.records[0].value == L"1234" && tg.records[1].value == L"56",
              L"Feste Datenstruktur (CI 73)");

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
    }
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

    // ---- Fehlersuche (Simulator mit nachgestellten Fehlerbildern)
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

        // doppelte Primaeradresse 1: der fruehere Zaehler 12345601 (jetzt 87654321, Adresse 7) bekommt Adresse 1
        Check(s.m->Address(Sec(L"87654321")) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetPrimary(1)) == Result::Ok, L"Zweiter Zähler an Adresse 1");
        f.clear();
        // ohne Beweis (zweites vollstaendiges Telegramm) keine Behauptung, sondern der Versuch, der entscheidet
        Check(diag::Assistant(*s.m, Prim(1), 2400, add, nullptr) == Result::Ok && f.back().level == diag::Level::Error &&
                  f.back().fix == diag::Fix::ScanSecondary && f.back().result.find(L"Bestätigung sauber") != std::wstring::npos &&
                  f.back().detail.find(L"mehr als einen Zähler mit Primäradresse 1, ist sie doppelt vergeben") != std::wstring::npos,
              L"Assistent: doppelte Primäradresse 1 – Suche entscheidet");
        Check(s.m->Address(Sec(L"87654321")) == Result::Ok && s.m->SndUd(253, CI_DATA_SEND, CmdSetPrimary(7)) == Result::Ok, L"Zweiter Zähler zurück an 7");

        f.clear();
        Check(diag::Assistant(*s.m, Sec(L"10203040 REL 01 04"), 2400, add, nullptr) == Result::Ok && has(diag::Fix::UseAddress) &&
                  has(diag::Fix::UseAddress)->text == L"10203040 JBX 01 04" && f.back().level == diag::Level::Error,
              L"Assistent: Sekundäradresse mit falschem Hersteller");
        f.clear();
        Check(diag::Assistant(*s.m, Sec(L"99999999"), 2400, add, nullptr) == Result::Ok && has(diag::Fix::ScanSecondary), L"Assistent: unbekannte Kennnummer");
    }
    {
        // lange Leitung: Zaehler 1 steht auf 9600 Baud und antwortet dort oft gestoert
        port::SetSimulatorFault(port::SimFault::LongLine);
        Session s(L"SIM", 9600, 3);
        std::vector<diag::Finding> f;
        Result r = diag::QualityCompare(*s.m, Prim(1), 30, [&f](const diag::Finding& x) { f.push_back(x); }, nullptr);
        bool rec = r == Result::Ok && !f.empty() && f.back().fix == diag::Fix::MeterBaud && f.back().baud == 2400 && f.back().from == 9600 &&
                   f.back().result.find(L"klappte nicht") == std::wstring::npos;
        Check(rec, L"Baudraten-Vergleich empfiehlt 2400 Baud: " + (f.empty() ? L"-" : f.back().result));
        Check(s.m->Baud() == 9600 && s.m->SndNke(1) == Result::Ok, L"Zähler 1 steht nach dem Vergleich wieder auf 9600 Baud");
        port::SetSimulatorFault(port::SimFault::None);
        Session s2(L"SIM", 2400, 1);
        Check(s2.m->SndNke(1) == Result::Ok, L"Fehlerbild aus: Zähler 1 wieder auf 2400 Baud");
    }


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
                Check(s.m->ChangeBaud(Prim(1), 9600) == Result::Invalid, L"Gateway transparent: Zähler wird nicht umgestellt");
                int fb = 0;
                Check(FindBaud(*s.m, Prim(1), fb, nullptr) == Result::NoReply && fb == 0, L"Gateway transparent: Baudrate-Suche übersprungen");
                ts.clear();
                Check(s.m->ReadAll(Prim(1), true, true, ts) == Result::Ok, L"Gateway transparent: Zähler 1 danach weiter erreichbar");
            }
            {
                std::wstring text;
                bool ok = port::TestNetwork(rn, 2400, text, true) && text.find(L"2400 Baud") != std::wstring::npos;
                Check(ok, L"Gateway-Test RFC 2217: " + text);
                ok = port::TestNetwork(tn, 2400, text, true) && text.find(L"Transparent") != std::wstring::npos;
                Check(ok, L"Gateway-Test transparent: " + text);
                ok = !port::TestNetwork(L"rfc2217://127.0.0.1:" + std::to_wstring(tr.LocalPort()), 2400, text, true) &&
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
    wprintf(L"\n%d bestanden, %d fehlgeschlagen\n", g_pass, g_fail);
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
        wprintf(L"mbuscli selftest | decode <hex> | ports | read <port> <baud> <adresse> | scan <port> <baud> [sek]\n"
                L"        diag <port> <baud> <adresse> | line <port> [s] | quality <port> <baud> <adresse> [n] [vergleich] | bauds <port>\n"
                L"        serve <port> [rfc2217] [tcp-port] [alle] | wmbus <port|SIM> <im871a|amb8465|cul> [c1t1|t1|c1|s1] [s]\n"
                L"        wdecode <hex> [key=<schlüssel>]\n"
                L"        Simulator-Fehlerbild: --fault 0..8\n");
        return 2;
    }
    if (a[0] == L"selftest") return SelfTest();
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
