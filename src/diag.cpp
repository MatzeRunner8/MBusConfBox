// MBusConfBox - Fehlersuche am M-Bus (Leitungstest, Verbindungsqualitaet, Baudraten am Bus, Assistent)
#include "diag.h"
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cwchar>

namespace diag {

using mbus::Fault;
using mbus::Frame;
using mbus::LogKind;
using mbus::Master;
using mbus::ProgressFn;
using mbus::Result;
using mbus::Target;

namespace {

#define T(d, e) (de ? L##d : L##e)

std::wstring Fmt(const wchar_t* f, ...)
{
    wchar_t b[2048];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

bool Stop(Result r) { return r == Result::Cancelled || r == Result::PortError; }

// Ist der Zaehler unter t erreichbar? (primaer: SND_NKE, sekundaer: Auswahl)
Result Ping(Master& m, const Target& t, int retries = -1)
{
    return t.secondary ? m.Select(t.sec, retries) : m.SndNke(t.primary, retries);
}

std::wstring BaudList(const std::vector<int>& v, bool de)
{
    std::wstring s;
    for (int b : v) {
        if (!s.empty()) s += L", ";
        s += Fmt(T("%d Baud", "%d baud"), b);
    }
    return s;
}

std::wstring NobodyText(bool de)
{
    return T("Mit keiner Baudrate antwortet ein Gerät – weder auf die Adresse noch auf die Testadresse 254 noch auf die Sekundärsuche. Mögliche Ursachen:\n"
             "• Leitung unterbrochen, Klemme lose oder der falsche Strang angeschlossen (die Polung ist beim M-Bus egal)\n"
             "• Busspannung am Zähler fehlt oder ist zu niedrig – an den Klemmen des Zählers messen\n"
             "• Zu viele Zähler am Micro-Master – er versorgt nur wenige; Zähler einzeln anschließen\n"
             "• Der Zähler hat keine M-Bus-Schnittstelle oder sie ist nicht aktiviert (Nachrüstmodul, Einstellung beim Hersteller)\n"
             "• Batteriezähler antworten teils nur begrenzt oft am Tag oder müssen erst geweckt werden\n"
             "• Ausgelesen wird über einen optischen Kopf statt über den M-Bus: dann oben „ZVEI-Optokopf“ einschalten",
             "No device answers at any baud rate – neither at the address nor at the test address 254 nor to the secondary search. Possible causes:\n"
             "• Line interrupted, loose terminal or the wrong branch connected (polarity does not matter on the M-Bus)\n"
             "• Bus voltage at the meter missing or too low – measure at the meter's terminals\n"
             "• Too many meters on the Micro-Master – it powers only a few; connect meters one at a time\n"
             "• The meter has no M-Bus interface or it is not activated (retrofit module, manufacturer setting)\n"
             "• Battery meters may answer only a limited number of times per day or have to be woken up first\n"
             "• Reading via an optical probe instead of the M-Bus: then switch on “ZVEI optical head” above");
}

Finding Nobody(bool de)
{
    Finding f;
    f.level = Level::Error;
    f.check = T("Ergebnis", "Result");
    f.result = T("Kein Gerät antwortet", "No device answers");
    f.detail = NobodyText(de);
    return f;
}

std::wstring Header(const mbus::Telegram& tg, bool de)
{
    if (!tg.h.present || tg.h.fixed) return {};
    return Fmt(T("Kennnummer %s, Hersteller %s, Version %02X, Medium %02X (%s)", "ID %s, manufacturer %s, version %02X, medium %02X (%s)"),
               tg.h.idText.c_str(), mbus::ManufacturerString(tg.h.man).c_str(), tg.h.version, tg.h.medium, mbus::MediumName(tg.h.medium, de).c_str());
}

mbus::SecondaryAddress SecFromHeader(const mbus::Telegram& tg)
{
    mbus::SecondaryAddress s;
    memcpy(s.id, tg.h.id, 4);
    s.man = tg.h.man;
    s.version = tg.h.version;
    s.medium = tg.h.medium;
    return s;
}

// Zaehler zurueck auf orig stellen; findet ihn notfalls mit der Baudrate-Suche. Ein Abbruch wird dabei ueberhoert,
// damit der Zaehler nicht auf einer fremden Baudrate stehen bleibt.
Result Restore(Master& m, const Target& t, int orig)
{
    struct Guard {
        Master& m;
        ~Guard() { m.SetIgnoreCancel(false); }
    } g{ m };
    m.SetIgnoreCancel(true);
    if (m.Baud() != orig && m.ChangeBaud(t, orig) == Result::Ok) return Result::Ok;
    if (!m.SetBaud(orig)) return Result::PortError;
    Result r = Ping(m, t);
    if (r != Result::NoReply) return r == Result::PortError ? r : Result::Ok;
    int found = 0;
    r = mbus::FindBaud(m, t, found, nullptr, orig);
    if (r != Result::Ok) return r;
    return m.ChangeBaud(t, orig);
}

Finding CompareFinding(const Target& t, std::vector<Quality> qs, int orig, bool de)
{
    std::sort(qs.begin(), qs.end(), [](const Quality& a, const Quality& b) { return a.baud < b.baud; });
    Finding f;
    f.check = Fmt(T("Vergleich der Baudraten für Adresse %s", "Baud rate comparison for address %s"), t.Text().c_str());
    int origPct = 0, bestPct = -1, best = 0;
    std::wstring line;
    for (const Quality& q : qs) {
        if (!line.empty()) line += L" · ";
        if (q.unsupported) {
            line += Fmt(T("%d Baud: Umstellen klappte nicht", "%d baud: could not switch"), q.baud);
            continue;
        }
        const int pct = q.tries ? q.ok * 100 / q.tries : 0;
        line += Fmt(T("%d Baud: %d %%", "%d baud: %d %%"), q.baud, pct);
        if (q.baud == orig) origPct = pct;
        // beste Quote; bei Gleichstand die eingestellte Baudrate, sonst 2400
        if (pct > bestPct || (pct == bestPct && best != orig && (q.baud == orig || q.baud == 2400))) {
            bestPct = pct;
            best = q.baud;
        }
    }
    f.result = line;
    if (origPct >= 98 || best == orig || bestPct < 0) {
        f.level = origPct >= 98 ? Level::Ok : Level::Warn;
        f.detail = origPct >= 98 ? Fmt(T("Mit %d Baud läuft die Verbindung stabil – keine Umstellung nötig.", "At %d baud the connection is stable – no change needed."), orig)
                                 : std::wstring(T("Mit keiner anderen Baudrate wird es besser. Die Ursache liegt eher an Klemmen, Leitung oder Versorgung als an der Baudrate.",
                                                  "No other baud rate is better. The cause is more likely terminals, line or supply than the baud rate."));
    } else if (bestPct >= origPct + 10) {
        f.level = Level::Warn;
        f.detail = Fmt(T("Mit %d Baud antwortet der Zähler deutlich zuverlässiger (%d %% statt %d %%). Hohe Baudraten leiden zuerst unter langen Leitungen und hoher "
                         "Leitungskapazität. Den Zähler auf %d Baud umstellen – dann muss auch die Zentrale mit %d Baud fragen.",
                         "At %d baud the meter answers much more reliably (%d %% instead of %d %%). High baud rates suffer first from long lines and high "
                         "line capacitance. Switch the meter to %d baud – then the central unit has to ask at %d baud too."),
                       best, bestPct, origPct, best, best);
        f.fix = Fix::MeterBaud;
        f.target = t;
        f.from = orig;
        f.baud = best;
    } else {
        f.level = Level::Warn;
        f.detail = T("Die Baudraten unterscheiden sich kaum. Die Ursache liegt eher an Klemmen, Leitung oder Versorgung als an der Baudrate.",
                     "The baud rates hardly differ. The cause is more likely terminals, line or supply than the baud rate.");
    }
    return f;
}

} // namespace

const wchar_t* LevelText(Level l, bool de)
{
    switch (l) {
    case Level::Ok: return de ? L"OK" : L"OK";
    case Level::Warn: return de ? L"Achtung" : L"Warning";
    case Level::Error: return de ? L"Fehler" : L"Error";
    default: return de ? L"Info" : L"Info";
    }
}

std::wstring FixText(const Finding& f, bool de)
{
    switch (f.fix) {
    case Fix::MeterBaud: return Fmt(T("Zähler auf %d Baud umstellen …", "Switch meter to %d baud …"), f.baud);
    case Fix::PrimaryAddr: return Fmt(T("Primäradresse %d vergeben …", "Assign primary address %d …"), f.value);
    case Fix::UseAddress: return T("Adresse übernehmen und kopieren", "Use and copy address");
    case Fix::UseBaud: return Fmt(T("Oben %d Baud einstellen", "Set %d baud above"), f.baud);
    case Fix::ScanPrimary: return Fmt(T("Mit %d Baud nach Primäradressen suchen", "Scan primary addresses at %d baud"), f.baud);
    case Fix::ScanSecondary: return Fmt(T("Mit %d Baud nach Sekundäradressen suchen", "Scan secondary addresses at %d baud"), f.baud);
    default: return {};
    }
}

std::wstring AddressText(const mbus::SecondaryAddress& s)
{
    std::wstring a = mbus::BcdId(s.id);
    a += s.man != 0xFFFF ? L" " + mbus::ManufacturerString(s.man) : L" *";
    a += s.version != 0xFF ? Fmt(L" %02X", s.version) : L" *";
    a += s.medium != 0xFF ? Fmt(L" %02X", s.medium) : L" *";
    return a;
}

// ================================================================== Leitungstest

Result LineTest(Master& m, DWORD ms, LineStats& st, const ProgressFn& progress)
{
    st = {};
    const bool de = m.De();
    uint8_t buf[256];
    const ULONGLONG start = GetTickCount64();
    ULONGLONG lastByte = 0, burstStart = 0, lastProg = 0;
    bool inBurst = false;
    int burstBytes = 0, logged = 0, unlogged = 0;
    DWORD burstFlags = 0;
    mbus::Bytes sample;
    auto close = [&] {
        inBurst = false;
        const DWORD dur = (DWORD)(lastByte - burstStart);
        st.longestMs = std::max(st.longestMs, dur);
        if (logged >= 60) {
            ++unlogged;
            return;
        }
        ++logged;
        std::wstring s = Fmt(T("Störung: %d Zeichen", "Interference: %d characters"), burstBytes);
        if (dur >= 10) s += Fmt(T(" in %u ms", " in %u ms"), dur);
        if (!sample.empty()) s += L"   " + mbus::HexString(sample) + (burstBytes > (int)sample.size() ? L" …" : L"");
        const std::wstring u = port::Port::ErrorText(burstFlags, de);
        if (!u.empty()) s += L"   (" + u + L")";
        m.Log(LogKind::Warn, s);
    };
    m.Log(LogKind::Info, Fmt(T("Leitungstest: %u s lauschen, ohne zu senden", "Line test: listening for %u s without sending"), (unsigned)((ms + 500) / 1000)));
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now - start >= ms) break;
        if (m.Cancelled()) {
            if (inBurst) close();
            st.ms = (DWORD)(now - start);
            return Result::Cancelled;
        }
        if (progress && now - lastProg >= 500) {
            lastProg = now;
            progress((int)((now - start) / 1000), (int)(ms / 1000),
                     Fmt(T("Leitung: %u von %u s, %d Störzeichen", "Line: %u of %u s, %d interference characters"), (unsigned)((now - start) / 1000),
                         (unsigned)(ms / 1000), st.bytes));
        }
        DWORD fl = 0;
        const int k = m.Listen(buf, sizeof buf, 100, fl);
        if (k < 0) {
            m.Log(LogKind::Error, T("Lesefehler an der Schnittstelle", "Read error on the port"));
            return Result::PortError;
        }
        now = GetTickCount64();
        if (fl & CE_RXPARITY) ++st.parity;
        if (fl & CE_FRAME) ++st.framing;
        if (fl & (CE_OVERRUN | CE_RXOVER)) ++st.overrun;
        if (fl & CE_BREAK) ++st.breaks;
        if (k > 0 || fl) {
            if (!inBurst) {
                inBurst = true;
                ++st.bursts;
                burstStart = now;
                burstBytes = 0;
                burstFlags = 0;
                sample.clear();
            }
            burstBytes += k;
            burstFlags |= fl;
            st.bytes += k;
            for (int i = 0; i < k; ++i) {
                if (!buf[i]) ++st.zeros;
                if (sample.size() < 16) sample.push_back(buf[i]);
            }
            lastByte = now;
        } else if (inBurst && now - lastByte >= 60) {
            close();
        }
    }
    if (inBurst) close();
    st.ms = ms;
    if (unlogged) m.Log(LogKind::Warn, Fmt(T("… und %d weitere Störungen", "… and %d more interference bursts"), unlogged));
    return Result::Ok;
}

