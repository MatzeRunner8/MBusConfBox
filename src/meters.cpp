// MBusConfBox - Zaehlerliste und Ablesung mehrerer Zaehler
#include "meters.h"
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cwctype>

namespace meters {

using mbus::LogKind;
using mbus::Record;
using mbus::Result;
using mbus::Telegram;

namespace {

std::wstring Fmt(const wchar_t* f, ...)
{
    wchar_t b[1024];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

#define TD(d, e) (de ? L##d : L##e)

std::wstring Trim(const std::wstring& s)
{
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

bool AllDigits(const std::wstring& s)
{
    return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

// Excel macht aus "00012345" die Zahl 12345 und aus "07" die 7: beim Einlesen wieder auffuellen
std::wstring FixId(const std::wstring& s)
{
    if (AllDigits(s) && s.size() < 8) return std::wstring(8 - s.size(), L'0') + s;
    return s;
}

std::wstring FixAddress(const std::wstring& s)
{
    if (AllDigits(s) && s.size() >= 4 && s.size() < 8) return std::wstring(8 - s.size(), L'0') + s;
    return s;
}

std::wstring FixMedium(const std::wstring& s)
{
    if (s.empty() || s.size() > 2) return s;
    wchar_t* e = nullptr;
    unsigned long v = wcstoul(s.c_str(), &e, 16);
    if (!e || *e || v > 0xFF) return s;
    return Fmt(L"%02X", (unsigned)v);
}

} // namespace

// ================================================================== Dateien

bool ReadUtf8File(const std::wstring& path, std::wstring& text)
{
    text.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    std::string b((size_t)size.QuadPart, '\0');
    DWORD got = 0;
    bool ok = b.empty() || (ReadFile(h, b.data(), (DWORD)b.size(), &got, nullptr) && got == b.size());
    CloseHandle(h);
    if (!ok) return false;
    size_t off = (b.size() >= 3 && (uint8_t)b[0] == 0xEF && (uint8_t)b[1] == 0xBB && (uint8_t)b[2] == 0xBF) ? 3 : 0;
    if (b.size() == off) return true;
    const char* p = b.data() + off;
    const int n = (int)(b.size() - off);
    // UTF-8; was Excel als "CSV (Trennzeichen-getrennt)" speichert, ist dagegen ANSI
    UINT cp = CP_UTF8;
    int wn = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, p, n, nullptr, 0);
    if (wn <= 0) {
        cp = CP_ACP;
        wn = MultiByteToWideChar(cp, 0, p, n, nullptr, 0);
    }
    if (wn <= 0) return false;
    text.resize((size_t)wn);
    MultiByteToWideChar(cp, 0, p, n, text.data(), wn);
    return true;
}

// Auf dem Datentraeger angekommen? Bei Netzlaufwerken zeigt sich ein Schreibfehler oft erst hier. Dateisysteme, die das nicht
// kennen (manche virtuellen Laufwerke), gelten als in Ordnung.
static bool Flushed(HANDLE h)
{
    if (FlushFileBuffers(h)) return true;
    const DWORD e = GetLastError();
    return e == ERROR_INVALID_FUNCTION || e == ERROR_NOT_SUPPORTED;
}

bool WriteUtf8File(const std::wstring& path, const std::wstring& text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string b = "\xEF\xBB\xBF";
    b.resize(3 + (size_t)std::max(n, 0));
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), b.data() + 3, n, nullptr, nullptr);
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = WriteFile(h, b.data(), (DWORD)b.size(), &w, nullptr) && w == b.size();
    ok = Flushed(h) && ok;
    CloseHandle(h);
    if (ok) ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

bool ReadFirstLine(const std::wstring& path, std::wstring& line, bool& exists)
{
    line.clear();
    exists = false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    }
    char b[8192];
    DWORD got = 0;
    bool ok = ReadFile(h, b, sizeof b, &got, nullptr) != FALSE;
    CloseHandle(h);
    if (!ok) return false;
    size_t off = (got >= 3 && (uint8_t)b[0] == 0xEF && (uint8_t)b[1] == 0xBB && (uint8_t)b[2] == 0xBF) ? 3 : 0;
    size_t end = off;
    while (end < got && b[end] != '\r' && b[end] != '\n') ++end;
    if (got == off) return true;                 // leer = wie neu
    exists = true;
    const int n = (int)(end - off);
    if (n == 0) return true;
    UINT cp = CP_UTF8;
    int wn = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, b + off, n, nullptr, 0);
    if (wn <= 0) {
        cp = CP_ACP;
        wn = MultiByteToWideChar(cp, 0, b + off, n, nullptr, 0);
    }
    if (wn <= 0) return false;
    line.resize((size_t)wn);
    MultiByteToWideChar(cp, 0, b + off, n, line.data(), wn);
    return true;
}

