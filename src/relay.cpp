// MBusConfBox - Relay-Impulsadapter (siehe relay.h)
#include "relay.h"
#include <cstdio>
#include <cwchar>

namespace relay {

namespace {

#define TR(d, e) (de ? L##d : L##e)

const uint16_t kRel = 0x48AC;                        // "REL"

uint64_t Bcd(const Bytes& b)
{
    uint64_t v = 0;
    for (size_t i = b.size(); i-- > 0;) v = v * 100 + (b[i] >> 4) * 10 + (b[i] & 15);
    return v;
}

bool Digits(const Bytes& b)                          // nur Dezimalziffern?
{
    for (uint8_t x : b)
        if ((x >> 4) > 9 || (x & 15) > 9) return false;
    return true;
}

uint64_t Bin(const Bytes& b)
{
    uint64_t v = 0;
    for (size_t i = b.size(); i-- > 0;) v = v << 8 | b[i];
    return v;
}

void PutBcd(Bytes& out, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i) {
        uint8_t lo = (uint8_t)(v % 10);
        v /= 10;
        uint8_t hi = (uint8_t)(v % 10);
        v /= 10;
        out.push_back((uint8_t)(hi << 4 | lo));
    }
}

Date TypeF(const Bytes& b)
{
    Date d;
    if (b.size() < 4 || (b[0] & 0x80)) return d;
    d.minute = b[0] & 0x3F;
    d.hour = b[1] & 0x1F;
    d.day = b[2] & 0x1F;
    d.month = b[3] & 0x0F;
    d.year = 2000 + (((b[2] & 0xE0) >> 5) | ((b[3] & 0xF0) >> 1));
    d.valid = d.day >= 1 && d.day <= 31 && d.month >= 1 && d.month <= 12 && d.minute < 60 && d.hour < 24 && d.year <= MAX_YEAR;
    return d;
}

Date TypeG(const Bytes& b)
{
    Date d;
    if (b.size() < 2) return d;
    d.day = b[0] & 0x1F;
    d.month = b[1] & 0x0F;
    d.year = 2000 + (((b[0] & 0xE0) >> 5) | ((b[1] & 0xF0) >> 1));
    d.valid = d.day >= 1 && d.day <= 31 && d.month >= 1 && d.month <= 12 && d.year <= MAX_YEAR;
    return d;
}

void PutF(Bytes& out, const Date& d)
{
    int y = d.year % 100;
    out.push_back((uint8_t)(d.minute & 0x3F));
    out.push_back((uint8_t)(d.hour & 0x1F));
    out.push_back((uint8_t)((d.day & 0x1F) | ((y & 7) << 5)));
    out.push_back((uint8_t)((d.month & 0x0F) | ((y >> 3) << 4)));
}

void PutG(Bytes& out, const Date& d)
{
    int y = d.year % 100;
    out.push_back((uint8_t)((d.day & 0x1F) | ((y & 7) << 5)));
    out.push_back((uint8_t)((d.month & 0x0F) | ((y >> 3) << 4)));
}

bool Is(const mbus::Record& r, std::initializer_list<uint8_t> dib, std::initializer_list<uint8_t> vib)
{
    return r.dib == Bytes(dib) && r.vib == Bytes(vib);
}

std::wstring Number(double v, bool de)
{
    wchar_t b[64];
    swprintf_s(b, L"%.6f", v);
    std::wstring s = b;
    while (!s.empty() && s.back() == L'0') s.pop_back();
    if (!s.empty() && s.back() == L'.') s.pop_back();
    if (de)
        for (auto& c : s)
            if (c == L'.') c = L',';
    return s;
}

} // namespace

Model ModelFromHeader(uint16_t man, uint8_t version)
{
    if (man != kRel) return Model::Unknown;
    switch (version >> 4) {
    case 0x0: return Model::M1;
    case 0x1: return Model::M4;
    case 0x4: return Model::M2;
    default: return Model::Unknown;
    }
}

std::wstring ModelName(Model m)
{
    switch (m) {
    case Model::M1: return L"PadPuls M1";
    case Model::M2: return L"PadPuls M2 / M2C";
    case Model::M4: return L"PadPuls M4 / M4C";
    default: return L"?";
    }
}

int Ports(Model m) { return m == Model::M4 ? 4 : m == Model::M2 ? 2 : 1; }

std::wstring DateText(const Date& d, bool withTime)
{
    if (!d.valid) return L"–";
    wchar_t b[64];
    if (withTime) swprintf_s(b, L"%02d.%02d.%04d %02d:%02d", d.day, d.month, d.year, d.hour, d.minute);
    else swprintf_s(b, L"%02d.%02d.%04d", d.day, d.month, d.year);
    return b;
}