LineVerdict Judge(const LineStats& st)
{
    if (st.bytes == 0 && !st.parity && !st.framing && !st.overrun && !st.breaks) return LineVerdict::Quiet;
    // Dauerpegel 0: der Empfaenger sieht fast nur Nullbytes oder ein "Break"
    if (st.breaks >= 3 || (st.bytes >= 16 && st.zeros * 10 >= st.bytes * 7)) return LineVerdict::Short;
    return LineVerdict::Noise;
}

Finding LineFinding(const LineStats& st, bool de)
{
    Finding f;
    const unsigned sec = (unsigned)((st.ms + 500) / 1000);
    f.check = Fmt(T("Leitung (%u s gelauscht)", "Line (listened for %u s)"), sec);
    switch (Judge(st)) {
    case LineVerdict::Quiet:
        f.level = Level::Ok;
        f.result = T("ruhig – keine Störzeichen", "quiet – no interference");
        f.detail = Fmt(T("In %u s kam kein einziges Zeichen, obwohl niemand gefragt hat. So soll es sein.\n\nDas zeigt nur, dass keine Störungen ankommen. "
                         "Ob die Busspannung bei den Zählern reicht, zeigt erst eine Antwort.",
                         "In %u s not a single character arrived although nobody asked. That is how it should be.\n\nThis only shows that no interference "
                         "arrives. Whether the bus voltage at the meters is sufficient only an answer can show."),
                       sec);
        break;
    case LineVerdict::Short:
        f.level = Level::Error;
        f.result = T("Dauerpegel 0 – Kurzschluss oder Überlast", "permanent 0 level – short circuit or overload");
        f.detail = T("Die Empfangsleitung des Pegelwandlers steht dauernd auf 0. Das passiert, wenn auf dem Bus zu viel Strom fließt:\n"
                     "• Kurzschluss zwischen den beiden Adern\n"
                     "• Zu viele Zähler für den Pegelwandler (der Micro-Master versorgt nur wenige Zähler)\n"
                     "• Ein defekter Zähler zieht zu viel Strom\n\n"
                     "Abhilfe: Bus abklemmen und die Zähler einzeln oder in kleinen Gruppen wieder anschließen; die Leitung auf Kurzschluss messen. "
                     "Solange das besteht, ist keine Abfrage möglich.",
                     "The receive line of the level converter is permanently at 0. This happens when too much current flows on the bus:\n"
                     "• Short circuit between the two wires\n"
                     "• Too many meters for the level converter (the Micro-Master powers only a few meters)\n"
                     "• A faulty meter draws too much current\n\n"
                     "Remedy: disconnect the bus and reconnect the meters one at a time or in small groups; measure the line for a short circuit. "
                     "As long as this persists, no request is possible.");
        break;
    case LineVerdict::Noise: {
        f.level = Level::Warn;
        f.result = Fmt(T("%d Störzeichen in %d Störungen", "%d interference characters in %d bursts"), st.bytes, st.bursts);
        std::wstring e;
        auto add = [&](int n, const wchar_t* d, const wchar_t* en) {
            if (!n) return;
            if (!e.empty()) e += L", ";
            e += Fmt(L"%d× ", n) + (de ? d : en);
        };
        add(st.parity, L"Paritätsfehler", L"parity error");
        add(st.framing, L"Rahmenfehler", L"framing error");
        add(st.overrun, L"Überlauf", L"overrun");
        add(st.breaks, L"Unterbrechung", L"break");
        if (!e.empty()) f.result += L" (" + e + L")";
        f.detail = T("Ohne dass gefragt wurde, kamen Zeichen an. Mögliche Ursachen:\n"
                     "• Störquellen nahe der Leitung (Pumpen, Frequenzumrichter, Leuchtstofflampen, Starkstromkabel parallel)\n"
                     "• Wackelkontakt, Feuchtigkeit oder Korrosion in Klemmen und Abzweigdosen\n"
                     "• Eine zweite Zentrale (Master) hängt noch am Bus – für den Test abklemmen\n"
                     "• Sehr lange oder ungeschirmte Leitung\n\n"
                     "Die Zeitpunkte stehen im Protokoll. Seltene Störungen findet ein längerer Test (z. B. 1 Stunde); die Zeiten dann mit dem Schalten "
                     "von Geräten im Haus vergleichen.",
                     "Characters arrived although nobody asked. Possible causes:\n"
                     "• Sources of interference near the line (pumps, frequency converters, fluorescent lamps, power cables in parallel)\n"
                     "• Loose contact, moisture or corrosion in terminals and junction boxes\n"
                     "• A second central unit (master) is still connected to the bus – disconnect it for the test\n"
                     "• Very long or unshielded line\n\n"
                     "The times are in the log. A longer test (e.g. 1 hour) finds rare interference; then compare the times with devices switching in the building.");
        break;
    }
    }
    return f;
}