Append AppendCsv(const std::wstring& path, const std::vector<std::wstring>& headers, const std::wstring& rows, DWORD* winErr)
{
    if (winErr) *winErr = 0;
    std::wstring first;
    bool exists = false;
    if (!ReadFirstLine(path, first, exists)) {
        if (winErr) *winErr = GetLastError();
        return Append::Failed;
    }
    if (exists && std::find(headers.begin(), headers.end(), first) == headers.end()) return Append::HeaderMismatch;
    // nur anhaengen; andere duerfen weiter lesen (Excel-Vorschau), aber nicht gleichzeitig schreiben
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (winErr) *winErr = GetLastError();
        return Append::Failed;
    }
    LARGE_INTEGER size{};
    std::wstring text = rows;
    std::string b;
    bool known = GetFileSizeEx(h, &size) != FALSE;
    if (known && !exists) {                      // neu, leer oder nur eine BOM
        if (size.QuadPart == 0) b = "\xEF\xBB\xBF";
        text = (headers.empty() ? std::wstring() : headers[0] + L"\r\n") + rows;
    } else if (known) {
        // Endet die letzte Zeile ohne Zeilenumbruch (von Hand oder mit anderen Programmen bearbeitet)? Dann erst abschliessen.
        LARGE_INTEGER end;
        end.QuadPart = size.QuadPart - 1;
        char last = 0;
        DWORD got = 0;
        known = SetFilePointerEx(h, end, nullptr, FILE_BEGIN) && ReadFile(h, &last, 1, &got, nullptr) && got == 1;
        if (known && last != '\n' && last != '\r') text = L"\r\n" + rows;
    }
    if (!known || !SetFilePointerEx(h, size, nullptr, FILE_BEGIN)) {
        if (winErr) *winErr = GetLastError();
        CloseHandle(h);
        return Append::Failed;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    size_t off = b.size();
    b.resize(off + (size_t)std::max(n, 0));
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), b.data() + off, n, nullptr, nullptr);
    DWORD w = 0;
    bool ok = b.empty() || (WriteFile(h, b.data(), (DWORD)b.size(), &w, nullptr) && w == b.size() && Flushed(h));
    if (!ok) {
        if (winErr) *winErr = GetLastError();
        // z. B. Laufwerk voll: keine halbe Zeile stehen lassen, der Aufrufer schreibt spaeter alles noch einmal
        if (SetFilePointerEx(h, size, nullptr, FILE_BEGIN)) SetEndOfFile(h);
    }
    CloseHandle(h);
    return ok ? Append::Ok : Append::Failed;
}

uint64_t NextSlot(uint64_t after, int minutes)
{
    const uint64_t step = (uint64_t)std::max(minutes, 1) * 60ull * 10000000ull;
    return (after / step + 1) * step;
}

uint64_t SlotAfterClockBack(uint64_t next, uint64_t back, int minutes)
{
    const uint64_t shift = back + 2 * 10000000ull;               // 2 s Spiel: back ist nur so genau wie der Takt, der den Sprung bemerkt
    return next > shift ? NextSlot(next - shift, minutes) : next;
}

uint64_t LocalNow()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

std::wstring SlotText(uint64_t t, bool de)
{
    FILETIME ft{ (DWORD)t, (DWORD)(t >> 32) };
    SYSTEMTIME s, now;
    FileTimeToSystemTime(&ft, &s);
    GetLocalTime(&now);
    if (s.wYear == now.wYear && s.wMonth == now.wMonth && s.wDay == now.wDay) return Fmt(L"%02d:%02d", s.wHour, s.wMinute);
    return de ? Fmt(L"%02d.%02d. %02d:%02d", s.wDay, s.wMonth, s.wHour, s.wMinute) : Fmt(L"%02d-%02d %02d:%02d", s.wMonth, s.wDay, s.wHour, s.wMinute);
}