bool ParseDateText(const std::wstring& s, Date& d, bool withTime)
{
    d = Date{};
    int v[5] = {}, n = 0;
    size_t i = 0;
    // Zahlen durch ".", ".", Leerzeichen und ":" getrennt; Leerzeichen dazwischen sind erlaubt
    static const wchar_t sep[] = { L'.', L'.', L' ', L':' };
    const int want = withTime ? 5 : 3;
    auto skip = [&] { while (i < s.size() && (s[i] == L' ' || s[i] == L'\t')) ++i; };
    for (;;) {
        skip();
        const size_t from = i;
        while (i < s.size() && s[i] >= L'0' && s[i] <= L'9' && i - from < 4) v[n] = v[n] * 10 + (s[i++] - L'0');
        if (i == from) return false;
        if (++n == want) break;
        const bool blank = i < s.size() && (s[i] == L' ' || s[i] == L'\t');
        skip();
        if (sep[n - 1] == L' ') {
            if (!blank) return false;
        } else if (i >= s.size() || s[i++] != sep[n - 1]) {
            return false;
        }
    }
    skip();
    if (i != s.size()) return false;
    const int dd = v[0], mm = v[1], yy = v[2] < 100 ? v[2] + 2000 : v[2];
    static const int dim[] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (yy < MIN_YEAR || yy > MAX_YEAR || mm < 1 || mm > 12 || dd < 1 || dd > dim[mm - 1] || v[3] > 23 || v[4] > 59) return false;
    if (mm == 2 && dd == 29 && yy % 4 != 0) return false;                     // 2000 bis 2099: jedes vierte Jahr
    d.year = yy;
    d.month = mm;
    d.day = dd;
    d.hour = v[3];
    d.minute = v[4];
    d.valid = true;
    return true;
}

bool Parse(const std::vector<mbus::Telegram>& ts, State& s, std::wstring& why, bool de)
{
    s = State{};
    if (ts.empty() || !ts[0].h.present) {
        why = TR("Antwort ohne Kennung – kein PadPuls.", "Reply without identification – not a PadPuls.");
        return false;
    }
    const mbus::Header& h = ts[0].h;
    s.model = ModelFromHeader(h.man, h.version);
    if (s.model == Model::Unknown) {
        wchar_t b[256];
        swprintf_s(b, de ? L"Das Gerät ist kein PadPuls (Hersteller %s, Version %02X)." : L"The device is not a PadPuls (manufacturer %s, version %02X).",
                   mbus::ManufacturerString(h.man).c_str(), h.version);
        why = b;
        return false;
    }
    memcpy(s.id, h.id, 4);
    s.man = h.man;
    s.version = h.version;
    s.medium = h.medium;
    s.status = h.status;
    s.access = h.access;
    // Aus einer unvollstaendigen Antwort keine Einstellungen uebernehmen (fehlende Werte wuerden sonst als 0 geschrieben)
    for (const mbus::Telegram& t : ts)
        if (!t.error.empty()) {
            why = TR("Antwort unvollständig: ", "Reply incomplete: ") + t.error;
            return false;
        }
    if (ts.back().moreFollows) {
        why = TR("Antwort unvollständig: Das Gerät kündigt weitere Telegramme an.", "Reply incomplete: the device announces more telegrams.");
        return false;
    }
    bool counter = false;
    for (const mbus::Telegram& t : ts) {
        for (const mbus::Record& r : t.records) {
            const uint8_t v0 = r.vib.empty() ? 0xFF : r.vib[0];
            const bool unitVif = r.vib.size() == 1 && (v0 <= 0x1F || v0 == 0x6E);
            if (!counter && unitVif && ((s.model != Model::M1 && r.dib == Bytes{ 0x0C }) || (s.model == Model::M1 && r.dib == Bytes{ 0x06 }))) {
                if (s.model != Model::M1 && !Digits(r.data)) {
                    why = TR("Zählerstand nicht lesbar: ", "Counter reading not readable: ") + r.value;
                    return false;
                }
                s.vif = v0;
                s.counter = s.model == Model::M1 ? Bin(r.data) : Bcd(r.data);
                counter = true;
            } else if (Is(r, { 0x04 }, { 0x6D })) {
                s.now = TypeF(r.data);
            } else if (Is(r, { 0x42 }, { 0x6C })) {
                s.lastDue = TypeG(r.data);
            } else if (r.dib == Bytes{ 0x4C } && unitVif) {
                s.haveDue = Digits(r.data);
                s.dueValue = s.haveDue ? Bcd(r.data) : 0;
            } else if (Is(r, { 0x42 }, { 0xEC, 0x7E })) {
                s.nextDue = TypeG(r.data);
            } else if (Is(r, { 0x0C }, { 0x78 })) {
                s.fabNo = r.value;
            } else if (Is(r, { 0x0D }, { 0xFD, 0x0F })) {
                s.software = r.value;
            } else if (Is(r, { 0x01 }, { 0xFD, 0x17 }) && !r.data.empty()) {
                s.errFlags = r.data[0];
            } else if (r.dib.size() >= 2 && (r.dib[0] == 0x8C || r.dib[0] == 0xCC)) {
                ++s.monthly;
            }
        }
        const Bytes& md = t.manufacturerData;
        if (s.model == Model::M1 && md.size() >= 3) {
            s.haveInfo = true;
            s.numerator = md[1];
            s.denominator = md[2];
        } else if (s.model != Model::M1 && md.size() >= 3) {
            if (!Digits({ md[1] })) {
                wchar_t b[128];
                swprintf_s(b, de ? L"Impulswertigkeit nicht lesbar: Zähler %02X ist keine Dezimalzahl." : L"Pulse value not readable: numerator %02X is not a decimal number.", md[1]);
                why = b;
                return false;
            }
            s.haveInfo = true;
            s.info = md[0];
            s.numerator = (int)Bcd({ md[1] });
            s.denominator = md[2] ? md[2] : 256;
            if (md.size() >= 4) s.pstat = md[3];
            s.port = s.model == Model::M4 ? (s.info & 3) : (s.info & 1);
            s.tariffA = (s.info & 0x10) != 0;
            s.tariffB = s.model == Model::M4 && (s.info & 0x20) != 0;
            s.sampleLong = (s.info & 0x40) != 0;
        }
    }
    s.longMode = !s.fabNo.empty() || s.monthly > 0;
    if (!counter) {
        why = TR("Zählerstand fehlt in der Antwort.", "Counter reading missing in the reply.");
        return false;
    }
    if (!s.haveInfo) {
        why = TR("Herstellerdaten (0F) fehlen in der Antwort: Eingang und Impulswertigkeit sind nicht bekannt.",
                 "Manufacturer data (0F) missing in the reply: input and pulse value are not known.");
        return false;
    }
    if (s.port >= Ports(s.model)) {
        why = TR("Die Antwort nennt einen Eingang, den das Gerät nicht hat.", "The reply names an input the device does not have.");
        return false;
    }
    s.ok = true;
    return true;
}

