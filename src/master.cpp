// MBusConfBox - M-Bus-Master (Sicherungsschicht mit Zeitverhalten, Wiederholungen, Bus-Suche)
#include "master.h"
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#include <utility>

namespace mbus {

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

#define TR(d, e) (opt_.de ? L##d : L##e)
#define TD(d, e) (isDe ? L##d : L##e)

std::wstring Trim(const std::wstring& s)
{
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

std::vector<std::wstring> Split(const std::wstring& s)
{
    std::vector<std::wstring> v;
    std::wstring cur;
    for (wchar_t c : s) {
        if (c == L' ' || c == L'\t' || c == L';' || c == L',') {
            if (!cur.empty()) v.push_back(cur), cur.clear();
        } else cur += c;
    }
    if (!cur.empty()) v.push_back(cur);
    return v;
}

bool HexByte(std::wstring s, uint8_t& out, wchar_t prefix)
{
    if (!s.empty() && towlower(s[0]) == prefix) s.erase(0, 1);
    if (s == L"*" || s == L"??" || _wcsicmp(s.c_str(), L"FF") == 0) { out = 0xFF; return true; }
    if (s.empty() || s.size() > 2) return false;
    wchar_t* e = nullptr;
    unsigned long v = wcstoul(s.c_str(), &e, 16);
    if (!e || *e) return false;
    out = (uint8_t)v;
    return true;
}

} // namespace

const wchar_t* ResultText(Result r, bool de)
{
    switch (r) {
    case Result::Ok: return de ? L"in Ordnung" : L"OK";
    case Result::NoReply: return de ? L"keine Antwort" : L"no reply";
    case Result::Collision: return de ? L"weitere Zeichen nach der Antwort" : L"extra characters after the reply";
    case Result::Invalid: return de ? L"gestörte oder ungültige Antwort" : L"garbled or invalid reply";
    case Result::PortError: return de ? L"Fehler an der Schnittstelle" : L"port error";
    case Result::Cancelled: return de ? L"abgebrochen" : L"cancelled";
    case Result::Refused: return de ? L"nicht gesendet" : L"not sent";
    }
    return L"?";
}

const wchar_t* FaultText(Fault f, bool de)
{
    switch (f) {
    case Fault::None: return de ? L"in Ordnung" : L"OK";
    case Fault::NoReply: return de ? L"keine Antwort" : L"no reply";
    case Fault::Uart: return de ? L"Paritäts- oder Rahmenfehler" : L"parity or framing error";
    case Fault::Checksum: return de ? L"Prüfsumme falsch" : L"checksum wrong";
    case Fault::Garbled: return de ? L"verstümmelt" : L"garbled";
    case Fault::Incomplete: return de ? L"unvollständig" : L"incomplete";
    case Fault::Extra: return de ? L"weitere Zeichen nach der Antwort" : L"extra characters after the reply";
    case Fault::Unexpected: return de ? L"unerwartete Antwort" : L"unexpected reply";
    case Fault::Low: return de ? L"Pegel 0 statt Antwort" : L"level 0 instead of a reply";
    }
    return L"?";
}

namespace {
// Nur Nullbytes statt einer Antwort: Die Empfangsleitung stand auf Pegel 0 (eine Antwort beginnt nie mit 00).
// Ein einzelnes Nullbyte ohne Unterbrechungsmeldung kann auch eine Stoerung sein.
bool OnlyZeros(const Bytes& b, DWORD fl)
{
    if (b.empty() || !std::all_of(b.begin(), b.end(), [](uint8_t c) { return c == 0; })) return false;
    return (fl & CE_BREAK) || b.size() >= 2;
}

double MsSince(const LARGE_INTEGER& t0)
{
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    return (double)(now.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}
} // namespace

std::wstring Target::Text() const
{
    return secondary ? sec.Text() : std::to_wstring(primary);
}

bool ParseTarget(const std::wstring& in, Target& t, std::wstring& err, bool isDe)
{
    t = Target{};
    std::vector<std::wstring> tok = Split(Trim(in));
    if (tok.empty()) {
        err = TD("Bitte eine Adresse eingeben (Primäradresse 0–250 oder Sekundäradresse mit 8 Ziffern).",
                 "Please enter an address (primary address 0–250 or secondary address with 8 digits).");
        return false;
    }
    bool digits = std::all_of(tok[0].begin(), tok[0].end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    if (tok.size() == 1 && digits && tok[0].size() <= 3) {
        int a = _wtoi(tok[0].c_str());
        if (a == ADDR_NETWORK) {
            err = TD("253 ist die Netzadresse der Sekundäradressierung. Bitte stattdessen die Sekundäradresse (8 Ziffern) eingeben.",
                     "253 is the network address used for secondary addressing. Please enter the secondary address (8 digits) instead.");
            return false;
        }
        if (a > 255 || a == 251 || a == 252) {
            err = TD("Gültige Primäradressen: 0–250, 254 (Test, nur ein Gerät am Bus), 255 (Rundruf ohne Antwort).",
                     "Valid primary addresses: 0–250, 254 (test, one device on the bus only), 255 (broadcast without reply).");
            return false;
        }
        t.primary = (uint8_t)a;
        return true;
    }
    t.secondary = true;
    if (!ParseBcdId(tok[0], t.sec.id, true)) {
        err = TD("Die Sekundäradresse beginnt mit der 8-stelligen Kennnummer (Ziffern, F als Platzhalter).",
                 "The secondary address starts with the 8-digit identification number (digits, F as wildcard).");
        return false;
    }
    if (tok.size() > 1) {
        std::wstring m = tok[1];
        if (m == L"*" || m == L"???" || _wcsicmp(m.c_str(), L"FFFF") == 0) t.sec.man = 0xFFFF;
        else if (!ManufacturerCode(m, t.sec.man)) {
            err = TD("Herstellerkennung: drei Buchstaben (z. B. ABC) oder * für beliebig.", "Manufacturer: three letters (e.g. ABC) or * for any.");
            return false;
        }
    }
    if (tok.size() > 2 && !HexByte(tok[2], t.sec.version, L'v')) {
        err = TD("Version: ein Byte in Hex (z. B. 01) oder * für beliebig.", "Version: one hex byte (e.g. 01) or * for any.");
        return false;
    }
    if (tok.size() > 3 && !HexByte(tok[3], t.sec.medium, L'm')) {
        err = TD("Medium: ein Byte in Hex (z. B. 07 für Wasser) oder * für beliebig.", "Medium: one hex byte (e.g. 07 for water) or * for any.");
        return false;
    }
    if (tok.size() > 4) {
        err = TD("Zu viele Angaben. Form: Kennnummer [Hersteller [Version [Medium]]]", "Too many parts. Form: ID [manufacturer [version [medium]]]");
        return false;
    }
    return true;
}

namespace {
// Schalter, der am Ende des Blocks wieder so steht wie vorher
struct Flag {
    bool &f, old;
    explicit Flag(bool& b) : f(b), old(std::exchange(b, true)) {}
    ~Flag() { f = old; }
    Flag(const Flag&) = delete;
};

// Wie es nach einem abgelehnten Schreibauftrag weitergeht
const wchar_t* FindHint(bool isDe)
{
    return TD(" „Bus durchsuchen“ mit der Sekundärsuche zeigt, welche Zähler antworten; danach den Zähler über seine vollständige Sekundäradresse "
              "(Kennnummer, Hersteller, Version, Medium) ansprechen.",
              " “Scan bus” with the secondary search shows which meters answer; then address the meter by its complete secondary address "
              "(ID, manufacturer, version, medium).");
}

// Dasselbe, wenn die Sekundaeradresse schon vollstaendig war: Gleiche Zaehler trennt nur noch die Primaeradresse
const wchar_t* TwinHint(bool isDe)
{
    return TD(" „Bus durchsuchen“ nach Primäradressen zeigt, ob mehrere Zähler diese Kennung tragen. Hat jeder eine eigene Primäradresse, "
              "darüber schreiben, sonst für die Änderung nur einen davon anschließen.",
              " “Scan bus” for primary addresses shows whether several meters carry this identification. If each has its own primary address, "
              "write through it, otherwise connect only one of them for the change.");
}

bool Complete(const SecondaryAddress& s)
{
    return !HasWildcard(s.id) && s.man != 0xFFFF && s.version != 0xFF && s.medium != 0xFF;
}

bool Any(const SecondaryAddress& s)
{
    const SecondaryAddress any;
    return memcmp(s.id, any.id, 4) == 0 && s.man == any.man && s.version == any.version && s.medium == any.medium;
}

// Auf eine Datenabfrage kamen keine Daten, aber auch nichts Gestoertes: gar nichts oder nur eine Bestaetigung
bool NoData(Result r, const ExchangeInfo& info, const Frame& f)
{
    return r == Result::NoReply || (info.fault == Fault::Unexpected && f.type == FrameType::Ack);
}
} // namespace

std::wstring NotWritable(const Target& t, bool isDe)
{
    if (!t.secondary || !HasWildcard(t.sec.id)) return {};
    return Fmt(TD("Die Kennnummer in „%s“ enthält Platzhalter (F). Damit können mehrere Zähler gemeint sein, und alle würden die Änderung übernehmen.",
                  "The ID in “%s” contains wildcards (F). It can mean several meters, and all of them would accept the change."),
               AddressText(t.sec).c_str()) + FindHint(isDe);
}

// ================================================================== Master

Master::Master(port::Port& p, const Options& o, LogFn log, const std::atomic<bool>* cancel)
    : port_(p), opt_(o), log_(std::move(log)), cancel_(cancel)
{
    std::fill(std::begin(fcbReq_), std::end(fcbReq_), true);
    std::fill(std::begin(fcbSnd_), std::end(fcbSnd_), true);
}

bool Master::OpenFresh(std::wstring& err)
{
    port_.SetLines(true, !opt_.mdk);          // Versorgung fuer Pegelwandler/Optokopf; MDK: RTS aus
    if (!port_.Open(opt_.baud, err)) return false;
    port_.SetLines(true, !opt_.mdk);
    if (port_.FixedSettings())
        Log(LogKind::Info, Fmt(TR("Gateway verbunden (transparent): Es muss selbst auf %d Baud, 8E1 eingestellt sein",
                                  "Gateway connected (transparent): it must be set to %d baud, 8E1 itself"), opt_.baud));
    else if (port_.IsNetwork())
        Log(LogKind::Info, TR("Gateway verbunden (RFC 2217): Baudrate und Parität stellt MBusConfBox ein",
                              "Gateway connected (RFC 2217): MBusConfBox sets baud rate and parity"));
    if (const std::wstring n = port_.TakeNote(); !n.empty()) Log(LogKind::Warn, n);
    if (port_.FastTimeout() || opt_.settleMs <= 0 || port_.IsNetwork()) return true;   // Gateway: Busspannung steht dauernd
    // USB-Pegelwandler schalten die Busspannung im Energiesparmodus ab und liefern nach dem Aufwachen
    // kurz Stoerbytes. Erst warten, dann alles Empfangene verwerfen.
    Log(LogKind::Info, Fmt(TR("Anschluss geöffnet – warte %d ms, bis die Busspannung steht",
                              "Port opened – waiting %d ms for the bus voltage"), opt_.settleMs));
    for (int t = 0; t < opt_.settleMs && !Cancelled(); t += 50) Sleep(50);
    port_.Purge();
    return true;
}

bool Master::Open(std::wstring& err)
{
    if (port_.IsOpen() && port_.Alive()) {
        // schon offen (Oberflaeche haelt den Anschluss): nur Format, Baudrate und Leitungen setzen
        if (!port_.Configure(opt_.baud, port::Parity::Even, err)) return false;
        port_.SetLines(true, !opt_.mdk);
        port_.Purge();
    } else {
        port_.Close();
        if (!OpenFresh(err)) return false;
        if (!port_.Alive()) {
            // Adapter hat sich waehrend der Wartezeit neu angemeldet: noch einmal oeffnen
            Log(LogKind::Warn, TR("Adapter hat sich neu angemeldet – öffne den Anschluss erneut",
                                  "Adapter re-registered – opening the port again"));
            port_.Close();
            if (!OpenFresh(err)) return false;
        }
    }
    if (opt_.opto && !Wakeup(err)) {
        port_.Close();
        return false;
    }
    return true;
}

void Master::Close()
{
    if (!opt_.keepOpen) port_.Close();
}

bool Master::Wakeup(std::wstring& err)
{
    // ZVEI-Optokopf: 0x55 im Format 8N1 mit 2400 Baud, rund 3,5 s lang; danach 8E1 mit der gewaehlten Baudrate
    Log(LogKind::Info, TR("Optokopf wecken: 0x55 mit 2400 Baud 8N1, 3,5 s …", "Waking optical head: 0x55 at 2400 baud 8N1, 3.5 s …"));
    if (!port_.Configure(2400, port::Parity::None, err)) return false;
    uint8_t blk[40];
    memset(blk, 0x55, sizeof blk);
    const DWORD start = GetTickCount();
    const int total = 840;                     // 3,5 s bei 240 Zeichen/s
    for (int sent = 0; sent < total && !Cancelled(); sent += (int)sizeof blk)
        if (!port_.Write(blk, sizeof blk, err)) return false;
    DWORD el = GetTickCount() - start;
    if (el < 3520 && !Cancelled()) Sleep(3520 - el);     // bis alles hinausgeschoben ist
    if (!port_.Configure(opt_.baud, port::Parity::Even, err)) return false;
    port_.Purge();
    return true;
}

std::wstring Master::Describe(const Bytes& b) const
{
    Frame f;
    size_t used = 0;
    std::wstring err;
    if (ParseFrame(b.data(), b.size(), f, used, err) != Parse::Ok) return TR("Rohdaten", "raw data");
    auto addr = [&](uint8_t a) {
        if (a == ADDR_NETWORK) return std::wstring(TR("an 253 (ausgewählt)", "to 253 (selected)"));
        if (a == ADDR_TEST) return std::wstring(TR("an 254 (Test)", "to 254 (test)"));
        if (a == ADDR_BROADCAST) return std::wstring(TR("an 255 (Rundruf)", "to 255 (broadcast)"));
        return Fmt(TR("an %u", "to %u"), a);
    };
    switch (f.type) {
    case FrameType::Ack: return L"ACK";
    case FrameType::Short:
        if (f.c == C_SND_NKE) return L"SND_NKE " + addr(f.a);
        if ((f.c & 0xCF) == 0x4B) return L"REQ_UD2 " + addr(f.a);
        if ((f.c & 0xCF) == 0x4A) return L"REQ_UD1 " + addr(f.a);
        return Fmt(L"C=%02X ", f.c) + addr(f.a);
    default:
        if (f.ci == CI_SELECT) {
            SecondaryAddress s;
            if (f.data.size() >= 8) {
                memcpy(s.id, f.data.data(), 4);
                s.man = (uint16_t)(f.data[4] | f.data[5] << 8);
                s.version = f.data[6];
                s.medium = f.data[7];
            }
            return TR("Auswahl ", "Select ") + s.Text();
        }
        if (f.ci == CI_APP_RESET) return L"Application Reset " + addr(f.a);
        if (int b2 = CIToBaud(f.ci)) return Fmt(TR("Baudrate %d ", "Baud rate %d "), b2) + addr(f.a);
        return Fmt(L"SND_UD CI %02X ", f.ci) + addr(f.a);
    }
}

Result Master::Low(const Bytes& buf, DWORD fl)
{
    std::wstring s = HexString(buf.data(), std::min<size_t>(buf.size(), 8));
    if (buf.size() > 8) s += L" …";
    std::wstring why = buf.size() == 1 ? std::wstring(TR("ein Nullbyte: Empfangsleitung auf Pegel 0", "one zero byte: receive line at level 0"))
                                       : Fmt(TR("%u Nullbytes: Empfangsleitung auf Pegel 0", "%u zero bytes: receive line at level 0"), (unsigned)buf.size());
    if (fl) why += L", " + port::Port::ErrorText(fl, opt_.de);
    Log(LogKind::Rx, s + L"   (" + why + L")");
    last_.fault = Fault::Low;
    last_.uart = fl;
    return Result::Invalid;
}

Result Master::ReceiveOnce(const Bytes& tx, Frame& rx)
{
    const int baud = std::max(opt_.baud, 300);
    DWORD first = (DWORD)(((tx.size() + 30) * 11000) / baud + 1000 + std::max(0, opt_.extraTimeoutMs));
    DWORD inter = (DWORD)(110000 / baud + 1000);
    DWORD grace = (DWORD)(22000 / baud + 40);
    if (DWORD ft = port_.FastTimeout()) {
        first = ft;
        inter = ft;
        grace = 1;
    }
    Bytes buf;
    uint8_t tmp[512];
    bool echoChecked = false, gotReply = false;
    LARGE_INTEGER echoEnd{};
    DWORD start = GetTickCount(), lastByte = 0, firstByte = 0;
    for (;;) {
        if (Cancelled()) return Result::Cancelled;
        // Nach Ablauf der Frist noch einmal nachsehen: Stand der PC kurz still, liegt die Antwort schon im Puffer
        const DWORD now = GetTickCount();
        const bool late = buf.empty() ? now - start >= first : now - lastByte >= inter;
        const int n = port_.Read(tmp, sizeof tmp, late ? 1 : std::min<DWORD>(100, first));
        if (n < 0) {
            Log(LogKind::Error, TR("Lesefehler an der Schnittstelle", "Read error on the port"));
            return Result::PortError;
        }
        if (n == 0) {
            if (late) break;
            continue;
        }
        buf.insert(buf.end(), tmp, tmp + n);
        lastByte = GetTickCount();
        if (!echoChecked) {                               // Echo des Pegelwandlers ausblenden
            size_t k = std::min(buf.size(), tx.size());
            if (std::equal(buf.begin(), buf.begin() + k, tx.begin())) {
                if (buf.size() < tx.size()) continue;
                buf.erase(buf.begin(), buf.begin() + tx.size());
                echoChecked = true;
                QueryPerformanceCounter(&echoEnd);
                if (!echoSeen_) {
                    Log(LogKind::Info, TR("Echo des Pegelwandlers erkannt und ausgeblendet", "Echo from the level converter detected and suppressed"));
                    echoSeen_ = true;
                }
                start = GetTickCount();
                if (buf.empty()) continue;
            }
            echoChecked = true;
        }
        if (!gotReply && !buf.empty()) {
            // Antwortzeit: ab dem Ende des eigenen Telegramms (Echo oder geschaetzte Sendedauer) bis zum ersten Zeichen
            gotReply = true;
            firstByte = lastByte;
            const double byteMs = 11000.0 / baud;
            double ms = echoEnd.QuadPart ? MsSince(echoEnd) - byteMs : MsSince(txStart_) - (port_.FastTimeout() ? 0 : (tx.size() + 1) * byteMs);
            last_.replyMs = std::max(0.0, ms);
        }
        size_t used = 0;
        std::wstring err;
        Parse r = ParseFrame(buf.data(), buf.size(), rx, used, err);
        if (r == Parse::NeedMore) continue;
        if (r == Parse::Ok) {
            bool extra = used < buf.size();
            if (!extra) {
                DWORD wait = grace;
                if (single_ && !port_.FastTimeout()) {
                    // Ein zweiter Zaehler darf bis zur spaetesten erlaubten Antwortzeit warten. Gerechnet ab dem ersten Zeichen (die
                    // Laufzeit ueber USB oder Netzwerk ist fuer beide gleich) und mit etwas Luft
                    const DWORD until = (DWORD)ReplyLimitMs(baud) + 50, since = GetTickCount() - firstByte;
                    if (since < until) wait = std::max(wait, until - since);
                }
                int n2 = port_.Read(tmp, sizeof tmp, wait);
                if (n2 > 0) {
                    buf.insert(buf.end(), tmp, tmp + n2);
                    extra = true;
                }
            }
            if (extra) {
                for (int i = 0; i < 20; ++i) {            // Leitung ruhig werden lassen
                    int n3 = port_.Read(tmp, sizeof tmp, grace);
                    if (n3 <= 0) break;
                    buf.insert(buf.end(), tmp, tmp + n3);
                }
                // Ein zweites vollstaendiges Telegramm (Pruefsumme stimmt) kann nur von einem zweiten Geraet kommen
                for (size_t i = used; i < buf.size() && !last_.second; ++i) {
                    if (buf[i] != 0x10 && buf[i] != 0x68) continue;
                    Frame f2;
                    size_t u2 = 0;
                    std::wstring e2;
                    last_.second = ParseFrame(buf.data() + i, buf.size() - i, f2, u2, e2) == Parse::Ok;
                }
                Log(LogKind::Rx, HexString(buf) + (last_.second ? TR("   (danach ein zweites vollständiges Telegramm)", "   (followed by a second complete frame)")
                                                                : TR("   (weitere Zeichen nach dem Telegramm)", "   (extra characters after the frame)")));
                last_.fault = Fault::Extra;
                last_.uart = port_.TakeErrorFlags();
                return Result::Collision;
            }
            const DWORD fl = port_.TakeErrorFlags();
            std::wstring pe = port::Port::ErrorText(fl, opt_.de);
            std::wstring what;
            if (rx.type == FrameType::Ack) what = TR("Bestätigung", "acknowledge");
            else if (rx.type == FrameType::Long) what = Fmt(TR("Antwort, %u Byte", "response, %u bytes"), (unsigned)rx.raw.size());
            else what = Fmt(L"C=%02X", rx.c);
            Log(LogKind::Rx, HexString(rx.raw) + L"   (" + what + L")");
            if (!pe.empty()) {
                Log(LogKind::Warn, pe);
                last_.fault = Fault::Uart;
                last_.uart = fl;
                return Result::Invalid;
            }
            return Result::Ok;
        }
        // Ungueltig: Rest abwarten, damit die naechste Anfrage auf eine ruhige Leitung trifft
        for (int i = 0; i < 20; ++i) {
            int n3 = port_.Read(tmp, sizeof tmp, grace);
            if (n3 <= 0) break;
            buf.insert(buf.end(), tmp, tmp + n3);
        }
        const DWORD fl = port_.TakeErrorFlags();
        if (OnlyZeros(buf, fl)) return Low(buf, fl);
        std::wstring reason = err == L"checksum" ? TR("Prüfsumme falsch", "checksum wrong")
                            : err == L"stop" ? TR("Stoppzeichen fehlt", "stop character missing")
                            : err == L"header" ? TR("Kopf ungültig", "header invalid")
                            : TR("kein gültiges Startzeichen", "no valid start character");
        if (fl) reason += L", " + port::Port::ErrorText(fl, opt_.de);
        Log(LogKind::Rx, HexString(buf) + L"   (" + reason + L")");
        last_.fault = fl ? Fault::Uart : err == L"checksum" ? Fault::Checksum : Fault::Garbled;
        last_.uart = fl;
        return Result::Invalid;
    }
    const DWORD fl = port_.TakeErrorFlags();
    last_.uart = fl;
    if (buf.empty()) {
        last_.fault = Fault::NoReply;
        return Result::NoReply;
    }
    if (OnlyZeros(buf, fl)) return Low(buf, fl);
    std::wstring why = TR("unvollständig", "incomplete");
    if (fl) why += L", " + port::Port::ErrorText(fl, opt_.de);
    Log(LogKind::Rx, HexString(buf) + L"   (" + why + L")");
    last_.fault = fl ? Fault::Uart : Fault::Incomplete;
    return Result::Invalid;
}

// Nach einer unpassenden Antwort kann die richtige noch unterwegs sein: erst weiter senden, wenn die Leitung so lange
// ruhig war, wie die Norm fuer eine Antwort erlaubt (hoechstens 3 s)
void Master::Drain()
{
    const DWORD ft = port_.FastTimeout(), quiet = ft ? ft : (DWORD)ReplyLimitMs(opt_.baud);
    uint8_t tmp[256];
    const DWORD start = GetTickCount();
    for (DWORD last = start; !Cancelled() && GetTickCount() - last < quiet && GetTickCount() - start < 3000;) {
        const int n = port_.Read(tmp, sizeof tmp, std::min<DWORD>(quiet, 50));
        if (n < 0) break;
        if (n > 0) last = GetTickCount();
    }
}

Result Master::Refuse(const std::wstring& why, int doubt)
{
    why_ = why;
    unsure_ = doubt;
    Log(LogKind::Error, TR("Nicht gesendet: ", "Not sent: ") + why);
    return Result::Refused;
}

Result Master::Exchange(const Bytes& tx, bool expectReply, Frame& rx, int retries, const wchar_t* what, const CheckFn& check)
{
    if (tx.empty()) return Refuse(Fmt(TR("Das Telegramm ist zu lang: höchstens %u Datenbytes.", "The frame is too long: at most %u data bytes."), (unsigned)MAX_DATA));
    if (retries < 0) retries = opt_.retries;
    const bool write = tx[0] == 0x68 && tx.size() > 6 && tx[6] != CI_SELECT;
    Result last = Result::NoReply;
    odd_ = 0;
    oddFault_ = Fault::None;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        if (Cancelled()) return Result::Cancelled;
        port_.Purge();
        port_.TakeErrorFlags();
        last_ = {};
        why_.clear();
        Log(LogKind::Tx, HexString(tx) + L"   (" + (what ? std::wstring(what) : Describe(tx)) +
                             (attempt ? Fmt(TR(", Wiederholung %d", ", retry %d"), attempt) : L"") + L")");
        std::wstring err;
        QueryPerformanceCounter(&txStart_);
        if (!port_.Write(tx.data(), tx.size(), err)) {
            Log(LogKind::Error, TR("Senden fehlgeschlagen: ", "Sending failed: ") + err);
            return Result::PortError;
        }
        if (!expectReply) {
            Sleep((DWORD)(tx.size() * 11000 / std::max(opt_.baud, 300) + 50));
            last_.blind = true;
            return Result::Ok;
        }
        last = ReceiveOnce(tx, rx);
        if (last == Result::Ok && check && !check(rx, why_)) {
            last = Result::Invalid;
            last_.fault = Fault::Unexpected;
        }
        if (last != Result::Cancelled && last != Result::PortError && (ctrBaud_ == 0 || ctrBaud_ == opt_.baud)) {
            ++ctr_.attempts;
            if (last == Result::Ok) {
                ++ctr_.ok;
                if (last_.replyMs >= 0) {
                    ++ctr_.replyN;
                    ctr_.replySum += last_.replyMs;
                    ctr_.replyMax = std::max(ctr_.replyMax, last_.replyMs);
                }
            }
        }
        if (last == Result::Ok || last == Result::Cancelled || last == Result::PortError) return last;
        // Merken, auch wenn die naechste Wiederholung gelingt. Eine Bestaetigung statt Daten zaehlt nicht: So melden sich Geraete ohne Daten
        if (last_.fault != Fault::NoReply && last_.fault != Fault::Low && !(last_.fault == Fault::Unexpected && rx.type == FrameType::Ack)) {
            ++odd_;
            oddFault_ = last_.fault;
        }
        if (last_.fault == Fault::Unexpected) {
            Log(LogKind::Warn, std::wstring(TR("Antwort verworfen: ", "Reply discarded: ")) + why_);
            Drain();
            if (write) return last;                    // Daten statt der Bestaetigung: Da ist noch jemand, also nicht noch einmal schreiben
            continue;
        }
        Log(LogKind::Warn, last_.fault == Fault::Low ? FaultText(Fault::Low, opt_.de)
                           : last_.second ? TR("zweites vollständiges Telegramm nach der Antwort: mindestens zwei Geräte antworten",
                                               "second complete frame after the reply: at least two devices answer")
                                          : ResultText(last, opt_.de));
        if (last_.second && single_) return last;      // Beweis: mindestens zwei Geraete. Eine Wiederholung koennte nur einer beantworten
    }
    return last;
}

bool Master::IsAck(const Frame& f, std::wstring& why) const
{
    if (f.type == FrameType::Ack) return true;
    why = TR("Statt der Bestätigung (E5) kam ein anderes Telegramm", "Another frame arrived instead of the acknowledge (E5)");
    return false;
}

// Datenantwort auf REQ_UD2 an a? Verspaetete oder fremde Antworten duerfen nicht als Messwert des gefragten Zaehlers gelten.
bool Master::IsDataFrom(uint8_t a, const Frame& f, std::wstring& why)
{
    if (f.type == FrameType::Ack) {
        why = TR("Statt der Daten kam nur eine Bestätigung (E5)", "Only an acknowledge (E5) arrived instead of the data");
        return false;
    }
    if (f.type != FrameType::Long || (f.c & 0xCF) != C_RSP_UD) {
        why = Fmt(TR("Das Telegramm ist keine Datenantwort (C-Feld %02X)", "The frame is not a data response (C field %02X)"), f.c);
        return false;
    }
    if (a <= 250 && f.a != a) {
        why = Fmt(TR("Die Antwort trägt die Absenderadresse %u, gefragt war Adresse %u", "The reply carries sender address %u, the request went to address %u"), f.a, a);
        return false;
    }
    if (a == ADDR_NETWORK && haveSel_) {
        SecondaryAddress have;
        if (!AddressFromResponse(f, have)) {
            if (!noIdLogged_) Log(LogKind::Info, TR("Die Antwort enthält keine Kennung – ob sie vom ausgewählten Zähler stammt, lässt sich nicht prüfen",
                                                    "The reply contains no identification – whether it comes from the selected meter cannot be checked"));
            noIdLogged_ = true;
        } else if (!Matches(sel_, have)) {
            why = Fmt(TR("Die Antwort trägt die Kennung %s, ausgewählt war %s", "The reply carries the identification %s, selected was %s"),
                      AddressText(have).c_str(), AddressText(sel_).c_str());
            return false;
        }
    }
    return true;                      // 254: jeder Zaehler antwortet mit seiner eigenen Adresse
}

Result Master::SndNke(uint8_t a, int retries)
{
    Frame f;
    Result r = Exchange(MakeShort(C_SND_NKE, a), a != ADDR_BROADCAST, f, retries, nullptr,
                        [this](const Frame& rx, std::wstring& why) { return IsAck(rx, why); });
    if (r != Result::Ok) return r;
    if (a == ADDR_TEST || a == ADDR_BROADCAST) {      // erreicht alle Zaehler
        std::fill(std::begin(fcbReq_), std::end(fcbReq_), true);
        std::fill(std::begin(fcbSnd_), std::end(fcbSnd_), true);
    }
    fcbReq_[a] = fcbSnd_[a] = true;
    if (a >= ADDR_NETWORK) haveSel_ = false;
    return r;
}

Result Master::ReqUd2(uint8_t a, Frame& rsp, int retries)
{
    uint8_t c = fcbReq_[a] ? (uint8_t)(C_REQ_UD2 | 0x20) : C_REQ_UD2;
    Result r = Exchange(MakeShort(c, a), true, rsp, retries, nullptr,
                        [this, a](const Frame& rx, std::wstring& why) { return IsDataFrom(a, rx, why); });
    if (r == Result::Ok) fcbReq_[a] = !fcbReq_[a];
    return r;
}

Result Master::ReqUd2Single(uint8_t a, Frame& rsp, int retries)
{
    const Flag single(single_);
    Result r = ReqUd2(a, rsp, retries);
    if (r != Result::Ok || port_.SeesParity()) return r;
    // Antworten zwei Zaehler im Gleichtakt, stimmt die Pruefsumme der Ueberlagerung manchmal zufaellig. An einem COM-Anschluss
    // faellt das am Paritaetsbit auf; ein Gateway meldet solche Fehler oft nicht. Dann muss die naechste Antwort dazu passen.
    const ExchangeInfo info = last_;
    const int odd = odd_;
    const Fault oddFault = oddFault_;
    Frame next;
    SecondaryAddress x, y;
    r = ReqUd2(a, next, retries);
    if (!odd_) oddFault_ = oddFault;
    odd_ += odd;
    if (r == Result::Ok) {
        if (!AddressFromResponse(rsp, x) || !AddressFromResponse(next, y) || AddressText(x) == AddressText(y)) return r;
        Log(LogKind::Warn, Fmt(TR("zwei Antworten nacheinander mit verschiedener Kennung (%s, %s): mindestens zwei Geräte antworten",
                                  "two replies in a row with different identification (%s, %s): at least two devices answer"),
                               AddressText(x).c_str(), AddressText(y).c_str()));
        last_.fault = Fault::Extra;
        last_.second = true;
        return Result::Collision;
    }
    if (NoData(r, last_, next)) {
        last_ = info;                                  // keine weiteren Daten: Das widerspricht der ersten Antwort nicht
        why_.clear();
        return Result::Ok;
    }
    rsp = next;
    return r;
}

Result Master::SendAck(uint8_t a, uint8_t ci, const Bytes& data, int retries)
{
    uint8_t c = fcbSnd_[a] ? (uint8_t)(C_SND_UD | 0x20) : C_SND_UD;
    Frame f;
    Result r = Exchange(MakeLong(c, a, ci, data), a != ADDR_BROADCAST, f, retries, nullptr,
                        [this](const Frame& rx, std::wstring& why) { return IsAck(rx, why); });
    if (r == Result::Invalid && last_.fault == Fault::Unexpected)
        why_ += TR(". Ob der Zähler den Befehl ausgeführt hat, ist damit offen; wiederholt wird er nicht. Neu auslesen zeigt es.",
                   ". Whether the meter has executed the command is therefore open; it is not repeated. Reading again shows it.");
    if (r != Result::Ok || a == ADDR_BROADCAST) return r;
    fcbSnd_[a] = !fcbSnd_[a];
    if (a == ADDR_NETWORK && ci != CI_SELECT) haveSel_ = false;      // das Schreiben kann die Kennung geaendert haben
    return r;
}

Result Master::SndUd(uint8_t a, uint8_t ci, const Bytes& data) { return SendAck(a, ci, data, -1); }

Result Master::Select(const SecondaryAddress& s, int retries)
{
    Frame f;
    haveSel_ = false;
    Result r = Exchange(MakeLong(C_SND_UD, ADDR_NETWORK, CI_SELECT, s.Encode()), true, f, retries, nullptr,
                        [this](const Frame& rx, std::wstring& why) { return IsAck(rx, why); });
    if (r != Result::Ok) return r;
    sel_ = s;
    haveSel_ = true;
    fcbReq_[ADDR_NETWORK] = fcbSnd_[ADDR_NETWORK] = true;
    return r;
}

Result Master::Address(const Target& t, int retries)
{
    if (!t.secondary) return Result::Ok;
    Result r = Select(t.sec, retries);
    if (r == Result::NoReply) Log(LogKind::Warn, TR("Kein Zähler mit dieser Sekundäradresse gefunden", "No meter found with this secondary address"));
    return r;
}

Result Master::AddressForWrite(const Target& t, Target* exact, int retries, int accept)
{
    if (exact) *exact = t;
    if (!t.secondary && t.primary == ADDR_BROADCAST)
        return exact ? SndNke(t.primary) : Result::Ok;       // SND_NKE: sonst gaelte das Schreiben als Wiederholung des vorigen Rundrufs
    if (const std::wstring no = NotWritable(t, opt_.de); !no.empty()) return Refuse(no);
    if (retries < 0) retries = std::max(opt_.retries, 3);
    return t.secondary ? SecondaryForWrite(t, exact, retries, accept) : PrimaryForWrite(t, exact, retries, accept);
}

// Bestaetigungen (E5) mehrerer Zaehler ueberlagern sich unauffaellig, Daten nicht: Nur eine fehlerfreie Datenantwort zeigt, dass genau
// einer gemeint ist. garbled: Art der Stoerung, falls der letzte Versuch gar keine Antwort brachte
std::wstring Master::NotSingle(const std::wstring& addr, Fault garbled) const
{
    if (last_.second)
        return Fmt(TR("Auf Adresse %s antworten mindestens zwei Geräte. Alle würden die Änderung übernehmen.",
                      "At least two devices answer at address %s. All of them would accept the change."), addr.c_str());
    if (last_.fault == Fault::Unexpected && !why_.empty())
        return why_ + TR(". Welcher Zähler die Änderung übernehmen würde, ist damit offen.", ". Which meter would accept the change is therefore open.");
    return Fmt(TR("Auf Adresse %s kam keine fehlerfreie Antwort (%s). Ob dort mehrere Zähler antworten, ist so nicht zu erkennen; alle würden die Änderung übernehmen.",
                  "Address %s gave no clean reply (%s). Whether several meters answer there cannot be told this way; all of them would accept the change."),
               addr.c_str(), FaultText(last_.fault == Fault::None || last_.fault == Fault::NoReply ? garbled : last_.fault, opt_.de));
}

// Fehlerfrei erst nach gestoerten Antworten: Ein zweites Geraet kann gerade geschwiegen haben. deaf: Der Zaehler hoert nicht auf seine Sekundaeradresse
std::wstring Master::LateReply(const std::wstring& addr, Fault garbled, bool deaf) const
{
    return Fmt(TR("Auf Adresse %s kam erst nach gestörten Antworten (%s) eine fehlerfreie%s. Ob dort noch ein Zähler hört, ist so nicht zu "
                  "erkennen; alle würden die Änderung übernehmen.",
                  "Address %s gave a clean reply only after garbled ones (%s)%s. Whether another meter listens there cannot be told this way; "
                  "all of them would accept the change."),
               addr.c_str(), FaultText(garbled, opt_.de),
               deaf ? TR(", und auf seine Sekundäradresse reagiert dieser Zähler nicht", ", and this meter does not react to its secondary address") : L"");
}

// Nach einer Stoerung: Antwortet der Zaehler dreimal in Folge fehlerfrei? Bei zwei Zaehlern mit derselben Kennung stimmt die Pruefsumme
// der Ueberlagerung hoechstens ab und zu, eine schlechte Leitung schafft es in einem der drei Anlaeufe
Result Master::Steady(const SecondaryAddress& s)
{
    const Flag single(single_);
    Result r = Result::Invalid;
    for (int run = 0; run < 3; ++run) {
        for (int i = 0; i < 3; ++i) {
            Frame f;
            r = Select(s, 0);
            if (r == Result::Ok) r = ReqUd2(ADDR_NETWORK, f, 0);
            if (r != Result::Ok) break;
        }
        if (r == Result::Ok || r == Result::Cancelled || r == Result::PortError || last_.second) return r;
    }
    return Result::Invalid;
}

Result Master::SecondaryForWrite(const Target& t, Target* exact, int retries, int accept)
{
    const std::wstring addr = AddressText(t.sec);
    const bool whole = Complete(t.sec), sure = accept & DOUBT_TARGET;
    const wchar_t* full = TR(" Dafür die Sekundäradresse vollständig angeben: Kennnummer, Hersteller, Version, Medium.",
                             " Enter the complete secondary address for this: ID, manufacturer, version, medium.");
    const wchar_t* hint = whole ? TwinHint(opt_.de) : FindHint(opt_.de);
    Frame f;
    Result r = Address(t, retries);
    if (r == Result::Collision || r == Result::Invalid) return Refuse(NotSingle(addr, oddFault_) + hint);
    if (r != Result::Ok) return r;
    int odd = odd_;                                          // gestoerte Antworten auf Auswahl und Datenabfrage zusammen
    Fault oddFault = oddFault_;
    r = ReqUd2Single(ADDR_NETWORK, f, retries);
    if (r == Result::Cancelled || r == Result::PortError) return r;
    odd += odd_;
    if (odd_) oddFault = oddFault_;
    Target x = t;
    if (r == Result::Ok) {
        SecondaryAddress have;
        const bool known = AddressFromResponse(f, have);
        if (!known && !whole)
            return Refuse(Fmt(TR("Die Antwort von %s enthält keine Kennung. Ob genau dieser Zähler gemeint ist, lässt sich nicht prüfen.",
                                 "The reply from %s contains no identification. Whether exactly this meter is meant cannot be checked."), addr.c_str()) + full);
        if (known && have.man != 0xFFFF) x.sec = have;        // die feste Datenstruktur nennt nur die Kennnummer, und die stimmt
        x.primary = f.a;                                     // nur zum Wiedererkennen (BaudFree)
        if (odd) {
            r = Steady(x.sec);
            if (r == Result::Cancelled || r == Result::PortError) return r;
            if (last_.second) return Refuse(NotSingle(AddressText(x.sec), oddFault) + TwinHint(opt_.de));
            if (r != Result::Ok && !sure)
                return Refuse(Fmt(TR("Auf Adresse %s kommen mal gestörte (%s), mal fehlerfreie Antworten. Ob mehrere Zähler diese Kennung tragen, ist so nicht "
                                     "zu erkennen; alle würden die Änderung übernehmen.",
                                     "Address %s gives garbled replies (%s) at times and clean ones at others. Whether several meters carry this identification "
                                     "cannot be told this way; all of them would accept the change."),
                                  AddressText(x.sec).c_str(), FaultText(oddFault, opt_.de)) + TwinHint(opt_.de), DOUBT_TARGET);
        }
    } else if (!odd && NoData(r, last_, f)) {
        const std::wstring s = Fmt(TR("Adresse %s wurde bestätigt, es kamen aber keine Daten. Welche Zähler dort hören, ist so nicht zu erkennen.",
                                      "Address %s was acknowledged, but no data arrived. Which meters listen there cannot be told this way."), addr.c_str());
        if (!whole) return Refuse(s + full);
        if (!sure) return Refuse(s + TR(" Alle würden die Änderung übernehmen.", " All of them would accept the change."), DOUBT_TARGET);
        Log(LogKind::Warn, s);                               // Geraete ohne Messwerte; genauer als vollstaendig geht die Adresse nicht
    } else {
        return Refuse(NotSingle(addr, oddFault) + hint);
    }
    // Noch einmal auswaehlen: Das FCB beginnt neu, und bei unvollstaendiger Adresse ist nur noch der gemeint, der geantwortet hat
    r = Select(x.sec, retries);
    if (r == Result::NoReply && !whole)
        return Refuse(Fmt(TR("Auf %s antwortete %s. Mit dieser vollständigen Adresse ausgewählt, antwortet aber kein Zähler. Welcher Zähler die Änderung übernehmen würde, ist damit offen.",
                             "%s was answered by %s. Selected by this complete address, however, no meter answers. Which meter would accept the change is therefore open."),
                          addr.c_str(), AddressText(x.sec).c_str()) + FindHint(opt_.de));
    if (r == Result::Ok && exact) *exact = x;
    return r;
}

Result Master::PrimaryForWrite(const Target& t, Target* exact, int retries, int accept)
{
    const std::wstring addr = std::to_wstring(t.primary);
    const bool test = t.primary == ADDR_TEST, expect = !Any(t.sec), sure = accept & DOUBT_TARGET;
    int odd = 0;                                             // gestoerte Antworten bei allen Anfragen zusammen
    Fault oddFault = Fault::None;
    auto note = [&] {
        odd += odd_;
        if (odd_) oddFault = oddFault_;
    };
    Frame f;
    // SND_NKE an 254 nur, wenn sonst keine Antwort kommt: Ein PadPuls mit mehreren Eingaengen antwortet dort mit dem zuletzt gewaehlten,
    // und ob er sich das ueber SND_NKE hinweg merkt, steht nicht im Handbuch
    bool acked = false;
    Result r = Result::NoReply;
    if (test) {
        r = ReqUd2Single(t.primary, f, retries);
        note();
    }
    if (r == Result::NoReply) {
        r = SndNke(t.primary, 1);
        if (r == Result::Cancelled || r == Result::PortError) return r;
        note();
        acked = r == Result::Ok;
        if (!test || acked) {
            r = ReqUd2Single(t.primary, f, retries);
            note();
        }
    }
    if (r == Result::Cancelled || r == Result::PortError) return r;

    if (r == Result::Ok) {
        Target x = t;
        const bool known = AddressFromResponse(f, x.sec);
        if (expect && !(known && Matches(t.sec, x.sec)))
            return Refuse(Fmt(TR("An Adresse %s antwortet nicht mehr der erwartete Zähler: erwartet %s, gelesen %s. Bitte neu lesen und dann erneut schreiben.",
                                 "The expected meter no longer answers at address %s: expected %s, read %s. Please read again and then repeat the write."),
                              addr.c_str(), AddressText(t.sec).c_str(), known ? AddressText(x.sec).c_str() : TR("eine Antwort ohne Kennung", "a reply without identification")));
        bool deaf = false;                                   // reagiert nicht auf seine Sekundaeradresse
        if (exact && known && !HasWildcard(x.sec.id) && (test || odd || !acked)) {
            // Hoert der Zaehler auf seine Kennung, dann darueber schreiben: Ein zweiter, der eben nur geschwiegen hat, ist damit nicht gemeint.
            // Bestaetigt er SND_NKE nicht, steht nur nach einer Auswahl fest, dass sein FCB neu beginnt
            Frame g;
            r = Select(x.sec, 1);
            note();
            deaf = r == Result::NoReply;
            if (r == Result::Ok) {
                r = ReqUd2Single(ADDR_NETWORK, g, retries);
                note();
                if (r == Result::Ok && odd_) r = Steady(x.sec);
                if (r == Result::Ok) r = Select(x.sec, retries);
            }
            if (r == Result::Cancelled || r == Result::PortError) return r;
            if (r == Result::Ok) {
                Log(LogKind::Info, Fmt(TR("Geschrieben wird über die Sekundäradresse %s, damit nur dieser Zähler gemeint ist",
                                          "Writing goes through the secondary address %s so that only this meter is meant"), AddressText(x.sec).c_str()));
                x.secondary = true;
                x.primary = f.a;
                *exact = x;
                return r;
            }
            if (last_.second) return Refuse(NotSingle(AddressText(x.sec), oddFault) + TwinHint(opt_.de));
        }
        auto doubt = [&] { return Refuse(LateReply(addr, oddFault, deaf), DOUBT_TARGET); };
        if (odd && !sure) return doubt();
        if (!exact) return Result::Ok;
        if (test) {
            // Ohne Sekundaeradresse bleibt es bei 254. Vor dem Schreiben muss SND_NKE das FCB zuruecksetzen; danach muss noch derselbe antworten
            const Result n = SndNke(t.primary, 1);
            if (n == Result::Cancelled || n == Result::PortError) return n;
            acked = n == Result::Ok;
            Frame g;
            SecondaryAddress now;
            r = ReqUd2Single(t.primary, g, retries);
            if (r == Result::Cancelled || r == Result::PortError) return r;
            note();
            if (r != Result::Ok) return Refuse(NotSingle(addr, oddFault) + FindHint(opt_.de));
            if (g.a != f.a || AddressFromResponse(g, now) != known || (known && AddressText(now) != AddressText(x.sec)))
                return Refuse(Fmt(TR("An Adresse 254 antwortete erst das Gerät mit Primäradresse %u, nach SND_NKE das mit Primäradresse %u. Dafür die Primäradresse "
                                     "des Zählers (0 bis 250) eingeben.",
                                     "At address 254 the device with primary address %u answered first, after SND_NKE the one with primary address %u. Enter the "
                                     "primary address of the meter (0 to 250) for this."),
                                  f.a, g.a));
            if (odd && !sure) return doubt();
        }
        *exact = x;
    } else if (!odd && NoData(r, last_, f)) {
        if (r == Result::NoReply && !acked) return r;        // niemand da
        const std::wstring s = Fmt(TR("Adresse %s wurde bestätigt, es kamen aber keine Daten. Welche Zähler dort hören, ist so nicht zu erkennen.",
                                      "Address %s was acknowledged, but no data arrived. Which meters listen there cannot be told this way."), addr.c_str());
        if (expect)
            return Refuse(s + TR(" Dafür die Sekundäradresse vollständig angeben: Kennnummer, Hersteller, Version, Medium.",
                                 " Enter the complete secondary address for this: ID, manufacturer, version, medium."));
        if (test) return Refuse(s + TR(" Dafür die Primäradresse des Zählers (0 bis 250) eingeben.", " Enter the primary address of the meter (0 to 250) for this."));
        if (!sure) return Refuse(s + TR(" Alle würden die Änderung übernehmen.", " All of them would accept the change."), DOUBT_TARGET);
        Log(LogKind::Warn, s);                               // Geraete ohne Messwerte sind nur ueber die Primaeradresse zu erreichen
    } else {
        return Refuse(NotSingle(addr, oddFault) + FindHint(opt_.de));
    }
    if (!exact) return Result::Ok;
    // Direkt vor dem Schreiben: Ein Zaehler, der sich nur ein FCB fuer beide Richtungen merkt, hielte 73 nach 7B sonst fuer eine Wiederholung
    r = SndNke(t.primary, acked ? 1 : 0);
    if (r == Result::Cancelled || r == Result::PortError) return r;
    if (r != Result::Ok)
        Log(LogKind::Warn, TR("SND_NKE blieb ohne Bestätigung. Ob der Zähler den folgenden Befehl ausführt oder für eine Wiederholung des vorigen hält, zeigt nur das Auslesen danach.",
                              "SND_NKE was not acknowledged. Whether the meter executes the next command or takes it for a repetition of the previous one is only shown by reading afterwards."));
    return Result::Ok;
}

Result Master::CheckRawTarget(uint8_t a, bool fcb, int accept)
{
    if (a == ADDR_BROADCAST) return Result::Ok;
    const bool sure = accept & DOUBT_TARGET;
    const std::wstring addr = std::to_wstring(a);
    const Flag single(single_);
    Frame f;
    fcbReq_[a] = sure || port_.SeesParity() ? !fcb : fcb;    // ohne Paritaetserkennung fragt ReqUd2Single zweimal, mit wechselndem FCB
    const Result r = sure ? ReqUd2(a, f, 0) : ReqUd2Single(a, f, std::max(opt_.retries, 3));
    if (r == Result::Cancelled || r == Result::PortError) return r;
    if (last_.second) return Refuse(NotSingle(addr, oddFault_) + FindHint(opt_.de));
    if (sure || (r == Result::Ok && !odd_)) return Result::Ok;
    if (r == Result::Ok) return Refuse(LateReply(addr, oddFault_), DOUBT_TARGET);
    if (!odd_ && NoData(r, last_, f))
        return Refuse(Fmt(r == Result::NoReply ? TR("Auf die Datenabfrage an Adresse %s kam keine Antwort.", "The data request to address %s got no reply.")
                                               : TR("Auf die Datenabfrage an Adresse %s kam nur eine Bestätigung (E5), keine Daten.",
                                                    "The data request to address %s only got an acknowledge (E5), no data."), addr.c_str()) +
                          TR(" Welche Zähler dort hören, ist so nicht zu erkennen; alle würden die Änderung übernehmen.",
                             " Which meters listen there cannot be told this way; all of them would accept the change."), DOUBT_TARGET);
    return Refuse(NotSingle(addr, oddFault_) + FindHint(opt_.de), DOUBT_TARGET);
}

Result Master::ReadAll(const Target& t, bool nkeFirst, bool allTelegrams, std::vector<Telegram>& out)
{
    Result r;
    if (t.secondary) {
        r = Address(t);
        if (r != Result::Ok) return r;
    } else if (nkeFirst) {
        r = SndNke(t.primary);
        if (r == Result::Cancelled || r == Result::PortError) return r;
        if (r != Result::Ok) Log(LogKind::Warn, TR("SND_NKE blieb ohne Bestätigung – lese trotzdem", "SND_NKE was not acknowledged – reading anyway"));
    }
    const uint8_t a = Addr(t);
    for (int i = 1;; ++i) {
        Frame f;
        r = ReqUd2(a, f);
        if (r != Result::Ok) return r;
        Telegram tg;
        DecodeResponse(f, tg, opt_.de);
        out.push_back(std::move(tg));
        if (!allTelegrams || !out.back().moreFollows) break;
        if (i == MAX_TELEGRAMS) {
            const std::wstring s = Fmt(TR("nach %d Telegrammen abgebrochen, der Zähler kündigt noch weitere an", "stopped after %d telegrams, the meter announces more"), i);
            Log(LogKind::Warn, TR("Auslesen unvollständig: ", "Readout incomplete: ") + s);
            if (out.back().error.empty()) out.back().error = s;
            break;
        }
        Log(LogKind::Info, TR("Der Zähler meldet weitere Telegramme – lese das nächste", "The meter reports more telegrams – reading the next one"));
    }
    return Result::Ok;
}

Result Master::Answers(const Target& t, int retries)
{
    if (t.secondary) return Select(t.sec, retries);
    if (retries < 0) retries = opt_.retries;
    const bool known = !Any(t.sec);
    const Result n = SndNke(t.primary, known ? std::min(retries, 1) : retries);
    if (n == Result::Cancelled || n == Result::PortError || (n == Result::Ok && !known)) return n;
    Frame f;
    Result r = ReqUd2(t.primary, f, retries);
    if (r == Result::Cancelled || r == Result::PortError) return r;
    SecondaryAddress have;
    if (r == Result::Ok && known && AddressFromResponse(f, have) && !Matches(t.sec, have)) {
        why_ = Fmt(TR("Unter Adresse %s antwortet ein anderer Zähler: erwartet %s, gelesen %s", "A different meter answers at address %s: expected %s, read %s"),
                   std::to_wstring(t.primary).c_str(), AddressText(t.sec).c_str(), AddressText(have).c_str());
        Log(LogKind::Warn, why_);
        last_.fault = Fault::Unexpected;
        return Result::Invalid;
    }
    // Eines von beiden genuegt: Bei schlechter Leitung kommt die Bestaetigung durch, die lange Datenantwort aber nicht
    return n == Result::Ok ? n : r;
}

namespace {
std::wstring PortCannot(int baud, bool isDe)
{
    return Fmt(TD("Der Anschluss lässt sich nicht auf %d Baud stellen (Grund im Protokoll). Der Zähler wäre nach dem Umstellen nicht mehr erreichbar.",
                  "The port cannot be set to %d baud (reason in the log). The meter could not be reached after the change."), baud);
}
} // namespace

Result Master::BaudFree(const Target& x, int baud, int accept)
{
    const int old = opt_.baud;
    if (baud == old) return Result::Ok;
    if (!SetBaud(baud)) return port_.Alive() && SetBaud(old) ? Refuse(PortCannot(baud, opt_.de)) : Result::PortError;
    const std::wstring addr = x.secondary ? AddressText(x.sec) : std::to_wstring(x.primary);
    Log(LogKind::Info, Fmt(TR("Antwortet unter Adresse %s mit %d Baud schon jemand?", "Does anyone already answer at address %s at %d baud?"), addr.c_str(), baud));
    // Zweimal keine Antwort: frei. Eine einzelne gestoerte kann auch eine Stoerung sein, zwei gelten als belegt
    int silent = 0, garbled = 0;
    Fault fault = Fault::None;
    Frame f;
    Result r = Result::NoReply;
    while (r != Result::Ok && silent < 2 && garbled < 2) {
        r = x.secondary ? Select(x.sec, 0) : (silent + garbled) % 2 ? ReqUd2(x.primary, f, 0) : SndNke(x.primary, 0);
        if (r == Result::Ok || r == Result::Cancelled || r == Result::PortError) break;
        if (r == Result::NoReply || last_.fault == Fault::Low) ++silent;
        else if (last_.fault == Fault::Unexpected) r = Result::Ok;      // fehlerfreies Telegramm, nur nicht das gefragte: Da ist jemand
        else {
            ++garbled;
            fault = last_.fault;
        }
    }
    SecondaryAddress have;
    bool known = false;
    if (r == Result::Ok) {
        // Manche Zaehler erkennen die Baudrate selbst und antworten mit jeder: Dann ist es derselbe
        r = ReqUd2Single(Addr(x), f, 1);
        known = r == Result::Ok && AddressFromResponse(f, have) && !Any(x.sec);
        if ((r == Result::Collision || r == Result::Invalid) && last_.fault != Fault::Unexpected) {
            garbled = 2;
            fault = last_.fault;
        } else if (r != Result::Cancelled && r != Result::PortError) {
            r = Result::Ok;
        }
    }
    const bool back = SetBaud(old);
    if (r == Result::PortError || !back) return Result::PortError;
    if (r == Result::Cancelled) return r;
    if (r != Result::Ok && garbled < 2) return Result::Ok;              // niemand
    if (known && Matches(x.sec, have) && (!x.secondary || f.a == x.primary)) {
        Log(LogKind::Info, Fmt(TR("Es ist derselbe Zähler: Er antwortet auch mit %d Baud", "It is the same meter: it answers at %d baud too"), baud));
        return Result::Ok;
    }
    if (r == Result::Ok && !known) {
        if (accept & DOUBT_BAUD) return Result::Ok;
        return Refuse(Fmt(TR("Mit %d Baud antwortet unter Adresse %s schon ein Gerät. Ob es derselbe Zähler ist, lässt sich ohne Kennung nicht feststellen. "
                             "Wäre es ein zweiter, ließen sich beide nach dem Umstellen nicht mehr trennen.",
                             "At %d baud a device already answers at address %s. Whether it is the same meter cannot be determined without an identification. "
                             "If it were a second one, the two could no longer be told apart after the change."), baud, addr.c_str()), DOUBT_BAUD);
    }
    std::wstring s = r == Result::Ok
        ? Fmt(TR("Mit %d Baud antwortet unter Adresse %s schon ein anderes Gerät (%s). Nach dem Umstellen wären dort zwei, die sich nicht mehr trennen lassen.",
                 "At %d baud another device already answers at address %s (%s). After the change there would be two that can no longer be told apart."),
              baud, addr.c_str(), AddressText(have).c_str())
        : Fmt(TR("Mit %d Baud kommen unter Adresse %s gestörte Antworten (%s). Nach dem Umstellen wäre der Zähler dort nicht eindeutig zu erreichen.",
                 "At %d baud garbled replies arrive at address %s (%s). After the change the meter could not be reached there unambiguously."),
              baud, addr.c_str(), FaultText(fault, opt_.de));
    if (!x.secondary)
        s += TR(" Dafür die vollständige Sekundäradresse des Zählers verwenden (Kennnummer, Hersteller, Version, Medium) oder zuerst jedem Gerät eine eigene "
                "Primäradresse geben.",
                " Use the complete secondary address of the meter for this (ID, manufacturer, version, medium) or first give each device its own primary "
                "address.");
    return Refuse(s);
}

Result Master::ChangeBaud(const Target& t, int newBaud, int accept)
{
    if (!BaudCI(newBaud)) return Result::Invalid;
    if (port_.FixedSettings())
        // transparentes Gateway: der Zaehler waere danach nicht mehr erreichbar, bis jemand das Gateway umstellt
        return Refuse(TR("Über ein transparentes Gateway lässt sich der Zähler nach dem Umstellen der Baudrate nicht mehr erreichen. "
                         "Dafür das Gateway mit RFC 2217 anlegen oder einen Pegelwandler am PC verwenden.",
                         "Through a transparent gateway the meter could not be reached after changing the baud rate. "
                         "Add the gateway with RFC 2217 or use a level converter at the PC for this."));
    const int old = opt_.baud;
    if (newBaud != old) {
        // Zuerst, damit der Bus gar nicht erst gefragt wird, wenn es am Anschluss scheitert
        const bool can = SetBaud(newBaud);
        if (!port_.Alive() || !SetBaud(old)) return Result::PortError;
        if (!can) return Refuse(PortCannot(newBaud, opt_.de));
    }
    Target x = t;
    if (Addr(t) != ADDR_BROADCAST) {
        Result r = AddressForWrite(t, &x, -1, accept);
        if (r == Result::Ok) r = BaudFree(x, newBaud, accept);
        if (r != Result::Ok) return r;
    }
    return SwitchBaud(x, newBaud);
}

Result Master::SwitchBaud(const Target& x, int newBaud)
{
    const uint8_t ci = BaudCI(newBaud);
    if (!ci) return Result::Invalid;
    const int old = opt_.baud;
    const bool all = Addr(x) == ADDR_BROADCAST;
    auto answers = [&](int baud) {
        if (!SetBaud(baud)) return Result::PortError;
        Log(LogKind::Info, Fmt(TR("Schnittstelle auf %d Baud gestellt – antwortet der Zähler?", "Port set to %d baud – does the meter answer?"), baud));
        return Answers(x);
    };
    // Ab dem Senden kann der Zaehler umgestellt sein: erst klaeren, womit er antwortet, dann abbrechen
    struct KeepGoing {
        bool& f;
        const bool before;
        explicit KeepGoing(bool& b) : f(b), before(b) {}
        ~KeepGoing() { f = before; }
    } keep(ignoreCancel_);
    Result r = Result::NoReply, sent = Result::NoReply, back = Result::PortError;
    std::wstring other;                                      // z. B. ein anderer Zaehler
    for (bool again = false;; again = true) {
        // Auswahl bzw. SND_NKE direkt davor: Das FCB beginnt neu (siehe AddressForWrite)
        const Result ready = x.secondary ? Select(x.sec) : SndNke(x.primary, 1);
        if (!again && (ready == Result::Cancelled || ready == Result::PortError || (x.secondary && ready != Result::Ok))) return ready;
        ignoreCancel_ = true;
        back = Result::PortError;
        sent = SendAck(Addr(x), ci, {}, -1);
        Sleep(150);
        if (sent != Result::PortError && all) {
            const ExchangeInfo blind = last_;
            if (!SetBaud(newBaud)) return Result::PortError;
            last_ = blind;
            Log(LogKind::Warn, Fmt(TR("Schnittstelle auf %d Baud umgestellt. Den Rundruf bestätigt kein Zähler – ob sie umgestellt haben, zeigt erst das Auslesen.",
                                      "Port switched to %d baud. No meter acknowledges the broadcast – only reading shows whether they have switched."), newBaud));
            return Result::Ok;
        }
        r = sent == Result::PortError ? sent : answers(newBaud);
        if (r == Result::Ok) return r;
        other = last_.fault == Fault::Unexpected ? why_ : std::wstring();
        if (r != Result::PortError) back = newBaud != old ? answers(old) : r;
        // Ohne Bestaetigung auf SND_NKE ist offen, welches FCB der Zaehler erwartet. Hat er den Befehl nur bestaetigt, gilt es beim zweiten Mal
        if (again || back != Result::Ok || sent != Result::Ok || ready == Result::Ok) break;
        Log(LogKind::Info, TR("SND_NKE blieb ohne Bestätigung, der Befehl wurde bestätigt, aber nicht ausgeführt – sende ihn mit gewechseltem FCB noch einmal",
                              "SND_NKE was not acknowledged, the command was acknowledged but not executed – sending it again with the FCB toggled"));
    }
    if (back == Result::Ok) {
        why_ = Fmt(sent == Result::Ok ? TR("Der Zähler hat die Umstellung auf %d Baud bestätigt, antwortet aber weiter mit %d Baud. Er hat die neue Baudrate nicht übernommen.",
                                           "The meter acknowledged the change to %d baud but still answers at %d baud. It has not adopted the new baud rate.")
                                      : TR("Der Zähler hat die Umstellung auf %d Baud nicht bestätigt und antwortet weiter mit %d Baud. Ob er die neue Baudrate kann, steht in seinem Datenblatt.",
                                           "The meter did not acknowledge the change to %d baud and still answers at %d baud. Whether it supports the new baud rate is in its data sheet."),
                   newBaud, old);
    } else {
        const std::wstring reason = !other.empty() ? other : ResultText(r == Result::PortError || back != Result::PortError ? r : back, opt_.de);
        why_ = Fmt(TR("Die Umstellung auf %d Baud ist gesendet, aber nicht geprüft (%s). Mit welcher Baudrate der Zähler jetzt antwortet, ist offen: in Frage "
                      "kommen %d und %d Baud. „Bus durchsuchen“ mit „Baudrate des Zählers an der Adresse oben suchen“ stellt es fest.",
                      "The change to %d baud was sent but not verified (%s). Which baud rate the meter answers at now is open: %d and %d baud are possible. "
                      "“Scan bus” with “Search the baud rate of the meter at the address above” finds out."),
                   newBaud, reason.c_str(), old, newBaud);
        if (back == Result::PortError) r = back;
    }
    Log(LogKind::Error, why_);
    return r;
}

int Master::Listen(uint8_t* buf, size_t n, DWORD timeoutMs, DWORD& uartFlags)
{
    int k = port_.Read(buf, n, timeoutMs);
    uartFlags |= port_.TakeErrorFlags();
    return k;
}

bool Master::SetBaud(int baud)
{
    if (baud == opt_.baud && port_.Baud() == baud) return true;
    if (port_.FixedSettings()) {
        Log(LogKind::Error, Fmt(TR("Transparentes Gateway: Die Baudrate stellt man im Gateway ein – MBusConfBox kann nicht von %d auf %d Baud umstellen "
                                   "(dafür das Gateway mit RFC 2217 anlegen).",
                                   "Transparent gateway: the baud rate is set in the gateway – MBusConfBox cannot switch from %d to %d baud "
                                   "(add the gateway with RFC 2217 for that)."),
                                opt_.baud, baud));
        return false;
    }
    std::wstring err;
    if (!port_.Configure(baud, port::Parity::Even, err)) {
        Log(LogKind::Error, err);
        return false;
    }
    if (const std::wstring n = port_.TakeNote(); !n.empty()) Log(LogKind::Warn, n);
    opt_.baud = baud;
    if (!port_.FastTimeout()) Sleep(50);           // Leitung nach dem Umschalten ruhig werden lassen
    port_.Purge();
    return true;
}

Result Master::Raw(const Bytes& tx, bool expectReply, Frame& rx)
{
    return Exchange(tx, expectReply, rx, -1, TR("eigenes Telegramm", "own telegram"));
}

// ================================================================== Bus-Suche

std::wstring FoundAddress(const Found& f)
{
    if (f.ambiguous) return {};
    if (!f.viaSecondary) return std::to_wstring(f.primary);
    SecondaryAddress s = f.sec;
    if (s.man == 0xFFFF) s.version = s.medium = 0xFF;      // feste Datenstruktur: Die Antwort nennt nur die Kennnummer zuverlaessig
    return AddressText(s);
}

Result ScanPrimary(Master& m, int from, int to, bool readInfo, const FoundFn& found, const ProgressFn& progress)
{
    const bool isDe = m.De();
    const int retries = std::min(m.Retries(), 1);
    for (int a = from; a <= to; ++a) {
        if (m.Cancelled()) return Result::Cancelled;
        if (progress) progress(a - from, to - from + 1, Fmt(TD("Primäradresse %d", "Primary address %d"), a));
        Result r = m.SndNke((uint8_t)a, retries);
        if (r == Result::Cancelled || r == Result::PortError) return r;
        if (r == Result::NoReply || m.Last().fault == Fault::Low) continue;   // Pegel 0 ist keine Antwort (steht im Protokoll)
        Found fd;
        fd.primary = (uint8_t)a;
        if (r != Result::Ok) {
            fd.ambiguous = true;
            fd.note = TD("Antwort gestört – ob mehrere Geräte antworten, zeigt die Sekundärsuche",
                         "reply garbled – a secondary scan shows whether several devices answer");
        } else if (readInfo) {
            Frame f;
            Result r2 = m.ReqUd2Single((uint8_t)a, f, retries);
            if (r2 == Result::Cancelled || r2 == Result::PortError) return r2;
            if (r2 == Result::Ok) {
                Telegram tg;
                DecodeResponse(f, tg, isDe);
                if (tg.h.present) {
                    fd.haveSec = true;
                    memcpy(fd.sec.id, tg.h.id, 4);
                    fd.sec.man = tg.h.fixed ? 0xFFFF : tg.h.man;
                    fd.sec.version = tg.h.fixed ? 0xFF : tg.h.version;
                    fd.sec.medium = tg.h.medium;
                }
                if (m.Trouble())
                    fd.note = TD("fehlerfrei erst nach einer gestörten Antwort – ob mehrere Geräte antworten, zeigt die Sekundärsuche",
                                 "clean only after a garbled reply – a secondary scan shows whether several devices answer");
            } else if (m.Last().fault == Fault::Unexpected) {
                // gueltiges Telegramm, aber nicht von dieser Adresse (oder nur eine Bestaetigung: dann liefert der Zaehler keine Daten)
                fd.ambiguous = f.type != FrameType::Ack;
                fd.note = m.Why();
            } else if (r2 != Result::NoReply && m.Last().fault != Fault::Low) {
                // Bestaetigungen (E5) ueberlagern sich unauffaellig, Datentelegramme nicht
                fd.ambiguous = true;
                fd.note = TD("Daten gestört – ob mehrere Geräte antworten, zeigt die Sekundärsuche",
                             "data garbled – a secondary scan shows whether several devices answer");
            } else {
                fd.note = std::wstring(TD("Lesen: ", "reading: ")) + ResultText(r2, isDe);
            }
        }
        found(fd);
    }
    if (progress) progress(to - from + 1, to - from + 1, L"");
    return Result::Ok;
}

namespace {

struct SecScan {
    Master& m;
    const FoundFn& found;
    const ProgressFn& progress;
    SecondaryAddress base;
    int probes = 0;
    bool isDe;
    std::vector<SecondaryAddress> seen;       // gefundene Kennungen
    struct Other {
        SecondaryAddress have;
        std::wstring pattern;
    };
    std::vector<Other> others;                // antworten auf ein Muster, das nicht zu ihrer Kennung passt

