// MBusConfBox - M-Bus-Master (Sicherungsschicht mit Zeitverhalten, Wiederholungen, Bus-Suche)
#include "master.h"
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cwchar>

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

// ================================================================== Master

Master::Master(port::Port& p, const Options& o, LogFn log, const std::atomic<bool>* cancel)
    : port_(p), opt_(o), log_(std::move(log)), cancel_(cancel)
{
    std::fill(std::begin(fcb_), std::end(fcb_), true);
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
    DWORD start = GetTickCount(), lastByte = 0;
    for (;;) {
        if (Cancelled()) return Result::Cancelled;
        DWORD now = GetTickCount();
        if (buf.empty()) {
            if (now - start >= first) break;
        } else if (now - lastByte >= inter) {
            break;
        }
        int n = port_.Read(tmp, sizeof tmp, std::min<DWORD>(100, first));
        if (n < 0) {
            Log(LogKind::Error, TR("Lesefehler an der Schnittstelle", "Read error on the port"));
            return Result::PortError;
        }
        if (n == 0) continue;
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
                int n2 = port_.Read(tmp, sizeof tmp, grace);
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

Result Master::Exchange(const Bytes& tx, bool expectReply, Frame& rx, int retries, const wchar_t* what)
{
    if (retries < 0) retries = opt_.retries;
    Result last = Result::NoReply;
    for (int attempt = 0; attempt <= retries; ++attempt) {
        if (Cancelled()) return Result::Cancelled;
        port_.Purge();
        port_.TakeErrorFlags();
        last_ = {};
        lastCounted_ = false;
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
            return Result::Ok;
        }
        last = ReceiveOnce(tx, rx);
        if (last != Result::Cancelled && last != Result::PortError && (ctrBaud_ == 0 || ctrBaud_ == opt_.baud)) {
            lastCounted_ = true;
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
        Log(LogKind::Warn, last_.fault == Fault::Low ? FaultText(Fault::Low, opt_.de)
                           : last_.second ? TR("zweites vollständiges Telegramm nach der Antwort: mindestens zwei Geräte antworten",
                                               "second complete frame after the reply: at least two devices answer")
                                          : ResultText(last, opt_.de));
    }
    return last;
}

Result Master::SndNke(uint8_t a, int retries)
{
    Frame f;
    Result r = Exchange(MakeShort(C_SND_NKE, a), a != ADDR_BROADCAST, f, retries, nullptr);
    if (r != Result::Ok || a == ADDR_BROADCAST) return r;
    if (f.type != FrameType::Ack) {
        Unexpected();
        return Result::Invalid;
    }
    fcb_[a] = true;
    return r;
}

Result Master::ReqUd2(uint8_t a, Frame& rsp, int retries)
{
    uint8_t c = fcb_[a] ? (uint8_t)(C_REQ_UD2 | 0x20) : C_REQ_UD2;
    Result r = Exchange(MakeShort(c, a), true, rsp, retries, nullptr);
    if (r != Result::Ok) return r;
    if (rsp.type != FrameType::Long || (rsp.c & 0xCF) != C_RSP_UD) {
        Log(LogKind::Warn, TR("Unerwartete Antwort auf REQ_UD2", "Unexpected reply to REQ_UD2"));
        Unexpected();
        return Result::Invalid;
    }
    fcb_[a] = !fcb_[a];
    return r;
}

Result Master::SendAck(uint8_t a, uint8_t ci, const Bytes& data, int retries)
{
    uint8_t c = fcb_[a] ? (uint8_t)(C_SND_UD | 0x20) : C_SND_UD;
    Frame f;
    Result r = Exchange(MakeLong(c, a, ci, data), a != ADDR_BROADCAST, f, retries, nullptr);
    if (r != Result::Ok || a == ADDR_BROADCAST) return r;
    if (f.type != FrameType::Ack) {
        Log(LogKind::Warn, TR("Statt der Bestätigung (E5) kam ein anderes Telegramm", "Received another frame instead of the acknowledge (E5)"));
        Unexpected();
        return Result::Invalid;
    }
    fcb_[a] = !fcb_[a];
    return r;
}

Result Master::SndUd(uint8_t a, uint8_t ci, const Bytes& data) { return SendAck(a, ci, data, -1); }

Result Master::Select(const SecondaryAddress& s, int retries)
{
    Frame f;
    Result r = Exchange(MakeLong(C_SND_UD, ADDR_NETWORK, CI_SELECT, s.Encode()), true, f, retries, nullptr);
    if (r != Result::Ok) return r;
    if (f.type != FrameType::Ack) {
        Unexpected();
        return Result::Invalid;
    }
    fcb_[ADDR_NETWORK] = true;
    return r;
}

Result Master::Address(const Target& t)
{
    if (!t.secondary) return Result::Ok;
    Result r = Select(t.sec);
    if (r == Result::NoReply) Log(LogKind::Warn, TR("Kein Zähler mit dieser Sekundäradresse gefunden", "No meter found with this secondary address"));
    return r;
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
    for (int i = 0; i < 16; ++i) {
        Frame f;
        r = ReqUd2(a, f);
        if (r != Result::Ok) return r;
        Telegram tg;
        DecodeResponse(f, tg, opt_.de);
        out.push_back(std::move(tg));
        if (!allTelegrams || !out.back().moreFollows) break;
        Log(LogKind::Info, TR("Der Zähler meldet weitere Telegramme – lese das nächste", "The meter reports more telegrams – reading the next one"));
    }
    return Result::Ok;
}

Result Master::ChangeBaud(const Target& t, int newBaud)
{
    uint8_t ci = BaudCI(newBaud);
    if (!ci) return Result::Invalid;
    if (port_.FixedSettings()) {
        // transparentes Gateway: der Zaehler waere danach nicht mehr erreichbar, bis jemand das Gateway umstellt
        Log(LogKind::Error, TR("Baudrate nicht umgestellt: Über ein transparentes Gateway lässt sich der Zähler danach nicht mehr erreichen. "
                               "Dafür das Gateway mit RFC 2217 anlegen oder einen Pegelwandler am PC verwenden.",
                               "Baud rate not changed: through a transparent gateway the meter could not be reached afterwards. "
                               "Add the gateway with RFC 2217 or use a level converter at the PC for this."));
        return Result::Invalid;
    }
    Result r = Address(t);
    if (r != Result::Ok) return r;
    r = SendAck(Addr(t), ci, {}, -1);
    if (r != Result::Ok) return r;
    Sleep(150);
    if (!SetBaud(newBaud)) return Result::PortError;
    Log(LogKind::Info, Fmt(TR("Schnittstelle auf %d Baud umgestellt – prüfe die Verbindung …", "Port switched to %d baud – checking the connection …"), newBaud));
    if (Addr(t) == ADDR_BROADCAST) return Result::Ok;
    return t.secondary ? Select(t.sec) : SndNke(t.primary);
}

void Master::Unexpected()
{
    last_.fault = Fault::Unexpected;
    if (lastCounted_ && ctr_.ok > 0) {
        --ctr_.ok;
        if (last_.replyMs >= 0 && ctr_.replyN > 0) {
            --ctr_.replyN;
            ctr_.replySum -= last_.replyMs;
        }
    }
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
            fd.note = TD("gestörte Antwort – ob mehrere Geräte diese Adresse haben, zeigt die Sekundärsuche",
                         "garbled reply – a secondary scan shows whether several devices have this address");
        } else if (readInfo) {
            Frame f;
            Result r2 = m.ReqUd2((uint8_t)a, f, retries);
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
            } else if (r2 == Result::Collision || r2 == Result::Invalid) {
                // Bestaetigungen (E5) ueberlagern sich unauffaellig, Datentelegramme nicht
                fd.note = TD("Bestätigung sauber, Daten gestört – ob mehrere Geräte diese Adresse haben, zeigt die Sekundärsuche",
                             "acknowledge clean, data garbled – a secondary scan shows whether several devices have this address");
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
        if (r == Result::Ok) {                 // eine Bestaetigung – es kann trotzdem mehr als ein Geraet sein
            Frame fr;
            Result r2 = m.ReqUd2(ADDR_NETWORK, fr, 1);
            if (r2 == Result::Cancelled || r2 == Result::PortError) return r2;
            if (r2 == Result::Ok) {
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
                } else {
                    fd.sec = s;
                    fd.note = TD("Antwort ohne Kopf", "reply without header");
                }
                found(fd);
                return Result::Ok;
            }
            if (r2 == Result::NoReply) return Result::Ok;
        }
        if (f == std::wstring::npos) {        // Kennnummer vollstaendig und trotzdem Kollision
            Found fd;
            fd.viaSecondary = true;
            fd.sec = s;
            fd.note = TD("mehrere Geräte mit gleicher Kennnummer", "several devices with the same ID");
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
    SecScan s{ m, found, progress, filter, 0, m.De() };
    Result r = s.Probe(p, -1);
    if (r == Result::Ok) {
        m.SndNke(ADDR_NETWORK, 0);            // Auswahl aufheben
        if (progress) progress(10, 10, L"");
    }
    return r;
}

// ================================================================== Baudrate suchen

const int kBaudSearchOrder[8] = { 2400, 9600, 300, 1200, 4800, 19200, 38400, 600 };

Result FindBaud(Master& m, const Target& t, int& found, const ProgressFn& progress, int skip)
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
    const int total = skip ? 7 : 8;
    int pos = 0, garbled = 0;
    for (int b : kBaudSearchOrder) {
        if (b == skip) continue;
        if (m.Cancelled()) return Result::Cancelled;
        if (progress) progress(pos, total, Fmt(TD("%d Baud", "%d baud"), b));
        ++pos;
        if (!m.SetBaud(b)) return Result::PortError;
        m.Log(LogKind::Info, Fmt(TD("Baudrate-Suche: %d Baud", "Baud rate search: %d baud"), b));
        // Ein Zaehler mit anderer Baudrate sieht nur Stoerzeichen und schweigt. Eine gestoerte Antwort heisst
        // also: hier hat jemand verstanden (vermutlich mehrere Geraete an derselben Adresse).
        Result r = t.secondary ? m.Select(t.sec, 1) : m.SndNke(t.primary, 1);
        if (r == Result::Cancelled || r == Result::PortError) return r;
        if (r == Result::Ok) {
            found = b;
            break;
        }
        if ((r == Result::Collision || r == Result::Invalid) && m.Last().fault != Fault::Low && !garbled) garbled = b;
    }
    if (!found && garbled) {
        found = garbled;
        if (!m.SetBaud(garbled)) return Result::PortError;
        m.Log(LogKind::Warn, Fmt(TD("Keine fehlerfreie Antwort; die erste gestörte kam mit %d Baud – weiter mit dieser Baudrate",
                                    "No clean reply; the first garbled one came at %d baud – continuing at this baud rate"), garbled));
    }
    if (progress) progress(total, total, L"");
    if (!found) {
        m.SetBaud(before);
        m.Log(LogKind::Warn, TD("Mit keiner Baudrate eine Antwort", "No reply at any baud rate"));
        return Result::NoReply;
    }
    m.Log(LogKind::Info, Fmt(TD("Der Zähler antwortet mit %d Baud", "The meter answers at %d baud"), found));
    return Result::Ok;
}

} // namespace mbus