bool BuildWrite(const Settings& s, Bytes& d, std::wstring& err, bool de)
{
    d.clear();
    if (s.primary < 0 || s.primary > 250) {
        err = TR("Primäradresse 0 bis 250 angeben – das Gerät erwartet sie im Einstell-Telegramm.",
                 "Enter a primary address from 0 to 250 – the device expects it in the settings telegram.");
        return false;
    }
    const Unit* u = FindUnit(s.vif);
    if (!u) {
        err = TR("Einheit wählen.", "Choose a unit.");
        return false;
    }
    if (s.model == Model::M1) {
        if (s.numerator < 1 || s.numerator > 255 || s.denominator < 1 || s.denominator > 255) {
            err = TR("Impulswertigkeit: Zähler und Nenner je 1 bis 255.", "Pulse value: numerator and denominator 1 to 255 each.");
            return false;
        }
        if (s.counter > 0xFFFFFFFFFFull) {
            err = TR("Zählerstand zu groß.", "Counter reading too large.");
            return false;
        }
        d.insert(d.end(), { 0x01, 0x7A, (uint8_t)s.primary, 0x07, 0x79 });
        d.insert(d.end(), s.id, s.id + 4);
        d.insert(d.end(), { (uint8_t)s.man, (uint8_t)(s.man >> 8), s.version, s.medium, 0x06, s.vif });
        for (int i = 0; i < 6; ++i) d.push_back((uint8_t)(s.counter >> (8 * i)));
        d.insert(d.end(), { 0x0F, 0x01, (uint8_t)s.numerator, (uint8_t)s.denominator });
        return true;
    }
    if (s.numerator < 0 || s.numerator > 99 || s.denominator < 1 || s.denominator > 256) {
        err = TR("Impulswertigkeit: Zähler 0 bis 99 (0 = nicht zählen), Nenner 1 bis 256.",
                 "Pulse value: numerator 0 to 99 (0 = do not count), denominator 1 to 256.");
        return false;
    }
    if (s.counter > 99999999) {
        err = TR("Zählerstand: höchstens 99999999.", "Counter reading: at most 99999999.");
        return false;
    }
    if (s.port < 0 || s.port >= Ports(s.model)) {
        err = TR("Kanal passt nicht zum Gerät.", "Channel does not match the device.");
        return false;
    }
    // Aufbau wie im Handbuch: der Zaehlerstand muss an Position 24 des Telegramms beginnen
    d.insert(d.end(), { 0x01, 0x7F, (uint8_t)s.port, 0x01, 0x7A, (uint8_t)s.primary, 0x07, 0x79 });
    d.insert(d.end(), s.id, s.id + 4);
    d.insert(d.end(), { (uint8_t)s.man, (uint8_t)(s.man >> 8), s.version, s.medium, 0x0C, s.vif });
    PutBcd(d, s.counter, 4);
    if (s.writeTime) {
        if (!s.now.valid || !s.nextDue.valid) {
            err = TR("Uhrzeit und nächsten Stichtag angeben.", "Enter the time and the next due date.");
            return false;
        }
        for (const Date* x : { &s.now, &s.nextDue })
            if (x->year < MIN_YEAR || x->year > MAX_YEAR) {          // PutF/PutG schreiben nur zwei Jahresstellen
                err = TR("Uhrzeit und Stichtag: nur Jahre von 2000 bis 2099.", "Time and due date: only years from 2000 to 2099.");
                return false;
            }
        d.insert(d.end(), { 0x04, 0x6D });
        PutF(d, s.now);
        d.insert(d.end(), { 0x42, 0x6C });
        PutG(d, s.nextDue);
    }
    uint8_t opt = (uint8_t)(s.port & 3);
    if (s.tariffA) opt |= 0x10;
    if (s.tariffB && s.model == Model::M4) opt |= 0x20;
    if (s.sampleLong) opt |= 0x40;
    d.push_back(0x0F);
    d.push_back(opt);
    PutBcd(d, (uint64_t)s.numerator, 1);
    d.push_back((uint8_t)(s.denominator == 256 ? 0 : s.denominator));
    return true;
}