std::wstring CsvQuote(const std::wstring& s, wchar_t sep)
{
    bool need = s.find(sep) != std::wstring::npos || s.find_first_of(L"\"\r\n") != std::wstring::npos ||
                (!s.empty() && (s.front() == L' ' || s.back() == L' '));
    if (!need) return s;
    std::wstring r = L"\"";
    for (wchar_t c : s) {
        if (c == L'"') r += L'"';
        r += c;
    }
    return r + L"\"";
}

std::vector<std::vector<std::wstring>> CsvParse(const std::wstring& text, wchar_t sep)
{
    std::vector<std::vector<std::wstring>> rows;
    std::vector<std::wstring> row;
    std::wstring cur;
    bool inQ = false, any = false;
    auto endRow = [&] {
        if (any || !cur.empty() || !row.empty()) {
            row.push_back(cur);
            rows.push_back(row);
        }
        row.clear();
        cur.clear();
        any = false;
    };
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        if (inQ) {
            if (c == L'"') {
                if (i + 1 < text.size() && text[i + 1] == L'"') {
                    cur += L'"';
                    ++i;
                } else inQ = false;
            } else cur += c;
            continue;
        }
        if (c == L'"') inQ = any = true;
        else if (c == sep) {
            row.push_back(cur);
            cur.clear();
            any = true;
        } else if (c == L'\n') endRow();
        else if (c != L'\r') {
            cur += c;
            any = true;
        }
    }
    endRow();
    return rows;
}

bool Load(const std::wstring& path, std::vector<Meter>& out, std::wstring& err, bool de)
{
    out.clear();
    err.clear();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    std::wstring text;
    if (!ReadUtf8File(path, text)) {
        err = TD("Die Zählerliste ließ sich nicht lesen: ", "The meter list could not be read: ") + path;
        return false;
    }
    // Trennzeichen aus der ersten Zeile (Excel speichert je nach Land ; oder ,)
    std::wstring head = text.substr(0, text.find(L'\n'));
    wchar_t sep = head.find(L';') != std::wstring::npos ? L';' : head.find(L'\t') != std::wstring::npos ? L'\t'
                : head.find(L',') != std::wstring::npos ? L',' : L';';
    auto rows = CsvParse(text, sep);
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        auto col = [&](size_t k) { return k < r.size() ? Trim(r[k]) : std::wstring(); };
        if (i == 0 && !AllDigits(col(3))) continue;           // Spaltenkoepfe
        Meter m;
        m.name = col(0);
        m.location = col(1);
        m.address = FixAddress(col(2));
        if (m.address.empty()) continue;
        int b = _wtoi(col(3).c_str());
        m.baud = mbus::BaudCI(b) ? b : 2400;
        m.id = FixId(col(4));
        m.man = col(5);
        std::transform(m.man.begin(), m.man.end(), m.man.begin(), towupper);
        m.medium = FixMedium(col(6));
        out.push_back(std::move(m));
    }
    return true;
}

bool Save(const std::wstring& path, const std::vector<Meter>& list, bool de)
{
    const wchar_t sep = L';';
    std::wstring t = TD("Name;Ort;Adresse;Baudrate;Kennnummer;Hersteller;Medium\r\n", "Name;Location;Address;Baud rate;ID;Manufacturer;Medium\r\n");
    for (const Meter& m : list) {
        const std::wstring cols[] = { m.name, m.location, m.address, std::to_wstring(m.baud), m.id, m.man, m.medium };
        for (size_t i = 0; i < _countof(cols); ++i) t += (i ? std::wstring(1, sep) : L"") + CsvQuote(cols[i], sep);
        t += L"\r\n";
    }
    return WriteUtf8File(path, t);
}

bool CheckAddress(const std::wstring& addr, std::wstring& err, bool de)
{
    mbus::Target t;
    if (!mbus::ParseTarget(addr, t, err, de)) return false;
    if (!t.secondary && t.primary == mbus::ADDR_BROADCAST) {
        err = TD("Auf Adresse 255 (Rundruf) antwortet kein Zähler – sie passt nicht in die Zählerliste.",
                 "No meter answers on address 255 (broadcast) – it does not fit into the meter list.");
        return false;
    }
    if (t.secondary)
        for (uint8_t b : t.sec.id)
            if ((b & 0x0F) == 0x0F || (b >> 4) == 0x0F) {
                err = TD("Bitte die vollständige Kennnummer ohne Platzhalter (F) eintragen.",
                         "Please enter the complete ID without wildcards (F).");
                return false;
            }
    err.clear();
    return true;
}

