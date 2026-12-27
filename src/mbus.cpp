// MBusConfBox - M-Bus Protokoll (EN 13757-2/-3), eigene Umsetzung nach Norm
#include "mbus.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace mbus {

namespace {

std::wstring Fmt(const wchar_t* f, ...)
{
    wchar_t b[512];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

uint8_t Sum(const uint8_t* p, size_t n)
{
    uint8_t s = 0;
    for (size_t i = 0; i < n; ++i) s = (uint8_t)(s + p[i]);
    return s;
}

#define T(de, en) (de_ ? L##de : L##en)

} // namespace

// ================================================================== Sicherungsschicht

Bytes MakeShort(uint8_t c, uint8_t a)
{
    return { 0x10, c, a, (uint8_t)(c + a), 0x16 };
}

Bytes MakeLong(uint8_t c, uint8_t a, uint8_t ci, const Bytes& data)
{
    if (data.size() > MAX_DATA) return {};                   // passt nicht in das Laengenfeld (ein Byte)
    const size_t l = 3 + data.size();
    Bytes f;
    f.reserve(l + 6);
    f.push_back(0x68);
    f.push_back((uint8_t)l);
    f.push_back((uint8_t)l);
    f.push_back(0x68);
    f.push_back(c);
    f.push_back(a);
    f.push_back(ci);
    f.insert(f.end(), data.begin(), data.end());
    f.push_back(Sum(f.data() + 4, l));
    f.push_back(0x16);
    return f;
}

Parse ParseFrame(const uint8_t* p, size_t n, Frame& f, size_t& used, std::wstring& err)
{
    used = 0;
    err.clear();
    f = Frame{};
    if (n == 0) return Parse::NeedMore;
    switch (p[0]) {
    case ACK:
        f.type = FrameType::Ack;
        f.raw.assign(p, p + 1);
        used = 1;
        return Parse::Ok;
    case 0x10:
        if (n < 5) return Parse::NeedMore;
        used = 5;
        f.raw.assign(p, p + 5);
        if (p[4] != 0x16) { err = L"stop"; return Parse::Bad; }
        if ((uint8_t)(p[1] + p[2]) != p[3]) { err = L"checksum"; return Parse::Bad; }
        f.type = FrameType::Short;
        f.c = p[1];
        f.a = p[2];
        return Parse::Ok;
    case 0x68: {
        if (n < 4) return Parse::NeedMore;
        if (p[1] != p[2] || p[3] != 0x68 || p[1] < 3) {
            used = 1;
            err = L"header";
            return Parse::Bad;
        }
        const size_t total = (size_t)p[1] + 6;
        if (n < total) return Parse::NeedMore;
        used = total;
        f.raw.assign(p, p + total);
        if (p[total - 1] != 0x16) { err = L"stop"; return Parse::Bad; }
        if (Sum(p + 4, p[1]) != p[total - 2]) { err = L"checksum"; return Parse::Bad; }
        f.type = p[1] == 3 ? FrameType::Control : FrameType::Long;
        f.c = p[4];
        f.a = p[5];
        f.ci = p[6];
        f.data.assign(p + 7, p + total - 2);
        return Parse::Ok;
    }
    default:
        used = 1;
        err = L"start";
        return Parse::Bad;
    }
}

bool CanChange(const Frame& f)
{
    return (f.type == FrameType::Long || f.type == FrameType::Control) && (f.c & 0x40) && f.ci != CI_SELECT && f.ci != CI_SELECT_MSB;
}

std::vector<Frame> FramesIn(const Bytes& tx)
{
    std::vector<Frame> v;
    for (size_t i = 0; i < tx.size();) {
        Frame f;
        size_t used = 0;
        std::wstring err;
        const bool ok = ParseFrame(tx.data() + i, tx.size() - i, f, used, err) == Parse::Ok;
        if (ok) v.push_back(f);
        i += ok ? used : 1;
    }
    return v;
}

uint8_t BaudCI(int baud)
{
    static const int b[] = { 300, 600, 1200, 2400, 4800, 9600, 19200, 38400 };
    for (int i = 0; i < 8; ++i)
        if (b[i] == baud) return (uint8_t)(CI_BAUD_300 + i);
    return 0;
}

int CIToBaud(uint8_t ci)
{
    static const int b[] = { 300, 600, 1200, 2400, 4800, 9600, 19200, 38400 };
    return ci >= 0xB8 && ci <= 0xBF ? b[ci - 0xB8] : 0;
}

// ================================================================== Kennungen

std::wstring ManufacturerString(uint16_t code)
{
    wchar_t s[4] = { (wchar_t)(((code >> 10) & 0x1F) + 64), (wchar_t)(((code >> 5) & 0x1F) + 64), (wchar_t)((code & 0x1F) + 64), 0 };
    for (wchar_t& c : s)
        if (c && (c < L'A' || c > L'Z')) c = L'?';
    return s;
}

bool ManufacturerCode(const std::wstring& s, uint16_t& code)
{
    if (s.size() != 3) return false;
    code = 0;
    for (wchar_t c : s) {
        c = (wchar_t)towupper(c);
        if (c < L'A' || c > L'Z') return false;
        code = (uint16_t)((code << 5) | (c - 64));
    }
    return true;
}

std::wstring MediumName(uint8_t m, bool de_, bool fixed)
{
    if (fixed && m == 0x04) return T("Wärme", "Heat");
    switch (m) {
    case 0x00: return T("Anderes", "Other");
    case 0x01: return T("Öl", "Oil");
    case 0x02: return T("Elektrizität", "Electricity");
    case 0x03: return T("Gas", "Gas");
    case 0x04: return T("Wärme (Rücklauf)", "Heat (outlet)");
    case 0x05: return T("Dampf", "Steam");
    case 0x06: return T("Warmwasser", "Warm water");
    case 0x07: return T("Wasser", "Water");
    case 0x08: return T("Heizkostenverteiler", "Heat cost allocator");
    case 0x09: return T("Druckluft", "Compressed air");
    case 0x0A: return T("Kälte (Rücklauf)", "Cooling (outlet)");
    case 0x0B: return T("Kälte (Vorlauf)", "Cooling (inlet)");
    case 0x0C: return T("Wärme (Vorlauf)", "Heat (inlet)");
    case 0x0D: return T("Wärme/Kälte", "Heat/cooling");
    case 0x0E: return T("Bus/System", "Bus/system");
    case 0x0F: return T("Unbekannt", "Unknown");
    case 0x10: return T("Bewässerungswasser", "Irrigation water");
    case 0x11: return T("Wasser-Datenlogger", "Water data logger");
    case 0x12: return T("Gas-Datenlogger", "Gas data logger");
    case 0x13: return T("Gas-Mengenumwerter", "Gas converter");
    case 0x14: return T("Brennwert", "Calorific value");
    case 0x15: return T("Heißwasser", "Hot water");
    case 0x16: return T("Kaltwasser", "Cold water");
    case 0x17: return T("Kalt-/Warmwasser", "Dual water");
    case 0x18: return T("Druck", "Pressure");
    case 0x19: return T("A/D-Wandler", "A/D converter");
    case 0x1A: return T("Rauchmelder", "Smoke detector");
    case 0x1B: return T("Raumsensor", "Room sensor");
    case 0x1C: return T("Gasmelder", "Gas detector");
    case 0x20: return T("Schalter (Strom)", "Breaker (electricity)");
    case 0x21: return T("Ventil (Gas/Wasser)", "Valve (gas/water)");
    case 0x25: return T("Kundenanzeige", "Customer unit");
    case 0x28: return T("Abwasser", "Waste water");
    case 0x29: return T("Müll", "Garbage");
    case 0x2A: return T("Kohlendioxid", "Carbon dioxide");
    case 0x30: return T("Servicegerät", "Service tool");
    case 0x31: return T("Kommunikations-Steuerung", "Communication controller");
    case 0x32: return T("Repeater (einseitig)", "Repeater (unidirectional)");
    case 0x33: return T("Repeater (beidseitig)", "Repeater (bidirectional)");
    case 0x35: return T("Funkwandler (Systemseite)", "Radio converter (system)");
    case 0x36: return T("Funkwandler (Zählerseite)", "Radio converter (meter)");
    case 0xFF: return T("beliebig", "any");
    default: return Fmt(T("reserviert (%02X)", "reserved (%02X)"), m);
    }
}

std::wstring StatusText(uint8_t s, bool de_, bool fixed)
{
    std::wstring t;
    auto add = [&](const wchar_t* x) { if (!t.empty()) t += L", "; t += x; };
    // In der festen Datenstruktur melden die unteren beiden Bits keinen Fehler: Bit 0 = Zaehler binaer, Bit 1 = Werte vom Stichtag
    switch (fixed ? 0 : s & 3) {
    case 1: add(T("Anwendung beschäftigt", "application busy")); break;
    case 2: add(T("Anwendungsfehler", "application error")); break;
    case 3: add(T("Alarm/abnormaler Zustand", "alarm/abnormal condition")); break;
    }
    if (s & 0x04) add(T("Batterie schwach", "power low"));
    if (s & 0x08) add(T("dauerhafter Fehler", "permanent error"));
    if (s & 0x10) add(T("vorübergehender Fehler", "temporary error"));
    if (s & 0xE0) add(Fmt(T("Herstellerbits %X", "manufacturer bits %X"), s >> 5).c_str());
    if (t.empty()) t = T("in Ordnung", "OK");
    if (fixed && (s & 0x02)) add(T("beide Werte vom Stichtag", "both values from the due date"));
    return t;
}

std::wstring BcdId(const uint8_t* p)
{
    std::wstring s;
    for (int i = 3; i >= 0; --i) {
        static const wchar_t h[] = L"0123456789ABCDEF";
        s += h[p[i] >> 4];
        s += h[p[i] & 15];
    }
    return s;
}

bool ParseBcdId(const std::wstring& in, uint8_t out[4], bool wild)
{
    std::wstring s;
    for (wchar_t c : in)
        if (c != L' ') s += (wchar_t)towupper(c);
    if (s.empty() || s.size() > 8) return false;
    while (s.size() < 8) s.insert(s.begin(), wild && s.find(L'F') != std::wstring::npos ? L'F' : L'0');
    for (int i = 0; i < 4; ++i) {
        uint8_t b = 0;
        for (int k = 0; k < 2; ++k) {
            wchar_t c = s[(3 - i) * 2 + k];
            int v;
            if (c >= L'0' && c <= L'9') v = c - L'0';
            else if (wild && c == L'F') v = 15;
            else return false;
            b = (uint8_t)((b << 4) | v);
        }
        out[i] = b;
    }
    return true;
}

Bytes SecondaryAddress::Encode() const
{
    return { id[0], id[1], id[2], id[3], (uint8_t)(man & 0xFF), (uint8_t)(man >> 8), version, medium };
}

std::wstring SecondaryAddress::Text() const
{
    return Fmt(L"%s %s v%02X m%02X", BcdId(id).c_str(), man == 0xFFFF ? L"???" : ManufacturerString(man).c_str(), version, medium);
}

std::wstring AddressText(const SecondaryAddress& s)
{
    std::wstring a = BcdId(s.id);
    a += s.man != 0xFFFF ? L" " + ManufacturerString(s.man) : L" *";
    a += s.version != 0xFF ? Fmt(L" %02X", s.version) : L" *";
    a += s.medium != 0xFF ? Fmt(L" %02X", s.medium) : L" *";
    return a;
}

bool HasWildcard(const uint8_t id[4])
{
    for (int i = 0; i < 4; ++i)
        if ((id[i] & 0x0F) == 0x0F || (id[i] >> 4) == 0x0F) return true;
    return false;
}

namespace {

// Feste Datenstruktur: Das Medium steckt in den je zwei oberen Bits der beiden Einheitenbytes (in beiden Modi LSB zuerst)
uint8_t FixedMediumCode(const Bytes& d) { return (uint8_t)((d[7] & 0xC0) >> 4 | (d[6] & 0xC0) >> 6); }

// Modus 2: mehrbytige Felder MSB zuerst. Die Medien A bis E der festen Datenstruktur meinen das auch bei CI 73 (M-Bus-Dokumentation 8.3.1)
bool MsbFirst(const Frame& f)
{
    if (f.ci == CI_RSP_FIX && f.data.size() >= 16) {
        const uint8_t m = FixedMediumCode(f.data);
        return m >= 0x0A && m <= 0x0E;
    }
    return f.ci == CI_RSP_VAR_MSB || f.ci == CI_RSP_FIX_MSB;
}

} // namespace

bool AddressFromResponse(const Frame& f, SecondaryAddress& s)
{
    s = SecondaryAddress{};
    if (f.type != FrameType::Long) return false;
    const Bytes& d = f.data;
    const bool var = (f.ci == CI_RSP_VAR || f.ci == CI_RSP_VAR_MSB) && d.size() >= 12;
    const bool fix = (f.ci == CI_RSP_FIX || f.ci == CI_RSP_FIX_MSB) && d.size() >= 16;
    if (!var && !fix) return false;
    const bool msb = MsbFirst(f);
    for (int k = 0; k < 4; ++k) s.id[k] = d[msb ? 3 - k : k];
    if (var) {
        s.man = msb ? (uint16_t)(d[4] << 8 | d[5]) : (uint16_t)(d[4] | d[5] << 8);
        s.version = d[6];
        s.medium = d[7];
    }
    return true;
}

bool Matches(const SecondaryAddress& select, const SecondaryAddress& have)
{
    for (int i = 0; i < 4; ++i)
        for (int sh = 0; sh < 8; sh += 4) {
            const int want = (select.id[i] >> sh) & 15;
            if (want != 15 && want != ((have.id[i] >> sh) & 15)) return false;
        }
    if (select.man != 0xFFFF && have.man != 0xFFFF && select.man != have.man) return false;
    if (select.version != 0xFF && have.version != 0xFF && select.version != have.version) return false;
    if (select.medium != 0xFF && have.medium != 0xFF && select.medium != have.medium) return false;
    return true;
}

std::wstring HexString(const uint8_t* p, size_t n)
{
    std::wstring s;
    s.reserve(n * 3);
    for (size_t i = 0; i < n; ++i) {
        if (i) s += L' ';
        s += Fmt(L"%02X", p[i]);
    }
    return s;
}

bool ParseHex(const std::wstring& in, Bytes& out)
{
    out.clear();
    int hi = -1;
    for (wchar_t c : in) {
        int v;
        if (c >= L'0' && c <= L'9') v = c - L'0';
        else if (c >= L'a' && c <= L'f') v = c - L'a' + 10;
        else if (c >= L'A' && c <= L'F') v = c - L'A' + 10;
        else if (c == L' ' || c == L',' || c == L':' || c == L'-' || c == L'\t' || c == L'\r' || c == L'\n') {
            if (hi >= 0) { out.push_back((uint8_t)hi); hi = -1; }
            continue;
        } else return false;
        if (hi < 0) hi = v;
        else { out.push_back((uint8_t)(hi * 16 + v)); hi = -1; }
    }
    if (hi >= 0) out.push_back((uint8_t)hi);
    return true;
}

bool ParseUInt(const std::wstring& s, unsigned long long& v, unsigned long long max)
{
    v = 0;
    const size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return false;
    for (size_t i = a, end = s.find_last_not_of(L" \t\r\n"); i <= end; ++i) {
        if (s[i] < L'0' || s[i] > L'9') return false;
        const unsigned d = (unsigned)(s[i] - L'0');
        if (v > (~0ULL - d) / 10) return false;               // passt nicht in 64 Bit
        v = v * 10 + d;
    }
    return v <= max;
}

std::wstring FunctionName(int f, bool de_)
{
    switch (f) {
    case 1: return T("Maximum", "maximum");
    case 2: return T("Minimum", "minimum");
    case 3: return T("Fehlerwert", "value during error");
    default: return T("Momentanwert", "instantaneous");
    }
}

Bytes CmdSetPrimary(uint8_t a) { return { 0x01, 0x7A, a }; }
Bytes CmdSetId(const uint8_t id[4]) { return { 0x0C, 0x79, id[0], id[1], id[2], id[3] }; }
Bytes CmdSetSecondary(const SecondaryAddress& s)
{
    Bytes b = { 0x07, 0x79 };
    Bytes e = s.Encode();
    b.insert(b.end(), e.begin(), e.end());
    return b;
}

// ================================================================== Anwendungsschicht

namespace {

// Ziffernfolge mit Zehnerexponent exakt als Text (ohne Rundungsfehler)
std::wstring ScaledDigits(std::wstring d, bool neg, int exp10, bool de_)
{
    const size_t nz = d.find_first_not_of(L'0');
    if (nz == std::wstring::npos) d = L"0";
    else d.erase(0, nz);
    if (exp10 > 0 && d != L"0") d.append((size_t)exp10, L'0');
    else if (exp10 < 0) {
        size_t dec = (size_t)-exp10;
        if (d.size() <= dec) d.insert(0, dec - d.size() + 1, L'0');
        d.insert(d.size() - dec, 1, de_ ? L',' : L'.');
    }
    return neg ? L"-" + d : d;
}

std::wstring Scaled(long long raw, int exp10, bool de_)
{
    const bool neg = raw < 0;
    return ScaledDigits(std::to_wstring(neg ? 0ULL - (unsigned long long)raw : (unsigned long long)raw), neg, exp10, de_);
}

struct Unit {
    std::wstring name, unit;
    int exp = 0;           // Zehnerexponent bezogen auf "unit"
    bool date = false, dateTime = false, timeOnly = false, ident = false, text = false, duration = false;
    bool known = true;
};

const wchar_t* DurationUnit(int nn, bool de_)
{
    switch (nn & 3) {
    case 0: return T("s", "s");
    case 1: return T("min", "min");
    case 2: return T("h", "h");
    default: return T("Tage", "days");
    }
}

// Primaere VIF (EN 13757-3, Tabelle "primary VIF-codes")
Unit PrimaryVif(uint8_t v, bool de_)
{
    Unit u;
    const uint8_t c = v & 0x7F;
    const int n3 = c & 7, n2 = c & 3;
    if (c <= 0x07) { u = { T("Energie", "Energy"), L"kWh", n3 - 6 }; }
    else if (c <= 0x0F) { u = { T("Energie", "Energy"), L"kJ", n3 - 3 }; }
    else if (c <= 0x17) { u = { T("Volumen", "Volume"), L"m³", n3 - 6 }; }
    else if (c <= 0x1F) { u = { T("Masse", "Mass"), L"kg", n3 - 3 }; }
    else if (c <= 0x23) { u = { T("Einschaltdauer", "On time"), DurationUnit(n2, de_), 0 }; u.duration = true; }
    else if (c <= 0x27) { u = { T("Betriebsdauer", "Operating time"), DurationUnit(n2, de_), 0 }; u.duration = true; }
    else if (c <= 0x2F) { u = { T("Leistung", "Power"), L"kW", n3 - 6 }; }
    else if (c <= 0x37) { u = { T("Leistung", "Power"), L"kJ/h", n3 - 3 }; }
    else if (c <= 0x3F) { u = { T("Volumenstrom", "Volume flow"), L"m³/h", n3 - 6 }; }
    else if (c <= 0x47) { u = { T("Volumenstrom", "Volume flow"), L"m³/min", n3 - 7 }; }
    else if (c <= 0x4F) { u = { T("Volumenstrom", "Volume flow"), L"m³/s", n3 - 9 }; }
    else if (c <= 0x57) { u = { T("Massestrom", "Mass flow"), L"kg/h", n3 - 3 }; }
    else if (c <= 0x5B) { u = { T("Vorlauftemperatur", "Flow temperature"), L"°C", n2 - 3 }; }
    else if (c <= 0x5F) { u = { T("Rücklauftemperatur", "Return temperature"), L"°C", n2 - 3 }; }
    else if (c <= 0x63) { u = { T("Temperaturdifferenz", "Temperature difference"), L"K", n2 - 3 }; }
    else if (c <= 0x67) { u = { T("Außentemperatur", "External temperature"), L"°C", n2 - 3 }; }
    else if (c <= 0x6B) { u = { T("Druck", "Pressure"), L"bar", n2 - 3 }; }
    else if (c == 0x6C) { u = { T("Datum", "Date"), L"" }; u.date = true; }
    else if (c == 0x6D) { u = { T("Datum und Uhrzeit", "Date and time"), L"" }; u.dateTime = true; }
    else if (c == 0x6E) { u = { T("Heizkostenverteiler", "H.C.A. units"), T("Einheiten", "units"), 0 }; }
    else if (c <= 0x73) { u = { T("Mittelungsdauer", "Averaging duration"), DurationUnit(n2, de_), 0 }; u.duration = true; }
    else if (c <= 0x77) { u = { T("Aktualitätsdauer", "Actuality duration"), DurationUnit(n2, de_), 0 }; u.duration = true; }
    else if (c == 0x78) { u = { T("Fabrikationsnummer", "Fabrication no."), L"" }; u.ident = true; }
    else if (c == 0x79) { u = { T("Kennung (ID)", "Identification"), L"" }; u.ident = true; }
    else if (c == 0x7A) { u = { T("Busadresse", "Bus address"), L"" }; u.ident = true; }
    else if (c == 0x7C) { u = { T("Klartext-Einheit", "Plain text unit"), L"" }; u.text = true; }
    else if (c == 0x7E) { u = { T("beliebige VIF", "Any VIF"), L"" }; }
    else if (c == 0x7F) { u = { T("herstellerspezifisch", "Manufacturer specific"), L"" }; u.known = false; }
    else { u = { Fmt(T("VIF %02X", "VIF %02X"), c), L"" }; u.known = false; }
    return u;
}

// Einheitencodes der festen Datenstruktur (M-Bus-Dokumentation 8.3.2). counter: 1 oder 2, fuer Codes ohne Groesse
Unit FixedUnit(uint8_t c, int counter, bool de_)
{
    struct E { char q; const wchar_t* unit; int exp; };
    static const E tab[] = {                             // ab 02 je drei Codes fuer das 1-, 10- und 100-fache
        { 'E', L"kWh", -3 }, { 'E', L"kWh", 0 }, { 'E', L"MWh", 0 }, { 'E', L"kJ", 0 }, { 'E', L"MJ", 0 }, { 'E', L"GJ", 0 },
        { 'P', L"kW", -3 }, { 'P', L"kW", 0 }, { 'P', L"MW", 0 }, { 'P', L"kJ/h", 0 }, { 'P', L"MJ/h", 0 }, { 'P', L"GJ/h", 0 },
        { 'V', L"m³", -6 }, { 'V', L"m³", -3 }, { 'V', L"m³", 0 }, { 'F', L"m³/h", -6 }, { 'F', L"m³/h", -3 }, { 'F', L"m³/h", 0 },
    };
    Unit u;
    if (c >= 0x02 && c <= 0x37) {
        const E& e = tab[(c - 2) / 3];
        u = { e.q == 'E' ? T("Energie", "Energy") : e.q == 'P' ? T("Leistung", "Power") : e.q == 'V' ? T("Volumen", "Volume") : T("Volumenstrom", "Volume flow"),
              e.unit, e.exp + (c - 2) % 3 };
    } else if (c <= 0x01) {                              // Ziffern zeigen, wie sie kommen: Ihre Anordnung beschreibt die Dokumentation nicht
        u = { c ? T("Datum", "Date") : T("Zeit", "Time"), c ? T("T,M,J", "D,M,Y") : L"h,m,s" };
        u.ident = true;
    } else if (c == 0x38) u = { T("Temperatur", "Temperature"), L"°C", -3 };
    else if (c == 0x39) u = { T("Heizkostenverteiler", "H.C.A. units"), T("Einheiten", "units"), 0 };
    else {
        u = { Fmt(T("Zähler %d", "Counter %d"), counter), c == 0x3F ? L"" : Fmt(T("Einheitencode %02X", "unit code %02X"), c) };
        u.known = c == 0x3F;                             // 3F: ohne Einheit
    }
    return u;
}

// Erweiterungstabelle nach VIF 0xFD
Unit ExtVifFD(uint8_t v, bool de_)
{
    Unit u;
    const uint8_t c = v & 0x7F;
    const int n2 = c & 3;
    if (c <= 0x03) u = { T("Guthaben", "Credit"), T("Währungseinheiten", "currency units"), n2 - 3 };
    else if (c <= 0x07) u = { T("Belastung", "Debit"), T("Währungseinheiten", "currency units"), n2 - 3 };
    else {
        struct E { uint8_t c; const wchar_t* de; const wchar_t* en; bool ident; };
        static const E tab[] = {
            { 0x08, L"Zugriffsnummer", L"Access number", true }, { 0x09, L"Medium", L"Medium", true },
            { 0x0A, L"Hersteller", L"Manufacturer", true }, { 0x0B, L"Parametersatz-Kennung", L"Parameter set ID", true },
            { 0x0C, L"Modell/Version", L"Model/version", true }, { 0x0D, L"Hardwareversion", L"Hardware version", true },
            { 0x0E, L"Firmwareversion", L"Firmware version", true }, { 0x0F, L"Softwareversion", L"Software version", true },
            { 0x10, L"Kundenstandort", L"Customer location", true }, { 0x11, L"Kunde", L"Customer", true },
            { 0x12, L"Zugangscode Benutzer", L"Access code user", true }, { 0x13, L"Zugangscode Betreiber", L"Access code operator", true },
            { 0x14, L"Zugangscode Systembetreiber", L"Access code system operator", true }, { 0x15, L"Zugangscode Entwickler", L"Access code developer", true },
            { 0x16, L"Passwort", L"Password", true }, { 0x17, L"Fehlerflags", L"Error flags", true }, { 0x18, L"Fehlermaske", L"Error mask", true },
            { 0x1A, L"Digitalausgang", L"Digital output", true }, { 0x1B, L"Digitaleingang", L"Digital input", true },
            { 0x1C, L"Baudrate", L"Baud rate", true }, { 0x1D, L"Antwortverzögerung (Bitzeiten)", L"Response delay (bit times)", true },
            { 0x1E, L"Wiederholungen", L"Retry", true }, { 0x20, L"Erster Speicher (zyklisch)", L"First storage (cyclic)", true },
            { 0x21, L"Letzter Speicher (zyklisch)", L"Last storage (cyclic)", true }, { 0x22, L"Speicherblockgröße", L"Size of storage block", true },
            { 0x30, L"Tarifbeginn", L"Start of tariff", true }, { 0x3A, L"dimensionslos", L"Dimensionless", true },
            { 0x60, L"Rücksetzzähler", L"Reset counter", true }, { 0x61, L"Kumulationszähler", L"Cumulation counter", true },
            { 0x62, L"Steuersignal", L"Control signal", true }, { 0x63, L"Wochentag", L"Day of week", true },
            { 0x64, L"Kalenderwoche", L"Week number", true }, { 0x65, L"Tageswechsel-Zeitpunkt", L"Time point of day change", true },
            { 0x66, L"Parameter-Aktivierung", L"State of parameter activation", true }, { 0x67, L"Lieferanten-Info", L"Special supplier information", true },
            { 0x70, L"Batteriewechsel", L"Date and time of battery change", true },
        };
        for (const E& e : tab)
            if (e.c == c) { u.name = de_ ? e.de : e.en; u.ident = e.ident; return u; }
        if (c >= 0x24 && c <= 0x27) { u = { T("Speicherintervall", "Storage interval"), DurationUnit(c, de_), 0 }; u.duration = true; }
        else if (c == 0x28) u = { T("Speicherintervall", "Storage interval"), T("Monate", "months"), 0 };
        else if (c == 0x29) u = { T("Speicherintervall", "Storage interval"), T("Jahre", "years"), 0 };
        else if (c >= 0x2C && c <= 0x2F) { u = { T("Dauer seit letzter Auslesung", "Duration since last readout"), DurationUnit(c, de_), 0 }; u.duration = true; }
        else if (c >= 0x31 && c <= 0x33) { u = { T("Tarifdauer", "Duration of tariff"), DurationUnit(c, de_), 0 }; u.duration = true; }
        else if (c >= 0x34 && c <= 0x37) { u = { T("Tarifperiode", "Period of tariff"), DurationUnit(c, de_), 0 }; u.duration = true; }
        else if (c >= 0x40 && c <= 0x4F) u = { T("Spannung", "Voltage"), L"V", (c & 15) - 9 };
        else if (c >= 0x50 && c <= 0x5F) u = { T("Strom", "Current"), L"A", (c & 15) - 12 };
        else if (c >= 0x68 && c <= 0x6B) u = { T("Dauer seit letzter Kumulation", "Duration since last cumulation"), (c & 3) == 0 ? L"h" : (c & 3) == 1 ? T("Tage", "days") : (c & 3) == 2 ? T("Monate", "months") : T("Jahre", "years"), 0 };
        else if (c >= 0x6C && c <= 0x6F) u = { T("Betriebszeit Batterie", "Operating time battery"), (c & 3) == 0 ? L"h" : (c & 3) == 1 ? T("Tage", "days") : (c & 3) == 2 ? T("Monate", "months") : T("Jahre", "years"), 0 };
        else if (c == 0x74) u = { T("Batterie-Restlaufzeit", "Remaining battery life"), T("Tage", "days"), 0 };
        else { u = { Fmt(L"VIF FD %02X", c), L"" }; u.known = false; }
    }
    return u;
}

// Erweiterungstabelle nach VIF 0xFB
Unit ExtVifFB(uint8_t v, bool de_)
{
    const uint8_t c = v & 0x7F;
    const int n1 = c & 1, n2 = c & 3;
    Unit u;
    if (c <= 0x01) u = { T("Energie", "Energy"), L"MWh", n1 - 1 };
    else if (c >= 0x08 && c <= 0x09) u = { T("Energie", "Energy"), L"GJ", n1 - 1 };
    else if (c >= 0x10 && c <= 0x11) u = { T("Volumen", "Volume"), L"m³", n1 + 2 };
    else if (c >= 0x18 && c <= 0x19) u = { T("Masse", "Mass"), L"t", n1 + 2 };
    else if (c == 0x21) u = { T("Volumen", "Volume"), L"ft³", -1 };
    else if (c == 0x22 || c == 0x23) u = { T("Volumen", "Volume"), L"US-Gallonen", c == 0x22 ? -1 : 0 };
    else if (c >= 0x28 && c <= 0x29) u = { T("Leistung", "Power"), L"MW", n1 - 1 };
    else if (c >= 0x30 && c <= 0x31) u = { T("Leistung", "Power"), L"GJ/h", n1 - 1 };
    else if (c >= 0x58 && c <= 0x5B) u = { T("Vorlauftemperatur", "Flow temperature"), L"°F", n2 - 3 };
    else if (c >= 0x5C && c <= 0x5F) u = { T("Rücklauftemperatur", "Return temperature"), L"°F", n2 - 3 };
    else if (c >= 0x60 && c <= 0x63) u = { T("Temperaturdifferenz", "Temperature difference"), L"°F", n2 - 3 };
    else if (c >= 0x64 && c <= 0x67) u = { T("Außentemperatur", "External temperature"), L"°F", n2 - 3 };
    else if (c >= 0x70 && c <= 0x73) u = { T("Kalt/Warm-Grenztemperatur", "Cold/warm temperature limit"), L"°F", n2 - 3 };
    else if (c >= 0x74 && c <= 0x77) u = { T("Kalt/Warm-Grenztemperatur", "Cold/warm temperature limit"), L"°C", n2 - 3 };
    else if (c >= 0x78) u = { T("Kumulierte Maximalleistung", "Cumulative count max power"), L"kW", (c & 7) - 6 };
    else { u = { Fmt(L"VIF FB %02X", c), L"" }; u.known = false; }
    return u;
}

// Kombinierbare VIFE (Ergaenzungen)
std::wstring VifeText(uint8_t e, bool de_)
{
    const uint8_t c = e & 0x7F;
    if (c <= 0x1F) return Fmt(T("Fehlercode %02X", "error code %02X"), c);
    switch (c) {
    case 0x20: return T("pro Sekunde", "per second");
    case 0x21: return T("pro Minute", "per minute");
    case 0x22: return T("pro Stunde", "per hour");
    case 0x23: return T("pro Tag", "per day");
    case 0x24: return T("pro Woche", "per week");
    case 0x25: return T("pro Monat", "per month");
    case 0x26: return T("pro Jahr", "per year");
    case 0x27: return T("pro Umdrehung/Messung", "per revolution/measurement");
    case 0x28: case 0x29: return Fmt(T("Inkrement je Eingangspuls (Kanal %d)", "increment per input pulse (channel %d)"), c & 1);
    case 0x2A: case 0x2B: return Fmt(T("Inkrement je Ausgangspuls (Kanal %d)", "increment per output pulse (channel %d)"), c & 1);
    case 0x2C: return T("pro Liter", "per litre");
    case 0x2D: return T("pro m³", "per m³");
    case 0x2E: return T("pro kg", "per kg");
    case 0x2F: return T("pro K", "per K");
    case 0x30: return T("pro kWh", "per kWh");
    case 0x31: return T("pro GJ", "per GJ");
    case 0x32: return T("pro kW", "per kW");
    case 0x33: return T("pro (K·l)", "per (K·l)");
    case 0x34: return T("pro V", "per V");
    case 0x35: return T("pro A", "per A");
    case 0x36: return T("mal s", "multiplied by s");
    case 0x37: return T("mal s/V", "multiplied by s/V");
    case 0x38: return T("mal s/A", "multiplied by s/A");
    case 0x39: return T("Startdatum/-zeit von", "start date(/time) of");
    case 0x3A: return T("unkorrigierte Einheit", "uncorrected unit");
    case 0x3B: return T("nur positive Kumulation", "accumulation only if positive");
    case 0x3C: return T("nur negative Kumulation (Betrag)", "accumulation of abs value only if negative");
    case 0x7E: return T("Zukunftswert", "future value");
    case 0x7F: return T("herstellerspezifisch", "manufacturer specific");
    }
    if ((c & 0x7B) == 0x40) return (c & 4) ? T("oberer Grenzwert", "upper limit value") : T("unterer Grenzwert", "lower limit value");
    if ((c & 0x7B) == 0x41) return (c & 4) ? T("Anzahl Überschreitungen oberer Grenzwert", "number of exceeds of upper limit") : T("Anzahl Unterschreitungen unterer Grenzwert", "number of exceeds of lower limit");
    if ((c & 0x72) == 0x42) return T("Zeitpunkt Grenzwertverletzung", "date/time of limit exceed");
    if ((c & 0x70) == 0x50) return T("Dauer der Grenzwertverletzung", "duration of limit exceed");
    if ((c & 0x78) == 0x60) return T("Dauer von", "duration of");
    if ((c & 0x7A) == 0x68 || (c & 0x7A) == 0x6A) return T("Zeitpunkt von", "date/time of");
    if ((c & 0x7C) == 0x78) return Fmt(T("additive Korrektur 10^%d", "additive correction constant 10^%d"), (c & 3) - 3);
    return Fmt(L"VIFE %02X", c);
}

std::wstring DateG(const uint8_t* p)
{
    int day = p[0] & 0x1F, mon = p[1] & 0x0F, yr = ((p[0] & 0xE0) >> 5) | ((p[1] & 0xF0) >> 1);
    if (day == 0 && mon == 0) return L"--.--.----";
    return Fmt(L"%02d.%02d.%04d", day, mon, yr < 81 ? 2000 + yr : 1900 + yr);
}

std::wstring DateF(const uint8_t* p, bool de_)
{
    int mi = p[0] & 0x3F, h = p[1] & 0x1F, day = p[2] & 0x1F, mon = p[3] & 0x0F;
    int yr = ((p[2] & 0xE0) >> 5) | ((p[3] & 0xF0) >> 1);
    std::wstring s = Fmt(L"%02d.%02d.%04d %02d:%02d", day, mon, yr < 81 ? 2000 + yr : 1900 + yr, h, mi);
    if (p[0] & 0x80) s += T(" (ungültig)", " (invalid)");
    if (p[1] & 0x80) s += T(" Sommerzeit", " DST");
    return s;
}

std::wstring DateI(const uint8_t* p, bool de_)
{
    int sec = p[0] & 0x3F, mi = p[1] & 0x3F, h = p[2] & 0x1F, day = p[3] & 0x1F, mon = p[4] & 0x0F;
    int yr = ((p[3] & 0xE0) >> 5) | ((p[4] & 0xF0) >> 1);
    std::wstring s = Fmt(L"%02d.%02d.%04d %02d:%02d:%02d", day, mon, yr < 81 ? 2000 + yr : 1900 + yr, h, mi, sec);
    if (p[1] & 0x80) s += T(" (ungültig)", " (invalid)");
    return s;
}

// BCD (LSB zuerst). Fh in der hoechsten Stelle = negatives Vorzeichen. Andere Hex-Stellen = Fehler.
bool Bcd(const uint8_t* p, size_t n, long long& v, std::wstring& raw)
{
    raw.clear();
    v = 0;
    bool neg = false, ok = true;
    for (size_t i = n; i-- > 0;) {
        int hi = p[i] >> 4, lo = p[i] & 15;
        if (i == n - 1 && hi == 0xF) { neg = true; hi = 0; }
        if (hi > 9 || lo > 9) ok = false;
        v = v * 100 + hi * 10 + lo;
        raw += Fmt(L"%X%X", p[i] >> 4, p[i] & 15);
    }
    if (neg) v = -v;
    return ok;
}

long long IntLE(const uint8_t* p, size_t n)
{
    unsigned long long u = 0;
    for (size_t i = n; i-- > 0;) u = (u << 8) | p[i];
    if (n < 8 && (u >> (n * 8 - 1)) & 1) u |= ~0ULL << (n * 8);      // Vorzeichen erweitern
    return (long long)u;
}

} // namespace

bool DecodeResponse(const Frame& f, Telegram& t, bool de_)
{
    t = Telegram{};
    t.address = f.a;
    if (f.type != FrameType::Long) {
        t.error = T("kein Antwort-Datentelegramm", "not a data response");
        return false;
    }
    const Bytes& d = f.data;
    size_t i = 0;
    const uint8_t ci = f.ci;
    const bool msb = MsbFirst(f);
    SecondaryAddress sa;
    if (ci == CI_RSP_FIX || ci == CI_RSP_FIX_MSB) {
        // feste Datenstruktur: ID(4) Zugriff(1) Status(1) Medium/Einheit(2) Zaehler1(4) Zaehler2(4)
        if (d.size() < 16) { t.error = T("feste Datenstruktur zu kurz", "fixed structure too short"); return false; }
        t.h.present = t.h.fixed = true;
        AddressFromResponse(f, sa);
        memcpy(t.h.id, sa.id, 4);
        t.h.idText = BcdId(t.h.id);
        t.h.access = d[4];
        t.h.status = d[5];
        // Statusbits der festen Struktur (M-Bus-Dokumentation 6.2, Bild 16): Bit 0 = beide Zaehler binaer mit Vorzeichen statt BCD,
        // Bit 1 = beide vom Stichtag statt aktuell. libmbus sucht sie in den Bits 7 und 6; die sind herstellerspezifisch
        const bool binary = d[5] & 0x01, stored = d[5] & 0x02;
        // Medien: 0 bis 8 wie in der variablen Struktur, A bis E = Gas, Waerme, Warmwasser, Wasser, Heizkostenverteiler im Modus 2, 9 und F reserviert
        static const uint8_t media[16] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0F, 0x03, 0x04, 0x06, 0x07, 0x08, 0x0F };
        t.h.medium = media[FixedMediumCode(d)];
        const uint8_t code[2] = { (uint8_t)(d[6] & 0x3F), (uint8_t)(d[7] & 0x3F) };
        for (int k = 0; k < 2; ++k) {
            Record r;
            r.data.assign(d.begin() + 8 + k * 4, d.begin() + 12 + k * 4);
            if (msb) std::reverse(r.data.begin(), r.data.end());
            const bool same = code[k] == 0x3E && code[1 - k] != 0x3E;              // Einheit wie der andere Zaehler, aber Stichtagswert
            r.fixedUnit = code[same ? 1 - k : k];
            r.storage = stored || same;
            const Unit u = FixedUnit(r.fixedUnit, k + 1, de_);
            r.name = u.name;
            r.unit = u.unit;
            long long v = 0;
            std::wstring raw;
            if (binary) v = IntLE(r.data.data(), 4);
            else r.unreadable = !Bcd(r.data.data(), 4, v, raw);
            if (r.unreadable) r.value = raw + T(" (BCD-Fehler)", " (BCD error)");
            else if (u.ident) r.value = binary ? std::to_wstring(v) : raw;
            else {
                r.value = Scaled(v, u.exp, de_);
                r.numeric = true;
                r.number = (double)v * std::pow(10.0, u.exp);
            }
            r.note = Fmt(r.storage ? T("Zähler %d, Stichtagswert", "counter %d, due-date value") : T("Zähler %d", "counter %d"), k + 1);
            t.records.push_back(r);
        }
        return true;
    }
    if (ci == CI_RSP_VAR || ci == CI_RSP_VAR_MSB) {
        if (d.size() < 12) { t.error = T("Datenkopf zu kurz", "header too short"); return false; }
        t.h.present = true;
        AddressFromResponse(f, sa);
        memcpy(t.h.id, sa.id, 4);
        t.h.idText = BcdId(t.h.id);
        t.h.man = sa.man;
        t.h.version = sa.version;
        t.h.medium = sa.medium;
        t.h.access = d[8];
        t.h.status = d[9];
        t.h.signature = msb ? (uint16_t)(d[10] << 8 | d[11]) : (uint16_t)(d[10] | d[11] << 8);
        i = 12;
    } else if (ci == CI_RSP_VAR_SHORT) {
        if (d.size() < 4) { t.error = T("Datenkopf zu kurz", "header too short"); return false; }
        t.h.access = d[0];
        t.h.status = d[1];
        t.h.signature = (uint16_t)(d[2] | d[3] << 8);
        i = 4;
    } else if (ci == CI_RSP_VAR_NOHDR) {
        i = 0;
    } else {
        t.error = Fmt(T("unbekanntes CI-Feld %02X", "unknown CI field %02X"), ci);
        return false;
    }