// ================================================================== Verbindungsqualitaet

Result QualityTest(Master& m, const Target& t, int count, Quality& q, const ProgressFn& progress)
{
    q = {};
    q.baud = m.Baud();
    const bool de = m.De();
    m.Log(LogKind::Info, Fmt(T("Verbindungstest: %d Abfragen an Adresse %s mit %d Baud, ohne Wiederholung", "Connection test: %d requests to address %s at %d baud, without retries"),
                             count, t.Text().c_str(), q.baud));
    if (!t.secondary) {
        Result r = m.SndNke(t.primary, 1);
        if (Stop(r)) return r;
    }
    for (int i = 0; i < count; ++i) {
        if (m.Cancelled()) return Result::Cancelled;
        if (progress) progress(i, count, Fmt(T("Verbindung mit %d Baud: Abfrage %d von %d", "Connection at %d baud: request %d of %d"), q.baud, i + 1, count));
        Frame f;
        Result r;
        if (t.secondary) {
            r = m.Select(t.sec, 0);
            if (r == Result::Ok) r = m.ReqUd2(mbus::ADDR_NETWORK, f, 0);
        } else {
            r = m.ReqUd2(t.primary, f, 0);
        }
        if (Stop(r)) return r;
        ++q.tries;
        const mbus::ExchangeInfo& e = m.Last();
        if (r == Result::Ok) {
            ++q.ok;
            if (e.replyMs >= 0) {
                q.replyMin = q.replyN ? std::min(q.replyMin, e.replyMs) : e.replyMs;
                q.replyMax = std::max(q.replyMax, e.replyMs);
                q.replySum += e.replyMs;
                ++q.replyN;
            }
            mbus::Telegram tg;
            if (mbus::DecodeResponse(f, tg, de) && tg.moreFollows) ++q.more;
        } else {
            Fault fl = e.fault != Fault::None ? e.fault : r == Result::NoReply ? Fault::NoReply : Fault::Garbled;
            ++q.fault[(int)fl];
        }
        if (!m.Simulated()) Sleep(30);
    }
    return Result::Ok;
}