// ================================================================== Hauptwert

Quantity Classify(const Record& r)
{
    if (const uint8_t c = r.fixedUnit; c != 0xFF)        // feste Datenstruktur: Einheitencode statt VIF
        return c >= 0x02 && c <= 0x13 ? Quantity::Energy : c >= 0x26 && c <= 0x2E ? Quantity::Volume : c == 0x39 ? Quantity::Hca : Quantity::Other;
    if (r.vib.empty()) return Quantity::Other;
    const uint8_t vif = r.vib[0];
    if (vif == 0xFB) {                                   // erste Erweiterungstabelle
        if (r.vib.size() < 2) return Quantity::Other;
        const uint8_t e = r.vib[1] & 0x7E;
        if (e == 0x00 || e == 0x08) return Quantity::Energy;   // MWh, GJ
        if (e == 0x10) return Quantity::Volume;                // 100 m³
        if (e == 0x18) return Quantity::Mass;                  // 100 t
        return Quantity::Other;
    }
    if (vif == 0xFC || vif == 0x7C || vif == 0xFD || vif == 0x7E || vif == 0xFE || vif == 0x7F || vif == 0xFF) return Quantity::Other;
    const uint8_t v = vif & 0x7F;
    if (v <= 0x0F) return Quantity::Energy;
    if (v <= 0x17) return Quantity::Volume;
    if (v <= 0x1F) return Quantity::Mass;
    if (v == 0x6C) return Quantity::Date;
    if (v == 0x6D) return Quantity::DateTime;
    if (v == 0x6E) return Quantity::Hca;
    return Quantity::Other;
}

Summary Summarize(const std::vector<Telegram>& ts)
{
    Summary s;
    for (const Telegram& t : ts)
        if (t.h.present) {
            s.header = true;
            s.fixed = t.h.fixed;
            s.id = t.h.idText;
            s.man = t.h.fixed ? L"" : mbus::ManufacturerString(t.h.man);
            s.version = t.h.version;
            s.medium = t.h.medium;
            s.status = t.h.status;
            break;
        }
    for (const Telegram& t : ts)
        if (!t.error.empty()) {
            s.note = t.error;
            break;
        }
    std::vector<const Record*> recs;
    for (const Telegram& t : ts)
        for (const Record& r : t.records) recs.push_back(&r);

    // Was ein Zaehler zaehlt, haengt am Medium
    std::vector<Quantity> pref;
    switch (s.medium) {
    case 0x02: case 0x04: case 0x05: case 0x0A: case 0x0B: case 0x0C: case 0x0D:
        pref = { Quantity::Energy, Quantity::Volume, Quantity::Mass };
        break;
    case 0x01: case 0x03: case 0x06: case 0x07: case 0x09: case 0x10: case 0x15: case 0x16: case 0x17: case 0x28:
        pref = { Quantity::Volume, Quantity::Energy, Quantity::Mass };
        break;
    case 0x08:
        pref = { Quantity::Hca, Quantity::Energy, Quantity::Volume };
        break;
    default:
        pref = { Quantity::Energy, Quantity::Volume, Quantity::Mass, Quantity::Hca };
    }
    auto pick = [&](Quantity q, int strict) -> const Record* {
        for (const Record* r : recs) {
            // Nicht lesbar: trotzdem der Hauptwert. Der naechste Datensatz waere eine andere Groesse
            if ((!r->numeric && !r->unreadable) || r->function != 0 || r->storage != 0 || Classify(*r) != q) continue;
            if (strict >= 1 && (r->tariff != 0 || r->subunit != 0)) continue;
            if (strict >= 2 && !r->note.empty()) continue;          // z. B. "pro Stunde": kein Zaehlerstand
            return r;
        }
        return nullptr;
    };
    const Record* main = nullptr;
    for (int strict = 2; strict >= 0 && !main; --strict)
        for (Quantity q : pref)
            if ((main = pick(q, strict)) != nullptr) break;
    if (!main)
        for (const Record* r : recs)
            if ((r->numeric || r->unreadable) && r->function == 0 && r->storage == 0) {
                main = r;
                break;
            }

    unsigned sub = 0;
    if (main) {
        s.quantity = main->name;
        s.value = main->value;
        s.unit = main->unit;
        s.numeric = main->numeric;
        s.number = main->number;
        sub = main->subunit;
        const Quantity q = Classify(*main);
        for (const Record* r : recs)
            if (r->storage == 1 && r->numeric && r->function == main->function && r->tariff == main->tariff && r->subunit == main->subunit &&
                Classify(*r) == q && (r->fixedUnit != 0xFF || r->note == main->note)) {
                s.dueValue = r->value;
                if (r->unit != main->unit) s.dueValue += L" " + r->unit;
                break;
            }
    } else if (s.fixed) {
        // Feste Struktur, beide Werte vom Stichtag: Einen aktuellen nennt der Zaehler nicht
        const Record* due = nullptr;
        for (Quantity q : pref)
            for (const Record* r : recs)
                if (!due && r->numeric && Classify(*r) == q) due = r;
        for (const Record* r : recs)
            if (!due && r->numeric) due = r;
        if (due) {
            s.quantity = due->name;
            s.unit = due->unit;
            s.dueValue = due->value;
        }
    }
    auto findDate = [&](uint64_t storage, bool sameSub) -> const Record* {
        for (Quantity q : { Quantity::DateTime, Quantity::Date })
            for (const Record* r : recs)
                if (r->storage == storage && r->function == 0 && Classify(*r) == q && (!sameSub || r->subunit == sub)) return r;
        return nullptr;
    };
    if (!s.dueValue.empty()) {
        const Record* d = findDate(1, true);
        if (!d) d = findDate(1, false);
        if (d) s.dueDate = d->value;
    }
    if (const Record* d = findDate(0, false)) s.meterTime = d->value;
    return s;
}