    while (i < d.size()) {
        const uint8_t dif = d[i];
        if (dif == 0x2F) { ++i; continue; }                  // Fuellbyte
        if (dif == 0x0F || dif == 0x1F) {                     // Herstellerdaten bis zum Ende
            t.moreFollows = dif == 0x1F;
            t.manufacturerData.assign(d.begin() + i + 1, d.end());
            break;
        }
        Record r;
        r.dib.push_back(dif);
        ++i;
        r.function = (dif >> 4) & 3;
        r.storage = (dif >> 6) & 1;
        int sbit = 1, tbit = 0, ubit = 0;
        uint8_t last = dif;
        while ((last & 0x80) && i < d.size()) {
            last = d[i++];
            r.dib.push_back(last);
            r.storage |= (uint64_t)(last & 0x0F) << sbit;
            sbit += 4;
            r.tariff |= ((last >> 4) & 3) << tbit;
            tbit += 2;
            r.subunit |= ((last >> 6) & 1) << ubit;
            ubit += 1;
        }
        if (last & 0x80) { t.error = T("DIFE über Telegrammende", "DIFE past end"); break; }
        if (i >= d.size()) { t.error = T("VIF fehlt", "VIF missing"); break; }

        // VIF/VIFE
        uint8_t vif = d[i++];
        r.vib.push_back(vif);
        Unit u;
        std::wstring plain;
        std::vector<uint8_t> vifes;
        if (vif == 0xFD || vif == 0xFB) {
            if (i >= d.size()) { t.error = T("VIFE fehlt", "VIFE missing"); break; }
            uint8_t x = d[i++];
            r.vib.push_back(x);
            u = vif == 0xFD ? ExtVifFD(x, de_) : ExtVifFB(x, de_);
            uint8_t l = x;
            while ((l & 0x80) && i < d.size()) { l = d[i++]; r.vib.push_back(l); vifes.push_back(l); }
        } else {
            uint8_t l = vif;
            if ((vif & 0x7F) == 0x7C) {
                // Klartext-VIF: Laenge + ASCII (rueckwaerts gespeichert, im Modus 2 vorwaerts), erst danach ggf. die VIFE
                if (i >= d.size()) { t.error = T("Klartext-VIF unvollständig", "plain text VIF incomplete"); break; }
                size_t n = d[i++];
                if (i + n > d.size()) { t.error = T("Klartext-VIF unvollständig", "plain text VIF incomplete"); break; }
                for (size_t k = 0; k < n; ++k) plain += (wchar_t)d[msb ? i + k : i + n - 1 - k];
                i += n;
            }
            u = PrimaryVif(vif, de_);
            if (!plain.empty()) u.name = plain;
            while ((l & 0x80) && i < d.size()) { l = d[i++]; r.vib.push_back(l); vifes.push_back(l); }
        }
        if ((vif & 0x7F) == 0x7F && !vifes.empty()) {
            // VIF 7F/FF: die folgenden VIFE sind herstellerspezifisch (EN 13757-3), nicht nach der Normtabelle deuten
            r.note = T("herstellerspezifische VIFE ", "manufacturer-specific VIFE ") + HexString(vifes);
            vifes.clear();
        }
        for (uint8_t e : vifes) {
            const uint8_t x = e & 0x7F;
            if (x == 0x7D || (x & 0x78) == 0x70) {           // Korrekturfaktor 1000 bzw. 10^-6 bis 10^1: gleich einrechnen
                u.exp += x == 0x7D ? 3 : (x & 7) - 6;
                continue;
            }
            if (!r.note.empty()) r.note += L"; ";
            r.note += VifeText(e, de_);
            if (x == 0x7F) break;            // Rest herstellerspezifisch
        }

        // Datenlaenge
        size_t len = 0;
        const int df = dif & 0x0F;
        switch (df) {
        case 0x0: len = 0; break;
        case 0x1: len = 1; break;
        case 0x2: len = 2; break;
        case 0x3: len = 3; break;
        case 0x4: len = 4; break;
        case 0x5: len = 4; break;
        case 0x6: len = 6; break;
        case 0x7: len = 8; break;
        case 0x8: len = 0; break;
        case 0x9: len = 1; break;
        case 0xA: len = 2; break;
        case 0xB: len = 3; break;
        case 0xC: len = 4; break;
        case 0xD:
            if (i >= d.size()) { t.error = T("LVAR fehlt", "LVAR missing"); goto done; }
            {
                const uint8_t lv = d[i++];
                r.data.push_back(lv);
                if (lv <= 0xBF) len = lv;                      // Text
                else if (lv <= 0xDF) len = lv & 0x0F;          // BCD mit zwei Stellen je Byte: C0-CF positiv, D0-DF negativ
                else if (lv <= 0xEF) len = lv - 0xE0;          // binaer
                else {
                    // F0-FF: aeltere und neuere Fassungen der Norm meinen verschiedene Laengen. Geraten verschoebe es
                    // alle folgenden Datensaetze, also hier aufhoeren.
                    t.error = Fmt(T("Längenangabe LVAR %02X nicht auswertbar", "length LVAR %02X cannot be evaluated"), lv);
                    t.records.push_back(r);
                    goto done;
                }
            }
            break;
        case 0xE: len = 6; break;
        default: len = 0; break;
        }
        if (i + len > d.size()) { t.error = T("Datensatz über Telegrammende", "record past end"); t.records.push_back(r); break; }
        {
            Bytes val(d.begin() + i, d.begin() + i + len);
            if (msb) std::reverse(val.begin(), val.end());
            const uint8_t* p = val.data();
            i += len;
            if (df != 0xD) r.data = val;
            else r.data.insert(r.data.end(), val.begin(), val.end());
            r.name = u.name;
            r.unit = u.unit;

            std::wstring value;
            if (df == 0x0) value = T("(keine Daten)", "(no data)");
            else if (df == 0x8) value = T("(Auswahl zum Auslesen)", "(selection for readout)");
            else if (df == 0xD) {
                uint8_t lv = r.data.empty() ? 0 : r.data[0];
                if (lv <= 0xBF) { for (size_t k = len; k-- > 0;) value += (wchar_t)p[k]; }
                else if (lv <= 0xDF) {
                    // bis zu 30 Stellen: als Ziffernfolge, nicht als 64-Bit-Zahl
                    std::wstring raw;
                    for (size_t k = len; k-- > 0;) raw += Fmt(L"%02X", p[k]);
                    if (raw.find_first_not_of(L"0123456789") != std::wstring::npos) {
                        value = raw + T(" (BCD-Fehler)", " (BCD error)");
                        r.unreadable = !u.ident;
                    } else if (u.ident) value = raw;
                    else if (len) {
                        value = ScaledDigits(raw, lv >= 0xD0, u.exp, de_);
                        r.numeric = true;
                        r.number = wcstod(raw.c_str(), nullptr) * (lv >= 0xD0 ? -1.0 : 1.0) * std::pow(10.0, u.exp);
                    }
                } else value = HexString(p, len);
            } else if (u.date && len == 2) value = DateG(p);
            else if (u.dateTime && len == 4) value = DateF(p, de_);
            else if (u.dateTime && len == 6) value = DateI(p, de_);
            else if (u.ident && df >= 0x9 && df <= 0xC) {
                long long v; std::wstring raw;
                Bcd(p, len, v, raw);
                value = raw;
            } else if (df == 0x5) {
                float fv;
                memcpy(&fv, p, 4);
                r.numeric = true;
                r.number = fv * std::pow(10.0, u.exp);
                value = Fmt(L"%.7g", r.number);
                if (de_) std::replace(value.begin(), value.end(), L'.', L',');
            } else if ((df >= 0x9 && df <= 0xC) || df == 0xE) {
                long long v; std::wstring raw;
                if (Bcd(p, len, v, raw)) {
                    value = Scaled(v, u.exp, de_);
                    r.numeric = true;
                    r.number = (double)v * std::pow(10.0, u.exp);
                } else {
                    value = raw + T(" (BCD-Fehler)", " (BCD error)");
                    r.unreadable = true;
                }
            } else {
                long long v = IntLE(p, len);
                if (u.ident) {
                    if ((vif & 0x7F) == 0x7A || ((vif == 0xFD) && r.vib.size() > 1 && ((r.vib[1] & 0x7F) <= 0x0F)))
                        value = std::to_wstring(len == 1 ? (long long)p[0] : (long long)(unsigned long long)v);
                    else if (vif == 0xFD && r.vib.size() > 1 && (r.vib[1] & 0x7F) == 0x17)
                        value = Fmt(L"%llX", (unsigned long long)v & ((len >= 8) ? ~0ULL : ((1ULL << (len * 8)) - 1)));
                    else value = std::to_wstring((unsigned long long)v & ((len >= 8) ? ~0ULL : ((1ULL << (len * 8)) - 1)));
                } else {
                    value = Scaled(v, u.exp, de_);
                    r.numeric = true;
                    r.number = (double)v * std::pow(10.0, u.exp);
                }
            }
            r.value = value;
        }
        t.records.push_back(r);
    }
done:
    return t.error.empty();
}

} // namespace mbus