Finding QualityFinding(const Target& t, const Quality& q, bool de)
{
    Finding f;
    f.check = Fmt(T("Verbindung zu Adresse %s mit %d Baud", "Connection to address %s at %d baud"), t.Text().c_str(), q.baud);
    if (q.tries == 0) {
        f.result = T("nicht getestet", "not tested");
        return f;
    }
    const int pct = q.ok * 100 / q.tries;
    f.result = Fmt(T("%d von %d Abfragen fehlerfrei (%d %%)", "%d of %d requests without errors (%d %%)"), q.ok, q.tries, pct);
    if (q.replyN)
        f.result += Fmt(T(", Antwortzeit %.0f/%.0f/%.0f ms", ", reply time %.0f/%.0f/%.0f ms"), q.replyMin, q.replySum / q.replyN, q.replyMax);
    const double limit = mbus::ReplyLimitMs(q.baud);
    const bool slow = q.replyN && q.replyMax > limit + 30;
    if (slow) f.result += T(" – langsam", " – slow");

    std::wstring faults;
    for (int i = 1; i < 8; ++i)
        if (q.fault[i]) {
            if (!faults.empty()) faults += L", ";
            faults += Fmt(L"%d× ", q.fault[i]) + mbus::FaultText((Fault)i, de);
        }
    std::wstring d;
    if (!faults.empty()) d += T("Fehler: ", "Errors: ") + faults + L".\n\n";
    if (q.replyN)
        d += Fmt(T("Antwortzeit kürzeste/mittlere/längste: %.0f/%.0f/%.0f ms. Die Norm erlaubt bis %.0f ms bei %d Baud.\n\n",
                   "Reply time shortest/mean/longest: %.0f/%.0f/%.0f ms. The standard allows up to %.0f ms at %d baud.\n\n"),
                 q.replyMin, q.replySum / q.replyN, q.replyMax, limit, q.baud);
    const int noRep = q.fault[(int)Fault::NoReply];
    const int line = q.fault[(int)Fault::Uart] + q.fault[(int)Fault::Checksum] + q.fault[(int)Fault::Garbled] + q.fault[(int)Fault::Incomplete];
    const int extra = q.fault[(int)Fault::Extra];
    if (q.ok == q.tries) {
        f.level = slow ? Level::Warn : Level::Ok;
        if (!slow) d += T("Die Verbindung ist stabil.", "The connection is stable.");
    } else {
        f.level = q.ok == 0 ? Level::Error : Level::Warn;
        if (extra && extra >= noRep && extra >= line) {
            d += T("Mehrere Geräte antworten gleichzeitig: Dieselbe Adresse ist mehrfach vergeben (neue Zähler haben ab Werk oft die Primäradresse 0). "
                   "Abhilfe: Bus nach Sekundäradressen durchsuchen und jedem Zähler eine eigene Primäradresse geben.",
                   "Several devices answer at the same time: the same address is used more than once (new meters often have primary address 0). "
                   "Remedy: scan the bus for secondary addresses and give each meter its own primary address.");
            f.fix = Fix::ScanSecondary;
            f.baud = q.baud;
        } else if (noRep >= line) {
            d += T("Der Zähler antwortet zeitweise gar nicht. Häufige Ursachen:\n"
                   "• Wackelkontakt oder schlechte Klemme\n"
                   "• Busspannung am Zähler zu knapp (lange Leitung, zu viele Zähler am Strang)\n"
                   "• Batteriezähler, die nur begrenzt oft antworten",
                   "The meter sometimes does not answer at all. Common causes:\n"
                   "• Loose contact or bad terminal\n"
                   "• Bus voltage at the meter too low (long line, too many meters on the branch)\n"
                   "• Battery meters that answer only a limited number of times");
        } else {
            d += T("Antworten kommen gestört an. Häufige Ursachen:\n"
                   "• Störungen auf der Leitung (siehe Leitungstest)\n"
                   "• Leitung zu lang oder Leitungskapazität zu hoch – das trifft hohe Baudraten zuerst; 2400 Baud ist robuster als 9600\n"
                   "• Schlechte Verbindungen in Klemmen oder Abzweigen\n\n"
                   "Tipp: Verbindungstest mit „Mit 300, 2400 und 9600 Baud vergleichen“ wiederholen.",
                   "Replies arrive garbled. Common causes:\n"
                   "• Interference on the line (see line test)\n"
                   "• Line too long or line capacitance too high – this hits high baud rates first; 2400 baud is more robust than 9600\n"
                   "• Bad connections in terminals or junctions\n\n"
                   "Tip: repeat the connection test with “Compare 300, 2400 and 9600 baud”.");
        }
    }
    if (slow)
        d += Fmt(T("\n\nDer Zähler antwortet langsamer, als die Norm erlaubt (bis %.0f ms statt höchstens %.0f ms). Manche Zentralen warten nicht so lange: "
                   "dort die Wartezeit auf die Antwort erhöhen. In MBusConfBox hilft oben „Zusatzwartezeit“.",
                   "\n\nThe meter answers more slowly than the standard allows (up to %.0f ms instead of at most %.0f ms). Some central units do not wait that "
                   "long: increase the reply timeout there. In MBusConfBox, “Extra wait” above helps."),
                 q.replyMax, limit);
    if (q.more)
        d += T("\n\nDer Zähler schickt seine Daten in mehreren Telegrammen. Manche Zentralen holen nur das erste.",
               "\n\nThe meter sends its data in several telegrams. Some central units only fetch the first one.");
    while (!d.empty() && d.back() == L'\n') d.pop_back();
    f.detail = d;
    return f;
}

Result QualityCompare(Master& m, const Target& t, int count, const FindingFn& add, const ProgressFn& progress)
{
    static const int kCompare[] = { 300, 2400, 9600 };
    const bool de = m.De();
    const int orig = m.Baud();
    std::vector<Quality> qs;
    Quality q0;
    Result r = QualityTest(m, t, count, q0, progress);
    if (r != Result::Ok) return r;
    qs.push_back(q0);
    add(QualityFinding(t, q0, de));
    if (m.FixedBaud()) {
        // transparentes Gateway: der Zaehler waere nach dem Umstellen nicht mehr erreichbar
        Finding f;
        f.check = T("Vergleich der Baudraten", "Baud rate comparison");
        f.result = T("übersprungen – über ein transparentes Gateway nicht möglich", "skipped – not possible through a transparent gateway");
        f.detail = T("Die Baudrate stellt man im Gateway selbst ein. Für den Vergleich das Gateway mit RFC 2217 anlegen oder einen Pegelwandler am PC verwenden.",
                     "The baud rate is set in the gateway itself. For the comparison add the gateway with RFC 2217 or use a level converter at the PC.");
        add(f);
        return Result::Ok;
    }
    if (q0.ok == 0) {
        Finding f;
        f.check = T("Vergleich der Baudraten", "Baud rate comparison");
        f.result = T("übersprungen – der Zähler antwortet schon mit der eingestellten Baudrate nicht",
                     "skipped – the meter does not even answer at the set baud rate");
        f.detail = T("Zum Umstellen muss der Zähler erst einmal antworten. Zuerst den Assistenten „Zähler wird nicht gefunden“ verwenden.",
                     "To switch it, the meter has to answer first. Use the assistant “Meter is not found” first.");
        add(f);
        return Result::Ok;
    }
    for (int b : kCompare) {
        if (b == orig) continue;
        m.Log(LogKind::Info, Fmt(T("Zähler vorübergehend auf %d Baud umstellen", "Switching the meter to %d baud for a while"), b));
        Quality qb;
        r = m.ChangeBaud(t, b);
        if (r == Result::NoReply || r == Result::Invalid || r == Result::Collision) {
            // Bestaetigung unterwegs verloren? Vielleicht hat der Zaehler trotzdem umgestellt.
            if (!m.SetBaud(b)) return Result::PortError;
            if (Ping(m, t) == Result::Ok) r = Result::Ok;
        }
        if (r == Result::PortError) return r;
        Result rt = Result::Ok;
        if (r == Result::Ok) rt = QualityTest(m, t, count, qb, progress);
        else qb.unsupported = true;
        if (rt == Result::PortError) return rt;
        qb.baud = b;
        Result back = Restore(m, t, orig);
        if (back != Result::Ok) {
            Finding f;
            f.level = Level::Error;
            f.check = Fmt(T("Zurückstellen auf %d Baud", "Switching back to %d baud"), orig);
            f.result = T("Zähler nicht wiedergefunden", "meter not found again");
            f.detail = Fmt(T("Der Zähler sollte wieder auf %d Baud stehen, antwortet aber nicht mehr. Bitte unter „Bus durchsuchen“ mit "
                             "„Baudrate des Zählers an der Adresse oben suchen“ prüfen und ihn unter „Adresse und Kennung“ zurückstellen.",
                             "The meter should be back at %d baud but no longer answers. Please check on “Scan bus” with “Search the baud rate of the meter at the address above” "
                             "and switch it back on “Address and ID”."),
                           orig);
            add(f);
            return back;
        }
        qs.push_back(qb);
        if (!qb.unsupported) add(QualityFinding(t, qb, de));
        if (r == Result::Cancelled || rt == Result::Cancelled) return Result::Cancelled;
    }
    add(CompareFinding(t, qs, orig, de));
    return Result::Ok;
}

// ================================================================== Baudraten am Bus