    static bool Same(const SecondaryAddress& a, const SecondaryAddress& b)
    {
        return memcmp(a.id, b.id, 4) == 0 && a.man == b.man && a.version == b.version && a.medium == b.medium;
    }

    // Zaehler, die nur mit unpassender Kennung geantwortet haben, trotzdem nennen
    void ReportOthers()
    {
        for (const Other& o : others) {
            if (std::any_of(seen.begin(), seen.end(), [&](const SecondaryAddress& s) { return Same(s, o.have); })) continue;
            seen.push_back(o.have);
            Found fd;
            fd.viaSecondary = fd.haveSec = fd.ambiguous = true;
            fd.sec = o.have;
            fd.note = Fmt(TD("antwortet auf das Suchmuster %s, obwohl diese Kennnummer nicht dazu passt",
                             "answers to the search pattern %s although this ID does not match it"), o.pattern.c_str());
            found(fd);
        }
    }

    Result Probe(const std::wstring& pattern, int topIndex)
    {
        if (m.Cancelled()) return Result::Cancelled;
        SecondaryAddress s = base;
        ParseBcdId(pattern, s.id, true);
        ++probes;
        if (progress && topIndex >= 0) progress(topIndex, 10, Fmt(TD("Suche %s (%d Anfragen)", "Searching %s (%d requests)"), pattern.c_str(), probes));
        Result r = m.Select(s, 1);
        if (r == Result::Cancelled || r == Result::PortError) return r;
        if (r == Result::NoReply) return Result::Ok;
        if (m.Last().fault == Fault::Low) return Result::Ok;   // Pegel 0 ist keine Kollision: nicht weiter verzweigen
        size_t f = pattern.find(L'F');
        bool silent = false;
        if (r == Result::Ok) {                 // eine Bestaetigung – es kann trotzdem mehr als ein Geraet sein
            Frame fr;
            Result r2 = m.ReqUd2Single(ADDR_NETWORK, fr, 1);
            if (r2 == Result::Cancelled || r2 == Result::PortError) return r2;
            // Erst gestoert, dann fehlerfrei: Meint das Muster mehrere Zaehler, kann einer davon gerade geschwiegen haben. Weiter verzweigen
            const bool mixed = r2 == Result::Ok && m.Trouble() && f != std::wstring::npos;
            if (r2 == Result::Ok && !mixed) {
                Telegram tg;
                DecodeResponse(fr, tg, isDe);
                Found fd;
                fd.primary = fr.a;
                fd.viaSecondary = true;
                if (tg.h.present) {
                    fd.haveSec = true;
                    memcpy(fd.sec.id, tg.h.id, 4);
                    fd.sec.man = tg.h.fixed ? 0xFFFF : tg.h.man;
                    fd.sec.version = tg.h.fixed ? 0xFF : tg.h.version;
                    fd.sec.medium = tg.h.medium;
                    AddressFromResponse(fr, s);
                    seen.push_back(s);
                } else {
                    fd.sec = s;
                    fd.ambiguous = f != std::wstring::npos;
                    fd.note = TD("Antwort ohne Kopf", "reply without header");
                }
                found(fd);
                return Result::Ok;
            }
            if (r2 == Result::NoReply) return Result::Ok;
            if (!mixed && m.Last().fault == Fault::Unexpected) {
                silent = fr.type == FrameType::Ack;
                if (!silent) {
                    // Gueltige Daten, aber von einem Zaehler, den das Muster nicht meint: nicht weiter verzweigen
                    SecondaryAddress have;
                    if (AddressFromResponse(fr, have)) others.push_back({ have, pattern });
                    return Result::Ok;
                }
            }
        }
        if (f == std::wstring::npos) {        // Kennnummer vollstaendig und trotzdem Kollision
            Found fd;
            fd.viaSecondary = true;
            fd.sec = s;
            fd.ambiguous = !silent;
            fd.note = silent ? TD("bestätigt die Auswahl, liefert aber keine Daten", "acknowledges the selection but delivers no data")
                             : TD("mehrere Geräte mit gleicher Kennnummer", "several devices with the same ID");
            found(fd);
            return Result::Ok;
        }
        for (int d = 0; d <= 9; ++d) {
            std::wstring p = pattern;
            p[f] = (wchar_t)(L'0' + d);
            Result r3 = Probe(p, topIndex < 0 ? d : topIndex);
            if (r3 != Result::Ok) return r3;
        }
        return Result::Ok;
    }
};

} // namespace

Result ScanSecondary(Master& m, const std::wstring& mask, const SecondaryAddress& filter, const FoundFn& found, const ProgressFn& progress)
{
    std::wstring p;
    for (wchar_t c : mask)
        if (c != L' ') p += (wchar_t)towupper(c);
    if (p.size() != 8) return Result::Invalid;
    SecScan s{ m, found, progress, filter, 0, m.De(), {}, {} };
    Result r = s.Probe(p, -1);
    s.ReportOthers();
    if (r == Result::Ok) {
        m.SndNke(ADDR_NETWORK, 0);            // Auswahl aufheben
        if (progress) progress(10, 10, L"");
    }
    return r;
}

// ================================================================== Baudrate suchen

const int kBaudSearchOrder[8] = { 2400, 9600, 300, 1200, 4800, 19200, 38400, 600 };

Result FindBaud(Master& m, const Target& t, int& found, const ProgressFn& progress, int skip, bool thorough)
{
    const bool isDe = m.De();
    found = 0;
    if (!t.secondary && t.primary == ADDR_BROADCAST) return Result::Invalid;     // Rundruf: niemand antwortet
    if (m.FixedBaud()) {
        m.Log(LogKind::Warn, TD("Baudrate-Suche übersprungen: Über ein transparentes Gateway lässt sich die Baudrate nicht durchprobieren.",
                                "Baud rate search skipped: the baud rate cannot be tried out through a transparent gateway."));
        return Result::NoReply;
    }
    const int before = m.Baud();
    const int passes = thorough && !t.secondary ? 2 : 1, total = (skip ? 7 : 8) * passes;
    int pos = 0, garbled = 0;
    std::wstring cannot;                               // Baudraten, die der Anschluss nicht kann
    for (int pass = 0; pass < passes && !found && !garbled; ++pass) {
        for (int b : kBaudSearchOrder) {
            if (b == skip) continue;
            if (m.Cancelled()) return Result::Cancelled;
            if (progress) progress(pos, total, Fmt(TD("%d Baud", "%d baud"), b));
            ++pos;
            if (!m.SetBaud(b)) {
                if (!m.PortAlive()) return Result::PortError;
                if (!pass) cannot += (cannot.empty() ? L"" : L", ") + std::to_wstring(b);
                continue;
            }
            m.Log(LogKind::Info, Fmt(pass ? TD("Baudrate-Suche: %d Baud, Datenabfrage ohne SND_NKE", "Baud rate search: %d baud, data request without SND_NKE")
                                          : TD("Baudrate-Suche: %d Baud", "Baud rate search: %d baud"), b));
            // Ein Zaehler mit anderer Baudrate sieht nur Stoerzeichen und schweigt. Eine gestoerte Antwort heisst
            // also: hier hat jemand verstanden (vermutlich mehrere Geraete an derselben Adresse).
            Frame f;
            Result r = t.secondary ? m.Select(t.sec, 1) : pass ? m.ReqUd2(t.primary, f, 0) : m.SndNke(t.primary, 1);
            if (r == Result::Cancelled || r == Result::PortError) return r;
            if (r == Result::Ok) {
                found = b;
                break;
            }
            if ((r == Result::Collision || r == Result::Invalid) && m.Last().fault != Fault::Low && !garbled) garbled = b;
        }
    }
    if (!found && garbled) {
        found = garbled;
        if (!m.SetBaud(garbled)) return Result::PortError;
        m.Log(LogKind::Warn, Fmt(TD("Keine fehlerfreie Antwort; die erste gestörte kam mit %d Baud – weiter mit dieser Baudrate",
                                    "No clean reply; the first garbled one came at %d baud – continuing at this baud rate"), garbled));
    }
    if (progress) progress(total, total, L"");
    if (!cannot.empty())
        m.Log(LogKind::Warn, Fmt(TD("Nicht geprüft, weil der Anschluss sie nicht kann: %s Baud", "Not checked because the port does not support them: %s baud"), cannot.c_str()));
    if (!found) {
        m.SetBaud(before);
        m.Log(LogKind::Warn, TD("Mit keiner Baudrate eine Antwort", "No reply at any baud rate"));
        return Result::NoReply;
    }
    m.Log(LogKind::Info, Fmt(TD("Der Zähler antwortet mit %d Baud", "The meter answers at %d baud"), found));
    return Result::Ok;
}

} // namespace mbus