Bytes CmdSelectPort(int port) { return { 0x01, 0x7F, (uint8_t)port }; }

const std::vector<Unit>& Units()
{
    static const std::vector<Unit> u = {
        { 0x00, 1, L"mWh" }, { 0x01, 10, L"mWh" }, { 0x02, 100, L"mWh" }, { 0x03, 1, L"Wh" }, { 0x04, 10, L"Wh" }, { 0x05, 100, L"Wh" },
        { 0x06, 1, L"kWh" }, { 0x07, 10, L"kWh" },
        { 0x08, 1, L"J" }, { 0x09, 10, L"J" }, { 0x0A, 100, L"J" }, { 0x0B, 1, L"kJ" }, { 0x0C, 10, L"kJ" }, { 0x0D, 100, L"kJ" },
        { 0x0E, 1, L"MJ" }, { 0x0F, 10, L"MJ" },
        { 0x10, 1, L"ml" }, { 0x11, 10, L"ml" }, { 0x12, 100, L"ml" }, { 0x13, 1, L"l" }, { 0x14, 10, L"l" }, { 0x15, 100, L"l" },
        { 0x16, 1, L"m³" }, { 0x17, 10, L"m³" },
        { 0x18, 1, L"g" }, { 0x19, 10, L"g" }, { 0x1A, 100, L"g" }, { 0x1B, 1, L"kg" }, { 0x1C, 10, L"kg" }, { 0x1D, 100, L"kg" },
        { 0x1E, 1, L"t" }, { 0x1F, 10, L"t" },
        { 0x6E, 1, L"HKV" },
    };
    return u;
}

const Unit* FindUnit(uint8_t vif)
{
    for (const Unit& u : Units())
        if (u.vif == vif) return &u;
    return nullptr;
}

std::wstring UnitText(uint8_t vif)
{
    const Unit* u = FindUnit(vif);
    if (!u) {
        wchar_t b[32];
        swprintf_s(b, L"VIF %02X", vif);
        return b;
    }
    return std::to_wstring(u->factor) + L" " + u->base;
}

std::wstring PulseText(int numerator, int denominator, uint8_t vif, bool de)
{
    const Unit* u = FindUnit(vif);
    if (!u || denominator <= 0) return L"";
    if (numerator == 0) return TR("Zähler 0: Impulse werden nicht gezählt", "Numerator 0: pulses are not counted");
    std::wstring s = TR("1 Impuls = ", "1 pulse = ");
    if (numerator != denominator) s += std::to_wstring(numerator) + L"/" + std::to_wstring(denominator) + L" × " + UnitText(vif) + L" = ";
    return s + Number((double)u->factor * numerator / denominator, de) + L" " + u->base;
}

std::wstring CounterText(uint64_t counter, uint8_t vif, bool de)
{
    const Unit* u = FindUnit(vif);
    if (!u) return std::to_wstring(counter);
    std::wstring s = std::to_wstring(counter);
    if (u->factor != 1) s += L" × " + UnitText(vif) + L" = " + Number((double)counter * u->factor, de);
    return s + L" " + u->base;
}

} // namespace relay