Result BaudPresence(Master& m, std::vector<BaudSeen>& out, const ProgressFn& progress)
{
    out.clear();
    const bool de = m.De();
    const int orig = m.Baud();
    m.Log(LogKind::Info, T("Baudraten am Bus: Testadresse 254 und Sekundärsuche mit jeder Baudrate",
                           "Baud rates on the bus: test address 254 and secondary search at every baud rate"));
    auto probe = [&m](BaudSeen& s) {
        Result r = m.SndNke(mbus::ADDR_TEST, 0);
        if (r == Result::NoReply) {
            r = m.Select(mbus::SecondaryAddress{}, 0);
            if (r != Result::NoReply && !Stop(r)) m.SndNke(mbus::ADDR_NETWORK, 0);
        }
        if (!Stop(r) && r != Result::NoReply) {
            s.answered = true;
            s.garbled = r != Result::Ok;
        }
        return r;
    };
    int i = 0;
    for (int b : mbus::kBaudSearchOrder) {
        if (m.FixedBaud() && b != orig) continue;                 // transparentes Gateway: nur die eingestellte Baudrate
        if (progress) progress(i++, 8, Fmt(T("Baudraten am Bus: %d Baud", "Baud rates on the bus: %d baud"), b));
        if (m.Cancelled() || !m.SetBaud(b)) {
            m.SetBaud(orig);
            return m.Cancelled() ? Result::Cancelled : Result::PortError;
        }
        m.Log(LogKind::Info, Fmt(T("Baudraten am Bus: %d Baud", "Baud rates on the bus: %d baud"), b));
        BaudSeen s;
        s.baud = b;
        Result r = probe(s);
        // eine einzelne gestoerte Antwort kann auch eine Stoerung sein: noch einmal fragen
        if (!Stop(r) && s.garbled) {
            BaudSeen again;
            r = probe(again);
            if (!again.answered) s = BaudSeen{ b };
        }
        if (Stop(r)) {
            m.SetBaud(orig);
            return r;
        }
        out.push_back(s);
    }
    m.SetBaud(orig);
    return Result::Ok;
}

Finding PresenceFinding(const std::vector<BaudSeen>& seenIn, int askBaud, bool de)
{
    std::vector<BaudSeen> seen = seenIn;
    std::sort(seen.begin(), seen.end(), [](const BaudSeen& a, const BaudSeen& b) { return a.baud < b.baud; });
    Finding f;
    f.check = T("Baudraten am Bus", "Baud rates on the bus");
    std::wstring list;
    int n = 0, other = 0;
    bool atAsk = false, garbled = false;
    for (const BaudSeen& s : seen) {
        if (!s.answered) continue;
        if (!list.empty()) list += L", ";
        list += Fmt(T("%d Baud", "%d baud"), s.baud);
        if (s.garbled) list += T(" (gestört)", " (garbled)");
        garbled |= s.garbled;
        ++n;
        if (s.baud == askBaud) atAsk = true;
        else if (!other) other = s.baud;
    }
    if (!n) {
        f.level = Level::Error;
        f.result = T("Mit keiner Baudrate antwortet ein Gerät", "No device answers at any baud rate");
        f.detail = NobodyText(de);
        return f;
    }
    f.result = T("Geräte antworten mit ", "Devices answer at ") + list;
    if (n == 1 && atAsk) {
        f.level = Level::Ok;
        f.detail = Fmt(T("Alle erreichbaren Geräte laufen mit %d Baud, wie oben eingestellt.", "All reachable devices run at %d baud, as set above."), askBaud);
    } else {
        f.level = Level::Warn;
        std::wstring d;
        if (!atAsk) d += Fmt(T("Mit %d Baud (oben eingestellt) antwortet niemand. ", "Nobody answers at %d baud (set above). "), askBaud);
        if (n > 1) {
            d += T("Am Bus laufen Geräte mit verschiedenen Baudraten. Eine Zentrale fragt meist nur mit einer Baudrate und findet die anderen Zähler nicht. "
                   "Abhilfe: alle Zähler auf dieselbe Baudrate stellen (Seite „Adresse und Kennung“ oder Assistent).",
                   "Devices with different baud rates are on the bus. A central unit usually asks at one baud rate only and does not find the other meters. "
                   "Remedy: set all meters to the same baud rate (page “Address and ID” or the assistant).");
            f.fix = Fix::ScanPrimary;
        } else {
            d += Fmt(T("Die Geräte laufen mit %d Baud – Zentrale und MBusConfBox müssen mit dieser Baudrate fragen.",
                       "The devices run at %d baud – the central unit and MBusConfBox have to ask at this baud rate."),
                     other);
            f.fix = Fix::UseBaud;
        }
        f.baud = other;
        f.detail = d;
    }
    if (garbled)
        f.detail += T("\n\n„gestört“: Es kam eine Antwort, aber verstümmelt. Bei der Testadresse ist das normal, wenn mehrere Geräte gleichzeitig antworten.",
                      "\n\n“garbled”: a reply came, but mangled. With the test address that is normal when several devices answer at the same time.");
    return f;
}

// ================================================================== Assistent