std::wstring IdentityMismatch(const Meter& mt, const Summary& s, bool de)
{
    if (!s.header) return {};
    uint8_t want[4], have[4];
    const bool ids = mbus::ParseBcdId(mt.id, want, false) && mbus::ParseBcdId(s.id, have, false);
    if (ids && memcmp(want, have, 4) != 0)
        return Fmt(TD("andere Kennnummer: gelesen %s, in der Liste steht %s", "different ID: read %s, the list says %s"), s.id.c_str(), mt.id.c_str());
    if (!mt.man.empty() && !s.man.empty() && mt.man != s.man)
        return Fmt(TD("anderer Hersteller: gelesen %s, in der Liste steht %s", "different manufacturer: read %s, the list says %s"), s.man.c_str(), mt.man.c_str());
    return {};
}

// ================================================================== Ablesung

Result ReadMeter(mbus::Master& m, const Meter& mt, bool nke, bool allTele, bool autoBaud, std::vector<Telegram>& out, int& foundBaud, std::wstring& err)
{
    const bool de = m.De();
    foundBaud = 0;
    out.clear();
    err.clear();
    mbus::Target t;
    if (!CheckAddress(mt.address, err, de) || !mbus::ParseTarget(mt.address, t, err, de)) return Result::Invalid;
    const int baud = mbus::BaudCI(mt.baud) ? mt.baud : 2400;
    if (m.FixedBaud() && baud != m.Baud()) {
        err = Fmt(TD("Der Zähler steht in der Liste auf %d Baud, das transparente Gateway auf %d Baud.",
                     "The meter is listed with %d baud, the transparent gateway is set to %d baud."),
                  baud, m.Baud());
        return Result::Invalid;
    }
    if (!m.SetBaud(baud)) {
        if (!m.PortAlive()) return Result::PortError;
        // nur dieser Zaehler ist so nicht zu lesen; die anderen in der Liste schon
        err = Fmt(TD("Der Anschluss lässt sich nicht auf die %d Baud dieses Zählers stellen (Grund im Protokoll).",
                     "The port cannot be set to the %d baud of this meter (reason in the log)."), baud);
        return Result::Invalid;
    }
    Result r = m.ReadAll(t, nke, allTele, out);
    if (r == Result::NoReply && autoBaud && !m.Cancelled()) {
        m.Log(LogKind::Info, Fmt(TD("Keine Antwort mit %d Baud – suche die Baudrate", "No reply at %d baud – searching the baud rate"), baud));
        int b = 0;
        Result rb = mbus::FindBaud(m, t, b, nullptr, baud);
        if (rb == Result::Cancelled || rb == Result::PortError) return rb;
        if (rb == Result::Ok) {
            foundBaud = b;
            out.clear();
            r = m.ReadAll(t, nke, allTele, out);
        }
    }
    if (r == Result::Invalid) err = m.Why();              // z. B. Antwort eines anderen Zaehlers
    return r;
}

} // namespace meters
