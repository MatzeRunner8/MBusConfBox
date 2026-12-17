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

struct Session {
    std::unique_ptr<port::Port> p;
    std::unique_ptr<Master> m;
    std::atomic<bool> cancel{ false };
    std::vector<std::wstring> log;
    bool ok = false;

    Session(const std::wstring& name, int baud, int retries = 1)
    {
        p = port::IsSimulator(name) ? port::CreateSimulator() : port::CreateSerial(name);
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
        Check(r == Result::Ok && ids.size() == 6 && ids[0] == L"10203040" && ids[1] == L"12345601" && ids[2] == L"12345602",
              L"Sekundärsuche: 6 Zähler gefunden (" + all + L")");

        f.clear();
        SecondaryAddress flt;
        ManufacturerCode(L"REL", flt.man);
        r = ScanSecondary(*s.m, L"FFFFFFFF", flt, [&](const Found& x) { f.push_back(x); }, nullptr);
        Check(r == Result::Ok && f.size() == 1 && BcdId(f[0].sec.id) == L"30405060", L"Sekundärsuche nur Hersteller REL");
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
        wprintf(L"mbuscli selftest | decode <hex> | ports | read <port> <baud> <adresse> | scan <port> <baud> [sek]\n");
        return 2;
    }
    if (a[0] == L"selftest") return SelfTest();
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
                    d.chip ? d.chip->name : L"?", d.UsbId().c_str(), d.hasProblem ? d.problem : 0, d.driverProvider.c_str(), d.driverVersion.c_str(), pw);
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