namespace {

// Der Zaehler antwortet so, wie die Zentrale fragt: Einzelheiten pruefen
Result AssistFound(Master& m, const Target& t, int baud, const Frame& f, const mbus::ExchangeInfo& info, const FindingFn& add, const ProgressFn& progress)
{
    const bool de = m.De();
    mbus::Telegram tg;
    mbus::DecodeResponse(f, tg, de);
    Finding ok;
    ok.level = Level::Ok;
    ok.check = Fmt(T("Abfrage wie die Zentrale: Adresse %s mit %d Baud", "Request like the central unit: address %s at %d baud"), t.Text().c_str(), baud);
    ok.result = Fmt(T("Zähler antwortet (%u Byte, Antwortzeit %.0f ms)", "meter answers (%u bytes, reply time %.0f ms)"), (unsigned)f.raw.size(),
                    std::max(0.0, info.replyMs));
    std::wstring d = Header(tg, de);
    if (!t.secondary) d = Fmt(T("Primäradresse %u. ", "Primary address %u. "), f.a) + d;
    if (tg.h.present && !tg.h.fixed) {
        const std::wstring sa = AddressText(SecFromHeader(tg));
        d += Fmt(T("\n\nSekundäradresse für die Zentrale: %s", "\n\nSecondary address for the central unit: %s"), sa.c_str());
        ok.fix = Fix::UseAddress;
        ok.text = sa;
    }
    ok.detail = d;
    add(ok);

    const double limit = mbus::ReplyLimitMs(baud);
    bool trouble = false;
    if (info.replyMs > limit + 30) {
        Finding s;
        s.level = Level::Warn;
        s.check = T("Antwortzeit", "Reply time");
        s.result = Fmt(T("%.0f ms – langsamer als erlaubt (bis %.0f ms)", "%.0f ms – slower than allowed (up to %.0f ms)"), info.replyMs, limit);
        s.detail = T("Manche Zentralen warten nicht so lange und melden den Zähler als „nicht gefunden“. Abhilfe: in der Zentrale die Wartezeit "
                     "auf die Antwort (Timeout) erhöhen oder eine niedrigere Baudrate wählen.",
                     "Some central units do not wait that long and report the meter as “not found”. Remedy: increase the reply timeout in the "
                     "central unit or choose a lower baud rate.");
        add(s);
        trouble = true;
    }
    if (tg.moreFollows) {
        Finding mf;
        mf.level = Level::Info;
        mf.check = T("Telegramme", "Telegrams");
        mf.result = T("Der Zähler schickt weitere Telegramme", "the meter sends more telegrams");
        mf.detail = T("Die Daten kommen in mehreren Telegrammen. Manche Zentralen holen nur das erste – fehlen Werte, kann es daran liegen.",
                      "The data comes in several telegrams. Some central units fetch only the first one – if values are missing, this may be why.");
        add(mf);
    }
    Quality q;
    Result r = QualityTest(m, t, 10, q, progress);
    if (r != Result::Ok) return r;
    Finding qf = QualityFinding(t, q, de);
    add(qf);
    trouble |= q.ok != q.tries;

    Finding end;
    end.check = T("Ergebnis", "Result");
    if (!trouble) {
        end.level = Level::Ok;
        end.result = T("Am Zähler liegt es nicht", "The meter is not the problem");
        end.detail = T("Der Zähler ist so erreichbar, wie die Zentrale fragt, und antwortet zuverlässig. Findet die Zentrale ihn trotzdem nicht, "
                       "liegt die Ursache eher dort oder auf dem Weg dorthin:\n"
                       "• Leitung zwischen Zentrale und Zähler (Unterbrechung, Klemmen, Abzweige) – der Micro-Master hing für den Test ja nahe am Zähler\n"
                       "• Zu viele Zähler oder zu lange Leitung für den Pegelwandler der Zentrale (Busspannung am Zähler messen, wenn die Zentrale angeschlossen ist)\n"
                       "• Einstellungen der Zentrale: Adresse, Baudrate, Primär- oder Sekundäradressierung, Wartezeit\n"
                       "• Die Zentrale erwartet andere Datensätze oder liest nur das erste Telegramm",
                       "The meter can be reached the way the central unit asks, and it answers reliably. If the central unit still does not find it, "
                       "the cause is more likely there or on the way there:\n"
                       "• Line between central unit and meter (break, terminals, junctions) – for the test the Micro-Master was close to the meter\n"
                       "• Too many meters or too long a line for the central unit's level converter (measure the bus voltage at the meter with the central unit connected)\n"
                       "• Settings of the central unit: address, baud rate, primary or secondary addressing, timeout\n"
                       "• The central unit expects other records or reads only the first telegram");
    } else {
        end.level = Level::Warn;
        end.result = T("Zähler erreichbar, aber nicht zuverlässig", "Meter reachable, but not reliable");
        end.detail = T("Der Zähler antwortet grundsätzlich, aber nicht immer fehlerfrei oder zu langsam. Eine Zentrale mit wenig Wiederholungen oder "
                       "kurzer Wartezeit verliert ihn dann. Die Einzelheiten stehen in den Zeilen darüber; ein längerer Leitungstest und der "
                       "Baudraten-Vergleich helfen weiter.",
                       "The meter does answer, but not always without errors or too slowly. A central unit with few retries or a short timeout then "
                       "loses it. The details are in the rows above; a longer line test and the baud rate comparison help further.");
    }
    add(end);
    return Result::Ok;
}

// Antworten kommen nur gestoert: doppelte Adresse oder Leitungsproblem?
Result AssistGarbled(Master& m, const Target& t, const FindingFn& add, const ProgressFn& progress)
{
    const bool de = m.De();
    int ackOk = 0;
    for (int i = 0; i < 3; ++i) {
        Result r = Ping(m, t, 0);
        if (Stop(r)) return r;
        if (r == Result::Ok) ++ackOk;
    }
    Quality q;
    Result r = QualityTest(m, t, 10, q, progress);
    if (r != Result::Ok) return r;
    add(QualityFinding(t, q, de));
    Finding end;
    end.check = T("Ergebnis", "Result");
    if (q.ok == 0 && ackOk >= 2) {
        end.level = Level::Error;
        if (t.secondary) {
            end.result = T("Mehrere Geräte passen auf diese Sekundäradresse", "Several devices match this secondary address");
            end.detail = T("Die Auswahl wird sauber bestätigt, die Daten kommen aber immer verstümmelt: Mehrere Zähler fühlen sich angesprochen. "
                           "Abhilfe: die vollständige Kennnummer mit Hersteller, Version und Medium verwenden; doppelte Kennnummern unter "
                           "„Adresse und Kennung“ ändern.",
                           "The selection is acknowledged cleanly, but the data always arrives mangled: several meters feel addressed. Remedy: use the "
                           "complete ID with manufacturer, version and medium; change duplicate IDs on “Address and ID”.");
        } else {
            end.result = Fmt(T("Mehrere Geräte antworten auf Adresse %u", "Several devices answer at address %u"), t.primary);
            end.detail = T("Die Bestätigung (E5) kommt sauber an, die Daten aber immer verstümmelt: Zwei oder mehr Zähler haben dieselbe Primäradresse. ",
                           "The acknowledge (E5) arrives cleanly, but the data is always mangled: two or more meters have the same primary address. ");
            if (t.primary == 0)
                end.detail += T("Neue Zähler haben ab Werk meist die Adresse 0. ", "New meters usually have address 0 from the factory. ");
            end.detail += T("Abhilfe: Bus nach Sekundäradressen durchsuchen (findet jeden Zähler einzeln über seine Kennnummer) und jedem Zähler unter "
                            "„Adresse und Kennung“ eine eigene Primäradresse geben.",
                            "Remedy: scan the bus for secondary addresses (finds every meter individually by its ID) and give each meter its own "
                            "primary address on “Address and ID”.");
        }
        end.fix = Fix::ScanSecondary;
        end.baud = m.Baud();
    } else if (q.ok == 0) {
        end.level = Level::Error;
        end.result = T("Antworten kommen nur gestört an", "Replies arrive only garbled");
        end.detail = T("Entweder antworten mehrere Geräte auf dieselbe Adresse, oder die Leitung ist stark gestört. Zum Unterscheiden: nur diesen einen "
                       "Zähler anschließen und den Test wiederholen; sonst den Leitungstest länger laufen lassen.",
                       "Either several devices answer at the same address, or the line is heavily disturbed. To tell them apart: connect only this one "
                       "meter and repeat the test; otherwise run the line test for longer.");
        end.fix = Fix::ScanSecondary;
        end.baud = m.Baud();
    } else {
        end.level = Level::Warn;
        end.result = T("Zähler erreichbar, aber nicht zuverlässig", "Meter reachable, but not reliable");
        end.detail = T("Ein Teil der Antworten kommt sauber an. Eine Zentrale mit wenig Wiederholungen verliert den Zähler dann zeitweise. "
                       "Ein längerer Leitungstest und der Baudraten-Vergleich helfen weiter.",
                       "Some of the replies arrive cleanly. A central unit with few retries then loses the meter at times. A longer line test and "
                       "the baud rate comparison help further.");
    }
    add(end);
    return Result::Ok;
}

// Niemand antwortet unter der Primaeradresse
Result AssistNoReplyPrimary(Master& m, const Target& t, int baud, const FindingFn& add, const ProgressFn& progress)
{
    const bool de = m.De();
    const uint8_t a = t.primary;
    // a) andere Baudraten fuer diese Adresse
    int found = 0;
    Result rb = mbus::FindBaud(m, t, found, progress, baud);
    if (Stop(rb)) return rb;
    if (rb == Result::Ok) {
        Finding x;
        x.level = Level::Error;
        x.check = T("Baudrate", "Baud rate");
        x.result = Fmt(T("Zähler an Adresse %u antwortet mit %d Baud, die Zentrale fragt mit %d Baud", "meter at address %u answers at %d baud, the central unit asks at %d baud"),
                       a, found, baud);
        x.detail = Fmt(T("Der Zähler versteht nur Telegramme mit %d Baud. Abhilfe: den Zähler auf %d Baud umstellen oder in der Zentrale %d Baud einstellen.",
                         "The meter understands only telegrams at %d baud. Remedy: switch the meter to %d baud or set %d baud in the central unit."),
                       found, baud, found);
        x.fix = Fix::MeterBaud;
        x.target = t;
        x.from = found;
        x.baud = baud;
        add(x);
        m.SetBaud(baud);
        return Result::Ok;
    }
    if (a != mbus::ADDR_TEST) {
        // b) Testadresse 254 mit der Baudrate der Zentrale: ein einzelnes Geraet verraet seine Primaeradresse
        Result r = m.SndNke(mbus::ADDR_TEST, 1);
        if (Stop(r)) return r;
        if (r != Result::NoReply) {
            Frame f;
            Result rq = m.ReqUd2(mbus::ADDR_TEST, f, 1);
            if (Stop(rq)) return rq;
            Finding x;
            x.check = Fmt(T("Testadresse 254 mit %d Baud", "Test address 254 at %d baud"), baud);
            if (rq == Result::Ok) {
                mbus::Telegram tg;
                mbus::DecodeResponse(f, tg, de);
                x.level = Level::Error;
                x.result = Fmt(T("Am Bus hängt ein Zähler mit Primäradresse %u, nicht %u", "a meter with primary address %u is connected, not %u"), f.a, a);
                x.detail = Fmt(T("Auf die Testadresse antwortet genau ein Gerät: %s. Es hat die Primäradresse %u.\n\n"
                                 "Abhilfe: entweder in der Zentrale die Adresse %u eintragen oder dem Zähler die Adresse %u geben.\n\n"
                                 "Die Testadresse 254 ist nur aussagekräftig, wenn genau ein Gerät angeschlossen ist.",
                                 "Exactly one device answers at the test address: %s. It has primary address %u.\n\n"
                                 "Remedy: either enter address %u in the central unit or give the meter address %u.\n\n"
                                 "The test address 254 only tells something when exactly one device is connected."),
                               Header(tg, de).c_str(), f.a, f.a, a);
                x.fix = Fix::PrimaryAddr;
                x.from = f.a;
                x.value = a;
                x.baud = baud;
            } else {
                x.level = Level::Warn;
                x.result = Fmt(T("Mehrere Geräte antworten – keines unter Adresse %u", "several devices answer – none at address %u"), a);
                x.detail = Fmt(T("Mit %d Baud sind Geräte am Bus, aber keines hat die Primäradresse %u. Abhilfe: den Bus nach Primäradressen durchsuchen "
                                 "(dauert bei %d Baud einige Minuten) oder nach Sekundäradressen (findet auch doppelt vergebene Adressen).",
                                 "There are devices at %d baud on the bus, but none has primary address %u. Remedy: scan the bus for primary addresses "
                                 "(takes a few minutes at %d baud) or for secondary addresses (also finds addresses used twice)."),
                               baud, a, baud);
                x.fix = Fix::ScanPrimary;
                x.baud = baud;
            }
            add(x);
            return Result::Ok;
        }
    }
    // c) antwortet ueberhaupt jemand?
    std::vector<BaudSeen> seen;
    Result rp = BaudPresence(m, seen, progress);
    if (Stop(rp)) return rp;
    std::vector<int> bauds;
    for (const BaudSeen& s : seen)
        if (s.answered) bauds.push_back(s.baud);
    if (bauds.empty()) {
        add(Nobody(de));
        return Result::Ok;
    }
    Finding x;
    x.level = Level::Error;
    x.check = T("Ergebnis", "Result");
    x.result = Fmt(T("Unter Adresse %u antwortet niemand, am Bus sind aber Geräte (%s)", "nobody answers at address %u, but there are devices on the bus (%s)"),
                   a, BaudList(bauds, de).c_str());
    x.detail = Fmt(T("Mit keiner Baudrate antwortet ein Gerät unter der Primäradresse %u. Am Bus hängen aber Geräte. Vermutlich hat der Zähler eine andere "
                     "Primäradresse. Abhilfe: den Bus durchsuchen und die Adresse in der Zentrale oder im Zähler anpassen.",
                     "No device answers at primary address %u at any baud rate. But there are devices on the bus. The meter probably has a different "
                     "primary address. Remedy: scan the bus and adjust the address in the central unit or in the meter."),
                   a);
    x.fix = Fix::ScanPrimary;
    x.baud = bauds[0];
    add(x);
    return Result::Ok;
}

// Niemand antwortet auf die Sekundaeradresse
Result AssistNoReplySecondary(Master& m, const Target& t, int baud, const FindingFn& add, const ProgressFn& progress)
{
    const bool de = m.De();
    Target idOnly = t;
    idOnly.sec.man = 0xFFFF;
    idOnly.sec.version = 0xFF;
    idOnly.sec.medium = 0xFF;
    const bool partial = t.sec.man != 0xFFFF || t.sec.version != 0xFF || t.sec.medium != 0xFF;
    if (partial) {
        // a) nur die Kennnummer: stimmen Hersteller, Version oder Medium nicht?
        Result r = m.Select(idOnly.sec, 1);
        if (Stop(r)) return r;
        if (r != Result::NoReply) {
            Frame f;
            Result rq = r == Result::Ok ? m.ReqUd2(mbus::ADDR_NETWORK, f, 1) : r;
            if (Stop(rq)) return rq;
            Finding x;
            x.level = Level::Error;
            x.check = Fmt(T("Nur die Kennnummer mit %d Baud", "ID only at %d baud"), baud);
            mbus::Telegram tg;
            if (rq == Result::Ok && mbus::DecodeResponse(f, tg, de) && tg.h.present && !tg.h.fixed) {
                const std::wstring right = AddressText(SecFromHeader(tg));
                x.result = Fmt(T("Hersteller, Version oder Medium weichen ab: Zähler meldet %s", "manufacturer, version or medium differ: the meter reports %s"),
                               right.c_str());
                x.detail = Fmt(T("Die Kennnummer stimmt, aber die Zentrale sucht „%s“. Bei der Sekundäradressierung müssen Hersteller, Version und Medium "
                                 "genau stimmen (oder in der Zentrale als Platzhalter stehen).\n\nRichtige Sekundäradresse: %s",
                                 "The ID is right, but the central unit looks for “%s”. With secondary addressing, manufacturer, version and medium have to "
                                 "match exactly (or be wildcards in the central unit).\n\nCorrect secondary address: %s"),
                               AddressText(t.sec).c_str(), right.c_str());
                x.fix = Fix::UseAddress;
                x.text = right;
            } else {
                x.result = T("Mehrere Geräte mit dieser Kennnummer", "several devices with this ID");
                x.detail = T("Auf die Kennnummer allein antworten mehrere Geräte gleichzeitig. Kennnummern lassen sich unter „Adresse und Kennung“ ändern.",
                             "Several devices answer to the ID alone at the same time. IDs can be changed on “Address and ID”.");
                x.fix = Fix::ScanSecondary;
                x.baud = baud;
            }
            add(x);
            return Result::Ok;
        }
    }
    // b) andere Baudraten (nur die Kennnummer)
    int found = 0;
    Result rb = mbus::FindBaud(m, idOnly, found, progress, baud);
    if (Stop(rb)) return rb;
    if (rb == Result::Ok) {
        Finding x;
        x.level = Level::Error;
        x.check = T("Baudrate", "Baud rate");
        x.result = Fmt(T("Zähler mit Kennnummer %s antwortet mit %d Baud, die Zentrale fragt mit %d Baud", "meter with ID %s answers at %d baud, the central unit asks at %d baud"),
                       mbus::BcdId(t.sec.id).c_str(), found, baud);
        x.detail = Fmt(T("Der Zähler versteht nur Telegramme mit %d Baud. Abhilfe: den Zähler auf %d Baud umstellen oder in der Zentrale %d Baud einstellen.",
                         "The meter understands only telegrams at %d baud. Remedy: switch the meter to %d baud or set %d baud in the central unit."),
                       found, baud, found);
        x.fix = Fix::MeterBaud;
        x.target = idOnly;
        x.from = found;
        x.baud = baud;
        add(x);
        m.SetBaud(baud);
        return Result::Ok;
    }
    // c) antwortet ueberhaupt jemand?
    std::vector<BaudSeen> seen;
    Result rp = BaudPresence(m, seen, progress);
    if (Stop(rp)) return rp;
    std::vector<int> bauds;
    for (const BaudSeen& s : seen)
        if (s.answered) bauds.push_back(s.baud);
    if (bauds.empty()) {
        add(Nobody(de));
        return Result::Ok;
    }
    Finding x;
    x.level = Level::Error;
    x.check = T("Ergebnis", "Result");
    x.result = Fmt(T("Kein Gerät mit Kennnummer %s, am Bus sind aber Geräte (%s)", "no device with ID %s, but there are devices on the bus (%s)"),
                   mbus::BcdId(t.sec.id).c_str(), BaudList(bauds, de).c_str());
    x.detail = T("Vielleicht stimmt die Kennnummer nicht: Die Sekundäradresse ist nicht immer die aufgedruckte Seriennummer, und manche Zähler wurden "
                 "umprogrammiert. Abhilfe: den Bus nach Sekundäradressen durchsuchen und die gefundene Adresse in der Zentrale eintragen.",
                 "Perhaps the ID is wrong: the secondary address is not always the printed serial number, and some meters have been reprogrammed. "
                 "Remedy: scan the bus for secondary addresses and enter the address found in the central unit.");
    x.fix = Fix::ScanSecondary;
    x.baud = bauds[0];
    add(x);
    return Result::Ok;
}

} // namespace

Result Assistant(Master& m, const Target& t, int baud, const FindingFn& add, const ProgressFn& progress)
{
    const bool de = m.De();
    m.Log(LogKind::Info, Fmt(T("Assistent: Adresse %s mit %d Baud prüfen", "Assistant: checking address %s at %d baud"), t.Text().c_str(), baud));
    // 1. Leitung
    if (progress) progress(0, 1, T("Leitung prüfen", "Checking the line"));
    LineStats ls;
    Result r = LineTest(m, 2000, ls, nullptr);
    if (r != Result::Ok) return r;
    add(LineFinding(ls, de));
    if (Judge(ls) == LineVerdict::Short) {
        Finding x;
        x.level = Level::Error;
        x.check = T("Ergebnis", "Result");
        x.result = T("Erst den Kurzschluss oder die Überlast beheben", "Fix the short circuit or overload first");
        x.detail = T("Solange die Leitung dauernd auf 0 steht, kann kein Zähler antworten. Weitere Prüfungen sind erst danach sinnvoll.",
                     "As long as the line is permanently at 0, no meter can answer. Further checks only make sense afterwards.");
        add(x);
        return Result::Ok;
    }
    // 2. genau so fragen wie die Zentrale
    if (progress) progress(0, 1, Fmt(T("Adresse %s mit %d Baud abfragen", "Requesting address %s at %d baud"), t.Text().c_str(), baud));
    if (!m.SetBaud(baud)) return Result::PortError;
    Frame f;
    Result rr;
    if (t.secondary) {
        rr = m.Select(t.sec, 1);
        if (rr == Result::Ok) rr = m.ReqUd2(mbus::ADDR_NETWORK, f, 1);
    } else {
        Result rn = m.SndNke(t.primary, 1);
        if (Stop(rn)) return rn;
        rr = m.ReqUd2(t.primary, f, 1);
    }
    if (Stop(rr)) return rr;
    const mbus::ExchangeInfo info = m.Last();
    if (rr == Result::Ok) return AssistFound(m, t, baud, f, info, add, progress);
    Finding first;
    first.level = rr == Result::NoReply ? Level::Error : Level::Warn;
    first.check = Fmt(T("Abfrage wie die Zentrale: Adresse %s mit %d Baud", "Request like the central unit: address %s at %d baud"), t.Text().c_str(), baud);
    first.result = rr == Result::NoReply ? std::wstring(T("keine Antwort", "no reply"))
                                         : std::wstring(T("Antwort gestört: ", "reply garbled: ")) + mbus::FaultText(info.fault, de);
    first.detail = rr == Result::NoReply ? std::wstring(T("Genau so fragt die Zentrale – und bekommt keine Antwort. Die folgenden Prüfungen suchen den Grund.",
                                                          "This is exactly how the central unit asks – and it gets no reply. The following checks look for the reason."))
                                         : std::wstring(T("Es kommt eine Antwort, aber verstümmelt. Die folgenden Prüfungen suchen den Grund.",
                                                          "A reply comes, but mangled. The following checks look for the reason."));
    add(first);
    if (rr != Result::NoReply) return AssistGarbled(m, t, add, progress);
    return t.secondary ? AssistNoReplySecondary(m, t, baud, add, progress) : AssistNoReplyPrimary(m, t, baud, add, progress);
}

std::wstring MeasureHints(bool de)
{
    return T("Was keine Software messen kann – mit einem Messgerät prüfen:\n"
             "• Busspannung an den Klemmen des entferntesten Zählers, während die Zentrale angeschlossen ist: deutlich über der Mindestspannung "
             "aus dem Datenblatt des Zählers\n"
             "• Ruhestrom des Strangs: Jeder Zähler belastet den Bus meist mit einer Standardlast (1,5 mA). Die Summe mit der Belastbarkeit des "
             "Pegelwandlers vergleichen (Datenblatt der Zentrale oder des Micro-Master)\n"
             "• Leitung: Länge und Querschnitt. Je länger die Leitung und je mehr Zähler, desto niedriger sollte die Baudrate sein\n"
             "• Kurzschluss: Bus abklemmen und zwischen den Adern messen\n"
             "• Polung: beim M-Bus egal – vertauschte Adern sind kein Fehler\n"
             "• Eine zweite Zentrale (Master) darf beim Test mit dem Micro-Master nicht angeschlossen sein",
             "What no software can measure – check with a meter:\n"
             "• Bus voltage at the terminals of the farthest meter while the central unit is connected: well above the minimum voltage in the "
             "meter's data sheet\n"
             "• Quiescent current of the branch: each meter usually loads the bus with one unit load (1.5 mA). Compare the total with the capacity of "
             "the level converter (data sheet of the central unit or the Micro-Master)\n"
             "• Line: length and cross-section. The longer the line and the more meters, the lower the baud rate should be\n"
             "• Short circuit: disconnect the bus and measure between the wires\n"
             "• Polarity: does not matter on the M-Bus – swapped wires are not a fault\n"
             "• A second central unit (master) must not be connected while testing with the Micro-Master");
}

} // namespace diag
