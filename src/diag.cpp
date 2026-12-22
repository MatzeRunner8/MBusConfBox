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
    wchar_t b[4096];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

bool Stop(Result r) { return r == Result::Cancelled || r == Result::PortError; }

// Kommt eine Bestaetigung (E5)? (primaer: SND_NKE, sekundaer: Auswahl)
Result Ping(Master& m, const Target& t, int retries)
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

// Anzahl mit Einzahl oder Mehrzahl: "1 Störung", "3 Störungen"
std::wstring Num(int n, const wchar_t* one, const wchar_t* many)
{
    return Fmt(L"%d ", n) + (n == 1 ? one : many);
}

// Dauer lesbar: "350 ms", "2,5 s", "45 s", "12 min 30 s", "8 Std."
std::wstring Secs(DWORD ms, bool de)
{
    if (ms < 1000) return Fmt(L"%u ms", ms);
    const unsigned tenths = (ms + 50) / 100;
    if (tenths < 100 && tenths % 10) return Fmt(de ? L"%u,%u s" : L"%u.%u s", tenths / 10, tenths % 10);
    const unsigned s = (ms + 500) / 1000;
    if (s < 120) return Fmt(L"%u s", s);
    if (s < 7200) return s % 60 ? Fmt(L"%u min %u s", s / 60, s % 60) : Fmt(L"%u min", s / 60);
    const unsigned mi = (s + 30) / 60;
    return mi % 60 ? Fmt(T("%u Std. %u min", "%u h %u min"), mi / 60, mi % 60) : Fmt(T("%u Std.", "%u h"), mi / 60);
}

// Naechste Schritte, wenn der Zaehler nur manchmal antwortet (fuer alle Baudraten gleich)
std::wstring NarrowFlaky(bool de)
{
    return T("Eingrenzen:\n"
             "1. „Leitung prüfen“ laufen lassen. Kommen dabei Zeichen ohne Anfrage, zuerst diese klären.\n"
             "2. Ist die Leitung ruhig, den Test mit dem Pegelwandler direkt am Zähler wiederholen (kurze Leitung, andere Zähler abgeklemmt). "
             "Läuft er dort fehlerfrei, liegt es an Leitung, Klemmen oder Versorgung dazwischen. Bleibt es, liegt es am Zähler oder am Pegelwandler – "
             "ein zweiter Zähler am selben Pegelwandler trennt beides (bei Batteriezählern im Datenblatt nachsehen, wie oft sie antworten).",
             "Narrowing down:\n"
             "1. Run “Check line”. If characters arrive without a request, clear those up first.\n"
             "2. If the line is quiet, repeat the test with the level converter directly at the meter (short line, other meters disconnected). "
             "If it runs without errors there, the cause is the line, terminals or supply in between. If it stays, the cause is the meter or the level "
             "converter – a second meter on the same level converter tells them apart (for battery meters, check in the data sheet how often they answer).");
}

// Naechste Schritte bei verstuemmelten Antworten
std::wstring NarrowGarbled(bool de)
{
    return T("Eingrenzen:\n"
             "1. „Leitung prüfen“ laufen lassen. Kommen dabei Zeichen ohne Anfrage, ist die Leitung gestört – zuerst das eingrenzen.\n"
             "2. Ist die Leitung ruhig: „Verbindung testen“ mit „Mit 300, 2400 und 9600 Baud vergleichen“. Ist eine niedrigere Baudrate deutlich besser, "
             "verträgt die Übertragung die hohe Baudrate nicht.\n"
             "3. Sonst den Test mit dem Pegelwandler direkt am Zähler wiederholen: Läuft er dort fehlerfrei, liegt es an Leitung oder Klemmen dazwischen.",
             "Narrowing down:\n"
             "1. Run “Check line”. If characters arrive without a request, the line is disturbed – narrow that down first.\n"
             "2. If the line is quiet: “Test connection” with “Compare 300, 2400 and 9600 baud”. If a lower baud rate is much better, the transmission "
             "does not cope with the high baud rate.\n"
             "3. Otherwise repeat the test with the level converter directly at the meter: if it runs without errors there, the cause is the line or "
             "terminals in between.");
}

// Fehlerfreie Telegramme, die nicht zur Anfrage passen: was feststeht und wie es weitergeht
std::wstring UnexpectedText(const Target& t, const std::wstring& why, bool de)
{
    std::wstring s = Fmt(T("Als erste kam diese: %s.\n\n"
                           "Daraus folgt: Diese Telegramme gehören nicht zu den Abfragen. MBusConfBox verwirft sie, damit keine Werte eines anderen "
                           "Zählers unter dieser Adresse erscheinen.\n\n"
                           "Eingrenzen:\n"
                           "1. „Leitung prüfen“ laufen lassen. Kommen dabei vollständige Telegramme ohne Anfrage, fragt ein anderer Master den Bus ab – ihn für "
                           "die Fehlersuche abklemmen und den Test wiederholen.\n",
                           "The first one was: %s.\n\n"
                           "This means: these telegrams do not belong to the requests. MBusConfBox discards them so that no values of another meter appear "
                           "under this address.\n\n"
                           "Narrowing down:\n"
                           "1. Run “Check line”. If complete telegrams arrive without a request, another master is polling the bus – disconnect it for "
                           "troubleshooting and repeat the test.\n"),
                         why.c_str());
    s += t.secondary ? T("2. Ist die Leitung ruhig, den Bus nach Sekundäradressen durchsuchen: Die Liste zeigt, welche Kennungen die Zähler tatsächlich melden. "
                         "Den Zähler danach mit dieser Kennung ansprechen.\n",
                         "2. If the line is quiet, scan the bus for secondary addresses: the list shows which identifications the meters really report. Then "
                         "address the meter by this identification.\n")
                     : T("2. Ist die Leitung ruhig, den Bus nach Sekundäradressen durchsuchen: Die Liste zeigt zu jedem Zähler Kennung und Primäradresse. Den "
                         "gesuchten Zähler danach über seine Sekundäradresse ansprechen.\n",
                         "2. If the line is quiet, scan the bus for secondary addresses: the list shows the identification and primary address of every meter. Then "
                         "address the meter you are looking for by its secondary address.\n");
    s += T("3. Kommen die unpassenden Antworten nur zeitweise, oben die „Zusatzwartezeit“ erhöhen und wiederholen: Verschwinden sie, waren es verspätete Antworten "
           "auf frühere Abfragen.",
           "3. If the replies that do not fit arrive only at times, increase “Extra wait” above and repeat: if they disappear, they were late replies to "
           "earlier requests.");
    return s;
}

// Naechste Schritte bei Pegel 0: Der Versuch ohne Bus trennt Bus und Pegelwandler.
// lineTest: im Leitungstest (sonst wird der eben gelaufene Test wiederholt)
std::wstring NarrowLow(bool de, bool lineTest)
{
    const wchar_t* again = lineTest ? T("den Leitungstest wiederholen", "repeat the line test") : T("den Test wiederholen", "repeat the test");
    return Fmt(T("Woher der Pegel 0 kommt, kann die Software nicht unterscheiden: vom Bus – beim M-Bus bedeutet Pegel 0, dass mehr Strom fließt als im "
                 "Ruhezustand – oder aus dem Pegelwandler bzw. seinem Anschluss am PC.\n\n"
                 "Eingrenzen:\n"
                 "1. Den Bus an den Klemmen des Pegelwandlers abklemmen und %s. War ohnehin nichts angeschlossen, gilt gleich Schritt 2.\n"
                 "2. Pegel 0 auch ohne Bus: Er kommt nicht vom Bus – Kurzschluss, Überlast und Zähler scheiden aus. Den Pegelwandler neu starten "
                 "(USB-Stecker ziehen und direkt am PC ohne Hub wieder einstecken, ein Gateway aus- und einschalten) und wiederholen. Bleibt es dabei, "
                 "Pegelwandler und PC gegeneinander tauschen (anderer Pegelwandler an diesem PC oder dieser an einem anderen PC): Was den Pegel 0 "
                 "mitnimmt, ist die Ursache.\n"
                 "3. Ohne Bus kein Pegel 0: Er kommt vom Bus. Stränge oder Zähler einzeln wieder anschließen und jedes Mal %s. "
                 "Den Teil, mit dem der Pegel 0 wiederkommt, mit dem Messgerät prüfen: Strom des Strangs und, mit abgeklemmten Zählern, Widerstand "
                 "zwischen den Adern.",
                 "Where the level 0 comes from, the software cannot tell: from the bus – on the M-Bus, level 0 means that more current flows than at "
                 "rest – or from the level converter or its connection to the PC.\n\n"
                 "Narrowing down:\n"
                 "1. Disconnect the bus at the terminals of the level converter and %s. If nothing was connected anyway, step 2 applies "
                 "right away.\n"
                 "2. Level 0 even without the bus: it does not come from the bus – short circuit, overload and meters are ruled out. Restart the level "
                 "converter (unplug the USB plug and plug it in directly at the PC without a hub, switch a gateway off and on) and repeat. If it stays, "
                 "swap level converter and PC against each other (another level converter at this PC, or this one at another PC): whatever takes the "
                 "level 0 along is the cause.\n"
                 "3. No level 0 without the bus: it comes from the bus. Reconnect the branches or meters one at a time and %s each "
                 "time. Check the part that brings the level 0 back with a meter: current of the branch and, with the meters disconnected, resistance "
                 "between the wires."),
               again, again);
}

// Niemand antwortet auf irgendetwas: was feststeht und welcher Versuch Pegelwandler, Leitung und Zaehler trennt
std::wstring NobodyText(const std::vector<BaudSeen>& seen, bool de)
{
    std::wstring bauds;
    if (seen.size() >= 8) {
        bauds = T("mit keiner der 8 Baudraten von 300 bis 38400 Baud", "at none of the 8 baud rates from 300 to 38400 baud");
    } else {
        std::vector<int> v;
        for (const BaudSeen& s : seen) v.push_back(s.baud);
        bauds = (de ? L"mit " : L"at ") + BaudList(v, de);
    }
    return Fmt(T("Gemessen: Auf keine Abfrage kam eine Antwort – weder unter der Adresse noch unter der Testadresse 254 noch bei der Sekundärsuche, %s.\n\n"
                 "Ob es am Pegelwandler, an der Leitung oder am Zähler liegt, trennt dieser Versuch:\n"
                 "1. Einen Zähler mit kurzer Leitung direkt an die Klemmen des Pegelwandlers anschließen, sonst nichts, und den Assistenten wiederholen.\n"
                 "2. Antwortet er dort: Pegelwandler, PC und Einstellungen sind in Ordnung; die Ursache liegt auf der Leitung oder an den anderen Zählern. "
                 "Den Bus Strang für Strang wieder anschließen und jedes Mal wiederholen.\n"
                 "3. Antwortet er auch dort nicht: die Spannung an seinen Klemmen messen. Liegt keine an, liefert der Pegelwandler keine Busspannung. "
                 "Liegt sie an, einen anderen Zähler anschließen: Antwortet der, liegt es am ersten Zähler – im Datenblatt nachsehen, ob seine "
                 "M-Bus-Schnittstelle erst eingeschaltet werden muss oder nur begrenzt oft antwortet. Antwortet keiner, liegt es am Pegelwandler oder am PC.\n\n"
                 "Wird über einen optischen Kopf ausgelesen statt über den M-Bus, gehört oben „ZVEI-Optokopf“ eingeschaltet.",
                 "Measured: no request got a reply – neither at the address nor at the test address 254 nor to the secondary search, %s.\n\n"
                 "Whether the cause is the level converter, the line or the meter, this test tells apart:\n"
                 "1. Connect one meter with a short line directly to the terminals of the level converter, nothing else, and repeat the assistant.\n"
                 "2. If it answers there: level converter, PC and settings are fine; the cause is the line or the other meters. Reconnect the bus "
                 "branch by branch and repeat each time.\n"
                 "3. If it does not answer there either: measure the voltage at its terminals. If there is none, the level converter supplies no bus "
                 "voltage. If it is there, connect another meter: if that one answers, the cause is the first meter – check in the data sheet whether its "
                 "M-Bus interface has to be switched on first or answers only a limited number of times. If none answers, the cause is the level "
                 "converter or the PC.\n\n"
                 "If reading is done via an optical probe instead of the M-Bus, switch on “ZVEI optical head” above."),
               bauds.c_str());
}

Finding Nobody(const std::vector<BaudSeen>& seen, bool de)
{
    Finding f;
    f.level = Level::Error;
    f.check = T("Ergebnis", "Result");
    f.result = T("Kein Gerät antwortet", "No device answers");
    f.detail = NobodyText(seen, de);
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

// Zaehler zurueck auf orig stellen, nachdem er auf tried umgestellt werden sollte. Umgestellt wird nur, wo er selbst antwortet: Mit einer
// anderen Baudrate kann unter derselben Adresse ein anderer hoeren. Ein Abbruch wird dabei ueberhoert, damit der Zaehler nicht auf einer
// fremden Baudrate stehen bleibt. Ok nur, wenn er mit orig antwortet.
// reopen: Die Schnittstelle hat eben einen Fehler gemeldet – den Anschluss zuerst neu einrichten
Result Restore(Master& m, const Target& x, int orig, int tried, bool reopen)
{
    struct Guard {
        Master& m;
        ~Guard() { m.SetIgnoreCancel(false); }
    } g{ m };
    m.SetIgnoreCancel(true);
    if (reopen) {
        const bool de = m.De();
        m.Log(LogKind::Info, Fmt(T("Schnittstellenfehler während des Vergleichs – richte den Anschluss neu ein und stelle den Zähler auf %d Baud zurück",
                                   "Port error during the comparison – setting up the port again and switching the meter back to %d baud"), orig));
        std::wstring err;
        if (!m.Open(err)) {
            m.Log(LogKind::Error, err);
            return Result::PortError;
        }
    }
    if (m.Baud() != orig && m.SwitchBaud(x, orig) == Result::Ok) return Result::Ok;
    // Vor dem Umstellen antwortete mit tried kein anderer unter dieser Adresse (BaudFree): Meldet sich dort jemand, ist er es
    Result r = Result::NoReply;
    for (int round = 0; round < 2; ++round)
        for (int b : { orig, tried }) {
            if (!m.SetBaud(b)) return Result::PortError;
            r = m.Answers(x);
            if (r == Result::PortError) return r;
            if (r == Result::Ok && (b == orig || m.SwitchBaud(x, orig) == Result::Ok)) return Result::Ok;
        }
    // Mit allen anderen Baudraten nur, wenn ihn die Kennung ausweist
    for (int b : mbus::kBaudSearchOrder) {
        if (b == orig || b == tried) continue;
        if (!m.SetBaud(b)) {
            if (!m.PortAlive()) return Result::PortError;
            continue;
        }
        Frame f;
        mbus::SecondaryAddress have;
        r = x.secondary ? m.Select(x.sec, 1) : Result::Ok;
        if (r == Result::Ok) r = m.ReqUd2Single(m.Addr(x), f, 1);
        if (r == Result::PortError) return r;
        if (r == Result::Ok && !m.Trouble() && mbus::AddressFromResponse(f, have) && AddressText(have) == AddressText(x.sec) &&
            m.SwitchBaud(x, orig) == Result::Ok)
            return Result::Ok;
    }
    if (!m.SetBaud(orig)) return Result::PortError;
    return Result::NoReply;
}

// Zurueckstellen nicht bestaetigt: welche Baudraten in Frage kommen und wie man den Zaehler wiederfindet
Finding NotRestored(const Target& t, int orig, int tried, Result back, bool de)
{
    Finding f;
    f.level = Level::Error;
    f.check = Fmt(T("Zurückstellen auf %d Baud", "Switching back to %d baud"), orig);
    f.result = Fmt(T("nicht bestätigt – der Zähler steht auf %d oder %d Baud", "not confirmed – the meter is at %d or %d baud"), orig, tried);
    f.detail = Fmt(T("Gemessen: Der Vergleich hat den Zähler an Adresse %s zuletzt auf %d Baud umgestellt. Danach sollte er wieder auf %d Baud stehen; eine "
                     "fehlerfreie Antwort mit %d Baud kam aber nicht (%s).\n\n"
                     "Daraus folgt: Mit welcher Baudrate er jetzt antwortet, ist nicht bestätigt. In Frage kommen %d und %d Baud.\n\n"
                     "Nächste Schritte:\n"
                     "1. %s\n"
                     "2. Unter „Bus durchsuchen“ die „Baudrate des Zählers an der Adresse oben suchen“.\n"
                     "3. Antwortet er mit einer anderen als %d Baud, ihn unter „Adresse und Kennung“ zurückstellen. Bis dahin findet ihn eine Zentrale, die mit "
                     "%d Baud fragt, nicht.",
                     "Measured: the comparison last switched the meter at address %s to %d baud. Afterwards it should be back at %d baud, but no clean reply "
                     "at %d baud arrived (%s).\n\n"
                     "This means: the baud rate it answers at now is not confirmed. %d and %d baud are possible.\n\n"
                     "Next steps:\n"
                     "1. %s\n"
                     "2. On “Scan bus”, “Search the baud rate of the meter at the address above”.\n"
                     "3. If it answers at a baud rate other than %d, switch it back on “Address and ID”. Until then a central unit that asks at %d baud does "
                     "not find it."),
                   t.Text().c_str(), tried, orig, orig, mbus::ResultText(back, de), orig, tried,
                   back == Result::PortError ? T("Den Anschluss prüfen (Stecker, Gateway) und oben neu wählen.", "Check the port (plug, gateway) and select it above again.")
                                             : T("Prüfen, ob der Zähler noch angeschlossen ist.", "Check whether the meter is still connected."),
                   orig, orig);
    return f;
}

Finding CompareFinding(const Target& t, std::vector<Quality> qs, int orig, bool de)
{
    std::sort(qs.begin(), qs.end(), [](const Quality& a, const Quality& b) { return a.baud < b.baud; });
    Finding f;
    f.check = Fmt(T("Vergleich der Baudraten für Adresse %s", "Baud rate comparison for address %s"), t.Text().c_str());
    int origPct = 0, bestPct = -1, best = 0;
    std::wstring line;
    std::vector<int> others, left;                          // mit der eingestellten verglichen, ausgelassen
    for (const Quality& q : qs) {
        if (!line.empty()) line += L" · ";
        if (q.unsupported) {
            line += Fmt(T("%d Baud: nicht verglichen", "%d baud: not compared"), q.baud);
            left.push_back(q.baud);
            continue;
        }
        if (q.baud != orig) others.push_back(q.baud);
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
    const std::wstring open = left.empty() ? std::wstring()
        : Fmt(T(" Nicht verglichen: %s – ob es damit besser wird, ist offen (Grund in der Zeile dazu).", " Not compared: %s – whether that is better is open (reason in its row)."),
              BaudList(left, de).c_str());
    if (origPct >= 98) {
        f.level = Level::Ok;
        f.detail = Fmt(T("Mit %d Baud läuft die Verbindung stabil – keine Umstellung nötig.", "At %d baud the connection is stable – no change needed."), orig);
    } else if (others.empty()) {
        f.level = Level::Warn;
        f.detail = T("Keine andere Baudrate ließ sich vergleichen. Ob die Baudrate die Ursache ist, zeigt dieser Test hier nicht; die Gründe stehen in den Zeilen darüber.\n\n",
                     "No other baud rate could be compared. This test does not show here whether the baud rate is the cause; the reasons are in the rows above.\n\n") +
                   NarrowFlaky(de);
    } else if (best == orig) {
        f.level = Level::Warn;
        f.detail = (left.empty() ? std::wstring(T("Mit keiner anderen Baudrate wird es besser – an der Baudrate liegt es nicht.",
                                                  "No other baud rate is better – the baud rate is not the cause."))
                                 : Fmt(T("Mit %s wird es nicht besser.", "It is not better at %s."), BaudList(others, de).c_str()) + open) +
                   L"\n\n" + NarrowFlaky(de);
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
        f.detail = (left.empty() ? std::wstring(T("Die Baudraten unterscheiden sich kaum – an der Baudrate liegt es nicht.",
                                                  "The baud rates hardly differ – the baud rate is not the cause."))
                                 : T("Die verglichenen Baudraten unterscheiden sich kaum.", "The compared baud rates hardly differ.") + open) +
                   L"\n\n" + NarrowFlaky(de);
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
    case Fix::CompareAnyway: return T("Trotzdem vergleichen …", "Compare anyway …");
    default: return {};
    }
}

// ================================================================== Leitungstest

void CountFrames(const uint8_t* p, size_t n, LineStats& st)
{
    for (size_t i = 0; i < n;) {
        Frame f;
        size_t used = 0;
        std::wstring err;
        if ((p[i] != 0x10 && p[i] != 0x68) || mbus::ParseFrame(p + i, n - i, f, used, err) != mbus::Parse::Ok) {
            ++i;
            continue;
        }
        if (f.c & 0x40) ++st.requests;      // PRM-Bit: Anfrage eines Masters (SND_NKE, SND_UD, REQ_UD1/2)
        else ++st.replies;                  // RSP_UD eines Zaehlers
        st.frameBytes += (int)used;
        if (st.firstFrame.empty()) st.firstFrame = mbus::HexString(p + i, std::min<size_t>(used, 24)) + (used > 24 ? L" …" : L"");
        i += used;
    }
}

Result LineTest(Master& m, DWORD ms, LineStats& st, const ProgressFn& progress)
{
    st = {};
    st.baud = m.Baud();
    const bool de = m.De();
    const double byteMs = 11000.0 / std::max(st.baud, 300);
    uint8_t buf[256];
    const ULONGLONG start = GetTickCount64();
    ULONGLONG lastByte = 0, burstStart = 0, lastProg = 0, lowStart = 0, lowEnd = 0;
    bool inBurst = false, inLow = false;
    int burstBytes = 0, logged = 0, unlogged = 0;
    DWORD burstFlags = 0;
    mbus::Bytes burst;                                      // Zeichen der laufenden Stoerung (fuer die Telegrammsuche)
    auto close = [&] {
        inBurst = false;
        const DWORD dur = (DWORD)(lastByte - burstStart);
        st.longestMs = std::max(st.longestMs, dur);
        const int before = st.requests + st.replies;
        CountFrames(burst.data(), burst.size(), st);
        const int frames = st.requests + st.replies - before;
        if (logged >= 60) {
            ++unlogged;
            return;
        }
        ++logged;
        std::wstring s = frames == 1 ? Fmt(T("Ohne Anfrage: %d Zeichen mit einem vollständigen Telegramm", "Without a request: %d characters with one complete telegram"),
                                           burstBytes)
                       : frames ? Fmt(T("Ohne Anfrage: %d Zeichen mit %d vollständigen Telegrammen", "Without a request: %d characters with %d complete telegrams"),
                                      burstBytes, frames)
                                : Fmt(T("Störung: %d Zeichen", "Interference: %d characters"), burstBytes);
        if (dur >= 10) s += Fmt(T(" in %u ms", " in %u ms"), dur);
        if (!burst.empty()) s += L"   " + mbus::HexString(burst.data(), std::min<size_t>(burst.size(), 16)) + (burstBytes > 16 ? L" …" : L"");
        const std::wstring u = port::Port::ErrorText(burstFlags, de);
        if (!u.empty()) s += L"   (" + u + L")";
        m.Log(LogKind::Warn, s);
    };
    // Pegel 0 am Stueck: Beginn und letzter Nachweis (Break oder Nullbytes)
    auto closeLow = [&] {
        if (!inLow) return;
        inLow = false;
        const DWORD d = (DWORD)(lowEnd - lowStart);
        st.lowMs += d;
        st.longestLowMs = std::max(st.longestLowMs, d);
    };
    auto finish = [&](ULONGLONG end, DWORD total) {
        if (inBurst) close();
        if (inLow) {
            st.lowAtEnd = end <= lowEnd + 150;
            closeLow();
        }
        st.ms = total;
        st.lowMs = std::min(st.lowMs, st.ms);
        st.longestLowMs = std::min(st.longestLowMs, st.ms);
    };
    m.Log(LogKind::Info, Fmt(T("Leitungstest: %u s lauschen, ohne zu senden (%d Baud)", "Line test: listening for %u s without sending (%d baud)"),
                             (unsigned)((ms + 500) / 1000), st.baud));
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now - start >= ms) break;
        if (m.Cancelled()) {
            finish(now, (DWORD)(now - start));
            return Result::Cancelled;
        }
        if (progress && now - lastProg >= 500) {
            lastProg = now;
            progress((int)((now - start) / 1000), (int)(ms / 1000),
                     Fmt(T("Leitung: %u von %u s, %d Störzeichen", "Line: %u of %u s, %d interference characters"), (unsigned)((now - start) / 1000),
                         (unsigned)(ms / 1000), st.bytes));
        }
        const ULONGLONG before = now;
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
        int z = 0;
        for (int i = 0; i < k; ++i) z += buf[i] == 0;
        // Pegel 0: die Schnittstelle meldet ein Break oder liefert (fast) nur Nullbytes
        if ((fl & CE_BREAK) || (k > 0 && z * 10 >= k * 7)) {
            if (!inLow || before > lowEnd + 150) {
                closeLow();
                inLow = true;
                lowStart = std::max(before, now - (ULONGLONG)std::max(1.0, k * byteMs));
            }
            lowEnd = now;
        } else if (inLow && now > lowEnd + 150) {
            closeLow();
        }
        if (k > 0 || fl) {
            if (!inBurst) {
                inBurst = true;
                ++st.bursts;
                burstStart = now;
                burstBytes = 0;
                burstFlags = 0;
                burst.clear();
            }
            burstBytes += k;
            burstFlags |= fl;
            st.bytes += k;
            st.zeros += z;
            if (burst.size() < 4096) burst.insert(burst.end(), buf, buf + std::min<size_t>((size_t)k, 4096 - burst.size()));
            lastByte = now;
        } else if (inBurst && now - lastByte >= 60) {
            close();
        }
    }
    finish(GetTickCount64(), ms);
    if (unlogged) m.Log(LogKind::Warn, Fmt(T("… und %d weitere Störungen", "… and %d more interference bursts"), unlogged));
    return Result::Ok;
}

LineVerdict Judge(const LineStats& st)
{
    if (st.bytes == 0 && !st.parity && !st.framing && !st.overrun && !st.breaks) return LineVerdict::Quiet;
    // ueberwiegend Pegel 0: so kann kein Zeichen ankommen
    if (st.ms && st.lowMs * 2 >= st.ms) return LineVerdict::Low;
    if (st.requests + st.replies) return LineVerdict::Traffic;
    return LineVerdict::Noise;
}

Finding LineFinding(const LineStats& st, bool de)
{
    Finding f;
    const std::wstring dur = Secs(st.ms, de);
    f.check = Fmt(T("Leitung (%s gelauscht)", "Line (listened for %s)"), dur.c_str());
    switch (Judge(st)) {
    case LineVerdict::Quiet:
        f.level = Level::Ok;
        f.result = T("ruhig – keine Zeichen ohne Anfrage", "quiet – no characters without a request");
        f.detail = Fmt(T("In %s kam kein einziges Zeichen, obwohl niemand gefragt hat. So soll es sein.\n\nDas zeigt nur, dass keine Störungen ankommen. "
                         "Ob die Busspannung bei den Zählern reicht, zeigt erst eine Antwort.",
                         "In %s not a single character arrived although nobody asked. That is how it should be.\n\nThis only shows that no interference "
                         "arrives. Whether the bus voltage at the meters is sufficient only an answer can show."),
                       dur.c_str());
        break;
    case LineVerdict::Low: {
        f.level = Level::Error;
        f.result = Fmt(T("Pegel 0 während %s von %s – dabei kann keine Antwort ankommen", "level 0 for %s of %s – no reply can arrive meanwhile"),
                       Secs(st.lowMs, de).c_str(), dur.c_str());
        std::wstring d = Fmt(T("Gemessen: Die Empfangsleitung stand %s von %s auf Pegel 0, am Stück bis zu %s; %s. Die Schnittstelle meldet das als "
                               "Unterbrechung (Break) oder liefert Nullbytes. Solange die Leitung auf 0 steht, kann keine Antwort ankommen.\n\n",
                               "Measured: the receive line was at level 0 for %s of %s, for up to %s at a stretch; %s. The port reports this as a "
                               "break or delivers zero bytes. As long as the line is at 0, no reply can arrive.\n\n"),
                             Secs(st.lowMs, de).c_str(), dur.c_str(), Secs(st.longestLowMs, de).c_str(),
                             st.lowAtEnd ? T("am Ende stand sie noch auf 0", "at the end it was still at 0")
                                         : T("am Ende war sie wieder frei", "at the end it was free again"));
        d += NarrowLow(de, true);
        f.detail = d;
        break;
    }
    case LineVerdict::Traffic: {
        f.level = Level::Warn;
        const std::wstring rq = Num(st.requests, T("Anfrage", "request"), T("Anfragen", "requests"));
        const std::wstring rp = Num(st.replies, T("Antwort", "reply"), T("Antworten", "replies"));
        f.result = st.requests ? Fmt(T("ein anderer Master fragt am Bus (%s, %s)", "another master is asking on the bus (%s, %s)"), rq.c_str(), rp.c_str())
                               : Fmt(T("Zähler antworten, ohne dass MBusConfBox fragt (%s)", "meters answer without MBusConfBox asking (%s)"), rp.c_str());
        const int n = st.requests + st.replies;
        std::wstring d = n == 1 ? Fmt(T("Gemessen: In %s kam ein vollständiges M-Bus-Telegramm mit stimmender Prüfsumme an, obwohl MBusConfBox nichts "
                                        "gesendet hat – %s: %s",
                                        "Measured: in %s, one complete M-Bus telegram with a correct checksum arrived although MBusConfBox sent nothing – "
                                        "%s: %s"),
                                      dur.c_str(),
                                      st.requests ? T("die Anfrage eines Masters", "a request from a master") : T("die Antwort eines Zählers", "a reply from a meter"),
                                      st.firstFrame.c_str())
                                : Fmt(T("Gemessen: In %s kamen %d vollständige M-Bus-Telegramme mit stimmender Prüfsumme an, obwohl MBusConfBox nichts "
                                        "gesendet hat – %s. Das erste: %s",
                                        "Measured: in %s, %d complete M-Bus telegrams with a correct checksum arrived although MBusConfBox sent nothing – "
                                        "%s. The first: %s"),
                                      dur.c_str(), n,
                                      (!st.requests ? std::wstring(T("alles Antworten von Zählern", "all of them replies from meters"))
                                       : !st.replies ? std::wstring(T("alles Anfragen eines Masters", "all of them requests from a master"))
                                                     : rq + T(" eines Masters und ", " from a master and ") + rp + T(" von Zählern", " from meters"))
                                          .c_str(),
                                      st.firstFrame.c_str());
        if (st.bytes > st.frameBytes)
            d += Fmt(T("\nDazu kamen %d Zeichen, die kein vollständiges Telegramm ergeben.", "\nIn addition, %d characters arrived that do not form a complete telegram."),
                     st.bytes - st.frameBytes);
        d += T("\n\nDaraus folgt: Ein anderer Master fragt den Bus ab, z. B. die Zentrale oder ein zweiter Pegelwandler – Zähler senden beim M-Bus nur, "
               "wenn sie gefragt werden. Fragen er und MBusConfBox zur selben Zeit, überlagern sich die Telegramme; Antworten gehen dann verloren "
               "oder kommen verstümmelt an, und die Ergebnisse der Fehlersuche sind nicht eindeutig.\n\n"
               "Abhilfe: Für die Fehlersuche den anderen Master abklemmen und den Leitungstest wiederholen – danach muss die Leitung ruhig sein.",
               "\n\nThis means: another master is polling the bus, e.g. the central unit or a second level converter – on the M-Bus, meters only "
               "send when they are asked. If it and MBusConfBox ask at the same time, the telegrams overlap; replies are then lost or arrive garbled, "
               "and the troubleshooting results are not clear-cut.\n\n"
               "Remedy: disconnect the other master for troubleshooting and repeat the line test – afterwards the line has to be quiet.");
        f.detail = d;
        break;
    }
    case LineVerdict::Noise: {
        f.level = Level::Warn;
        f.result = Num(st.bytes, T("Störzeichen", "interference character"), T("Störzeichen", "interference characters")) + T(" in ", " in ") +
                   Num(st.bursts, T("Störung", "burst"), T("Störungen", "bursts"));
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
        std::wstring d = Fmt(st.bytes == 1 ? T("Gemessen: In %s kam %s in %s an, obwohl niemand gefragt hat", "Measured: in %s, %s arrived in %s although nobody asked")
                                           : T("Gemessen: In %s kamen %s in %s an, obwohl niemand gefragt hat", "Measured: in %s, %s arrived in %s although nobody asked"),
                             dur.c_str(), Num(st.bytes, T("Zeichen", "character"), T("Zeichen", "characters")).c_str(),
                             Num(st.bursts, T("Störung", "burst"), T("Störungen", "bursts")).c_str());
        if (st.longestMs >= 10) d += Fmt(T("; die längste dauerte %s", "; the longest lasted %s"), Secs(st.longestMs, de).c_str());
        d += T(". Ein vollständiges Telegramm war nicht darunter. Uhrzeit und Inhalt jeder Störung stehen im Protokoll.",
               ". There was no complete telegram among them. The time and content of every burst are in the log.");
        if (st.lowMs)
            d += Fmt(T(" Zeitweise stand die Leitung auf Pegel 0 (zusammen %s).", " At times the line was at level 0 (%s in total)."), Secs(st.lowMs, de).c_str());
        d += T("\n\nEingrenzen:\n"
               "1. Den Bus an den Klemmen des Pegelwandlers abklemmen und den Leitungstest gleich lang wiederholen. Kommen weiter Zeichen, entstehen "
               "sie im Pegelwandler oder an seinem Anschluss am PC, nicht auf der Leitung.\n"
               "2. Ohne Bus ruhig: Die Zeichen kommen über die Leitung. Stränge einzeln anschließen und jedes Mal wiederholen – mit dem betroffenen "
               "Strang kommen sie wieder.\n"
               "3. Seltene Störungen: einen längeren Test laufen lassen (z. B. 1 Stunde) und die Uhrzeiten im Protokoll mit dem Schalten von Geräten "
               "im Haus vergleichen.\n",
               "\n\nNarrowing down:\n"
               "1. Disconnect the bus at the terminals of the level converter and repeat the line test for the same time. If characters keep "
               "arriving, they arise in the level converter or its connection to the PC, not on the line.\n"
               "2. Quiet without the bus: the characters come over the line. Connect the branches one at a time and repeat each time – they come "
               "back with the affected branch.\n"
               "3. Rare interference: run a longer test (e.g. 1 hour) and compare the times in the log with devices switching in the building.\n");
        d += Fmt(T("4. Hängt am Bus eine Zentrale, die mit einer anderen Baudrate als %d fragt: den Test mit ihrer Baudrate wiederholen (oben "
                   "einstellen). Erkennt er dann vollständige Telegramme, kommen die Zeichen von ihr.",
                   "4. If a central unit that asks at a baud rate other than %d is connected to the bus: repeat the test at its baud rate (set "
                   "above). If it then recognises complete telegrams, the characters come from it."),
                 st.baud);
        f.detail = d;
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
            if (e.second) ++q.second;
            if (fl == Fault::Unexpected && q.why.empty()) q.why = m.Why();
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
    for (int i = 1; i <= (int)Fault::Low; ++i)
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
    const int low = q.fault[(int)Fault::Low];
    const int odd = q.fault[(int)Fault::Unexpected];
    if (q.ok == q.tries) {
        f.level = slow ? Level::Warn : Level::Ok;
        if (!slow) d += T("Die Verbindung ist stabil.", "The connection is stable.");
    } else {
        f.level = q.ok == 0 ? Level::Error : Level::Warn;
        if (low && low * 2 >= q.tries - q.ok) {
            // nur Nullbytes statt einer Antwort: das ist keine (gestoerte) Antwort, sondern Pegel 0 auf der Empfangsleitung
            if (q.ok == 0 && low == q.tries)
                d += Fmt(T("Gemessen: Auf keine der %d Abfragen kam eine Antwort; stattdessen kamen nur Nullbytes – die Empfangsleitung stand auf Pegel 0. "
                           "Solange sie auf 0 steht, kann keine Antwort ankommen.\n\n",
                           "Measured: none of the %d requests got a reply; only zero bytes arrived instead – the receive line was at level 0. "
                           "As long as it is at 0, no reply can arrive.\n\n"),
                         q.tries);
            else
                d += low == 1 ? std::wstring(T("Gemessen: Bei einer Abfrage kamen statt der Antwort nur Nullbytes – die Empfangsleitung stand auf Pegel 0.\n\n",
                                               "Measured: for one request only zero bytes arrived instead of the reply – the receive line was at level 0.\n\n"))
                              : Fmt(T("Gemessen: Bei %d Abfragen kamen statt der Antwort nur Nullbytes – die Empfangsleitung stand auf Pegel 0.\n\n",
                                      "Measured: for %d requests only zero bytes arrived instead of the reply – the receive line was at level 0.\n\n"),
                                    low);
            d += NarrowLow(de, false);
        } else if (q.second) {
            // Beweis: ein zweites vollstaendiges Telegramm kann nur von einem zweiten Geraet kommen
            d += Fmt(T("Nach %d Antworten kam ein zweites vollständiges Telegramm: Auf diese Adresse antworten mindestens zwei Geräte. ",
                       "After %d replies a second complete telegram arrived: at least two devices answer at this address. "),
                     q.second);
            if (t.secondary)
                d += T("Abhilfe: die vollständige Sekundäradresse mit Hersteller, Version und Medium verwenden; doppelte Kennnummern unter „Adresse und Kennung“ ändern.",
                       "Remedy: use the complete secondary address with manufacturer, version and medium; change duplicate IDs on “Address and ID”.");
            else
                d += std::wstring(t.primary == 0 ? T("Neue Zähler haben ab Werk meist die Primäradresse 0. ", "New meters usually have primary address 0 from the factory. ") : L"") +
                     T("Abhilfe: Bus nach Sekundäradressen durchsuchen und jedem Zähler eine eigene Primäradresse geben.",
                       "Remedy: scan the bus for secondary addresses and give each meter its own primary address.");
            f.fix = Fix::ScanSecondary;
            f.baud = q.baud;
        } else if (odd && odd >= noRep && odd >= line && odd >= extra) {
            d += odd == 1 ? std::wstring(T("Gemessen: Auf eine Abfrage kam ein fehlerfreies Telegramm, das nicht zur Anfrage passt. ",
                                           "Measured: one request was followed by a valid telegram that does not match it. "))
                          : Fmt(T("Gemessen: Auf %d Abfragen kam ein fehlerfreies Telegramm, das nicht zur Anfrage passt. ",
                                  "Measured: %d requests were followed by a valid telegram that does not match them. "), odd);
            d += UnexpectedText(t, q.why, de);
            f.fix = Fix::ScanSecondary;
            f.baud = q.baud;
        } else if (extra && extra >= noRep && extra >= line) {
            d += T("Nach der Antwort kamen weitere Zeichen, aber kein zweites vollständiges Telegramm. Das passt zu einem zweiten Gerät unter derselben "
                   "Adresse oder zu einer Störung direkt nach der Antwort. Zum Unterscheiden: Bus nach Sekundäradressen durchsuchen – findet die Suche "
                   "zwei Zähler mit dieser Adresse, ist sie doppelt vergeben; findet sie einen, „Leitung prüfen“.",
                   "After the reply, further characters arrived, but no second complete telegram. That fits a second device at the same address or "
                   "interference right after the reply. To tell them apart: scan the bus for secondary addresses – if the search finds two meters with "
                   "this address, it is used twice; if it finds one, run “Check line”.");
            f.fix = Fix::ScanSecondary;
            f.baud = q.baud;
        } else if (noRep >= line) {
            d += q.ok == 0 && noRep == q.tries
                     ? std::wstring(T("Auf keine Anfrage kam eine Antwort. Weiter mit dem Assistenten „Zähler wird nicht gefunden“ – er grenzt die Ursache ein.",
                                      "No request got a reply. Continue with the assistant “Meter is not found” – it narrows down the cause."))
                     : std::wstring(T("Der Zähler antwortet, aber nicht auf jede Anfrage.\n\n", "The meter answers, but not to every request.\n\n")) + NarrowFlaky(de);
        } else {
            d += std::wstring(T("Antworten kommen gestört an.\n\n", "Replies arrive garbled.\n\n")) + NarrowGarbled(de);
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

Result QualityCompare(Master& m, const Target& t, int count, const FindingFn& add, const ProgressFn& progress, int accept)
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
        f.result = T("übersprungen – mit der eingestellten Baudrate kam keine fehlerfreie Antwort",
                     "skipped – no error-free reply at the set baud rate");
        f.detail = T("Zum Umstellen muss der Zähler erst einmal fehlerfrei antworten.\n\nNächster Schritt: der Assistent „Zähler wird nicht gefunden“.",
                     "To switch it, the meter first has to answer without errors.\n\nNext step: the assistant “Meter is not found”.");
        add(f);
        return Result::Ok;
    }
    // Umgestellt wird nur genau ein Zaehler: der, der hier antwortet. Auf einer gestoerten Leitung so oft nachfragen, wie die
    // eben gemessene Antwortquote noetig macht.
    Target x;
    r = q0.second ? m.Refuse(Fmt(T("Auf Adresse %s antworten mindestens zwei Geräte. Alle würden die Baudrate wechseln.",
                                   "At least two devices answer at address %s. All of them would change the baud rate."), t.Text().c_str()))
                  : m.AddressForWrite(t, &x, std::clamp(5 * q0.tries / q0.ok, 3, 30), accept);
    // Laesst sich nur nicht feststellen, ob weitere Zaehler gemeint sind, kann der Benutzer es wissen: Knopf "Trotzdem vergleichen"
    auto anyway = [&](Finding& f) {
        f.fix = Fix::CompareAnyway;
        f.target = t;
        f.baud = orig;
        f.value = count;
        f.accept = accept | m.Unsure();
    };
    if (Stop(r)) return r;
    if (r == Result::Ok && x.secondary && !t.secondary) {
        // Umgestellt und gemessen wird jetzt ueber die Sekundaeradresse (zwei Telegramme je Abfrage). Damit der Vergleich stimmt, auch die
        // eingestellte Baudrate so messen
        r = QualityTest(m, x, count, q0, progress);
        if (r != Result::Ok) return r;
        qs[0] = q0;
        Finding f = QualityFinding(x, q0, de);
        f.detail = T("Ab hier läuft der Vergleich über die Sekundäradresse, damit nur dieser Zähler umgestellt wird.\n\n",
                     "From here on the comparison uses the secondary address so that only this meter is switched.\n\n") + f.detail;
        add(f);
    }
    if (r != Result::Ok) {
        Finding f;
        f.level = Level::Warn;
        f.check = T("Vergleich der Baudraten", "Baud rate comparison");
        f.result = T("übersprungen – der Zähler ist nicht eindeutig", "skipped – the meter is not unambiguous");
        f.detail = T("Für den Vergleich müsste MBusConfBox die Baudrate des Zählers ändern. ", "For the comparison MBusConfBox would have to change the meter's baud rate. ") +
                   (m.Why().empty() ? std::wstring(mbus::ResultText(r, de)) : m.Why());
        f.fix = Fix::ScanSecondary;
        f.baud = orig;
        if (r == Result::Refused && m.Unsure()) anyway(f);
        add(f);
        return Result::Ok;
    }
    for (int b : kCompare) {
        if (b == orig) continue;
        Quality qb;
        auto skipped = [&](const std::wstring& why, bool ask) {
            qb.unsupported = true;
            qb.baud = b;
            Finding f;
            f.level = Level::Warn;
            f.check = Fmt(T("Vergleich mit %d Baud", "Comparison at %d baud"), b);
            f.result = T("nicht verglichen", "not compared");
            f.detail = why;
            if (ask) anyway(f);
            add(f);
        };
        auto portFailed = [&](const wchar_t* state) {
            Finding f;
            f.level = Level::Warn;
            f.check = T("Vergleich der Baudraten", "Baud rate comparison");
            f.result = Fmt(T("abgebrochen – Fehler an der Schnittstelle bei %d Baud", "stopped – port error at %d baud"), b);
            f.detail = Fmt(T("Gemessen: Die Schnittstelle meldete während des Tests mit %d Baud einen Fehler (Einzelheiten im Protokoll). %s\n\n"
                             "Nächster Schritt: Stecker und Kabel des Pegelwandlers bzw. die Netzwerkverbindung des Gateways prüfen und "
                             "den Vergleich wiederholen.",
                             "Measured: the port reported an error during the test at %d baud (details in the log). %s\n\n"
                             "Next step: check the plug and cable of the level converter or the network connection of the gateway and repeat the "
                             "comparison."),
                           b, state);
            add(f);
            return Result::PortError;
        };
        // Antwortet mit b unter dieser Adresse schon ein anderer, traefe das Zurueckstellen auch ihn
        r = m.BaudFree(x, b, accept);
        if (r == Result::PortError) return portFailed(T("Der Zähler wurde noch nicht umgestellt.", "The meter had not been switched yet."));
        if (Stop(r)) return r;
        if (r != Result::Ok) {
            skipped(m.Why(), r == Result::Refused && m.Unsure());
            qs.push_back(qb);
            continue;
        }
        m.Log(LogKind::Info, Fmt(T("Zähler vorübergehend auf %d Baud umstellen", "Switching the meter to %d baud for a while"), b));
        r = m.SwitchBaud(x, b);
        const std::wstring why = m.Why();
        Result rt = r;
        if (r == Result::Ok) rt = QualityTest(m, x, count, qb, progress);
        qb.baud = b;
        // Ab hier kann der Zaehler auf b stehen: in jedem Fall zurueckstellen, auch nach Abbruch oder Schnittstellenfehler
        const bool portError = rt == Result::PortError;
        const Result back = Restore(m, x, orig, b, portError);
        if (back != Result::Ok) {
            add(NotRestored(x, orig, b, back, de));
            return back;
        }
        if (portError)
            return portFailed(Fmt(T("Der Zähler steht wieder auf %d Baud und antwortet dort.", "The meter is back at %d baud and answers there."), orig).c_str());
        if (r == Result::Ok) add(QualityFinding(x, qb, de));
        else if (r != Result::Cancelled) skipped(why.empty() ? mbus::ResultText(r, de) : why, false);
        qs.push_back(qb);
        if (rt == Result::Cancelled) return Result::Cancelled;
    }
    add(CompareFinding(x, qs, orig, de));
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
        bool low = m.Last().fault == Fault::Low;
        if (r == Result::NoReply) {
            r = m.Select(mbus::SecondaryAddress{}, 0);
            low = m.Last().fault == Fault::Low;
            if (r != Result::NoReply && !low && !Stop(r)) m.SndNke(mbus::ADDR_NETWORK, 0);
        }
        if (!Stop(r) && low) {
            s.low = true;                                   // nur Nullbytes: keine Antwort, sondern Pegel 0
        } else if (!Stop(r) && r != Result::NoReply) {
            s.answered = true;
            s.garbled = r != Result::Ok;
        }
        return r;
    };
    int i = 0;
    for (int b : mbus::kBaudSearchOrder) {
        if (m.FixedBaud() && b != orig) continue;                 // transparentes Gateway: nur die eingestellte Baudrate
        if (progress) progress(i++, 8, Fmt(T("Baudraten am Bus: %d Baud", "Baud rates on the bus: %d baud"), b));
        if (m.Cancelled()) {
            m.SetBaud(orig);
            return Result::Cancelled;
        }
        if (!m.SetBaud(b)) {
            if (!m.PortAlive()) return Result::PortError;
            continue;                                             // der Anschluss kann sie nicht (steht im Protokoll): nicht geprueft
        }
        m.Log(LogKind::Info, Fmt(T("Baudraten am Bus: %d Baud", "Baud rates on the bus: %d baud"), b));
        BaudSeen s;
        s.baud = b;
        Result r = probe(s);
        // eine einzelne gestoerte Antwort kann auch eine Stoerung sein: noch einmal fragen
        if (!Stop(r) && s.garbled) {
            BaudSeen again;
            r = probe(again);
            if (!again.answered) {
                s = BaudSeen{ b };
                s.low = again.low;
            }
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
    std::wstring list, lowList;
    int n = 0, other = 0, lows = 0;
    bool atAsk = false, garbled = false;
    for (const BaudSeen& s : seen) {
        if (s.low) {
            if (!lowList.empty()) lowList += L", ";
            lowList += Fmt(T("%d Baud", "%d baud"), s.baud);
            ++lows;
        }
        if (!s.answered) continue;
        if (!list.empty()) list += L", ";
        list += Fmt(T("%d Baud", "%d baud"), s.baud);
        if (s.garbled) list += T(" (gestört)", " (garbled)");
        garbled |= s.garbled;
        ++n;
        if (s.baud == askBaud) atAsk = true;
        else if (!other) other = s.baud;
    }
    const std::wstring where = lows == (int)seen.size() ? std::wstring(T("bei jeder Baudrate", "at every baud rate")) : T("bei ", "at ") + lowList;
    const std::wstring lowSeen = Fmt(T("Gemessen: Statt einer Antwort kamen %s nur Nullbytes – die Empfangsleitung stand auf Pegel 0. ",
                                       "Measured: %s only zero bytes arrived instead of a reply – the receive line was at level 0. "),
                                     where.c_str());
    if (!n && lows) {
        f.level = Level::Error;
        f.result = T("Pegel 0 statt Antwort ", "level 0 instead of a reply ") + where;
        f.detail = lowSeen + T("Solange sie auf 0 steht, kann keine Antwort ankommen – welche Geräte mit welcher Baudrate am Bus sind, lässt sich "
                               "so nicht feststellen.\n\n",
                               "As long as it is at 0, no reply can arrive – which devices are on the bus at which baud rate cannot be "
                               "determined this way.\n\n") +
                   NarrowLow(de, false);
        return f;
    }
    if (!n) {
        f.level = Level::Error;
        f.result = T("Mit keiner Baudrate antwortet ein Gerät", "No device answers at any baud rate");
        f.detail = NobodyText(seen, de);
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
    if (seen.size() > 1 && seen.size() < 8) {
        std::vector<int> missing;
        for (int b : mbus::kBaudSearchOrder)
            if (std::none_of(seen.begin(), seen.end(), [b](const BaudSeen& s) { return s.baud == b; })) missing.push_back(b);
        std::sort(missing.begin(), missing.end());
        f.detail += Fmt(T("\n\nNicht geprüft, weil der Anschluss sie nicht kann: %s.", "\n\nNot checked because the port does not support them: %s."),
                        BaudList(missing, de).c_str());
    }
    if (lows) f.detail += L"\n\n" + lowSeen + T("Den Leitungstest laufen lassen: Er misst, wie lange der Pegel 0 ansteht.",
                                                "Run the line test: it measures how long the level 0 lasts.");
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
        end.result = T("Zähler antwortet zuverlässig, so wie die Zentrale fragt", "meter answers reliably, the way the central unit asks");
        end.detail = T("Ausgeschlossen sind damit Zähler, Adresse und Baudrate – an der Stelle, an der der Pegelwandler gerade angeschlossen ist. Findet die "
                       "Zentrale den Zähler trotzdem nicht, liegt es am Weg von dieser Stelle zur Zentrale oder an der Zentrale selbst.\n\n"
                       "Eingrenzen:\n"
                       "1. Den Pegelwandler dort anschließen, wo die Zentrale angeschlossen ist (Zentrale abgeklemmt), und den Assistenten wiederholen.\n"
                       "2. Antwortet der Zähler auch von dort zuverlässig, ist die Leitung in Ordnung; dann liegt es an der Zentrale: Adresse, Baudrate, "
                       "Primär- oder Sekundäradressierung, Wartezeit und welche Telegramme sie auswertet. Ob ihr Pegelwandler den ganzen Strang versorgt, "
                       "zeigt die Busspannung am Zähler, gemessen während die Zentrale angeschlossen ist.\n"
                       "3. Antwortet er von dort nicht oder unzuverlässig, liegt es an der Leitung dazwischen: auf halber Strecke anschließen und "
                       "wiederholen, bis die Stelle gefunden ist.",
                       "This rules out meter, address and baud rate – at the point where the level converter is connected right now. If the central unit "
                       "still does not find the meter, the cause is the way from this point to the central unit or the central unit itself.\n\n"
                       "Narrowing down:\n"
                       "1. Connect the level converter where the central unit is connected (central unit disconnected) and repeat the assistant.\n"
                       "2. If the meter answers reliably from there too, the line is fine; then the cause is the central unit: address, baud rate, primary "
                       "or secondary addressing, timeout and which telegrams it evaluates. Whether its level converter supplies the whole branch is shown "
                       "by the bus voltage at the meter, measured while the central unit is connected.\n"
                       "3. If it does not answer from there, or not reliably, the cause is the line in between: connect halfway and repeat until the spot "
                       "is found.");
    } else {
        end.level = Level::Warn;
        end.result = T("Zähler erreichbar, aber nicht zuverlässig", "Meter reachable, but not reliable");
        end.detail = T("Der Zähler antwortet, aber nicht immer fehlerfrei oder nicht schnell genug – die Einzelheiten stehen in den Zeilen darüber. Eine "
                       "Zentrale mit wenig Wiederholungen oder kurzer Wartezeit verliert ihn dann.\n\n"
                       "Eingrenzen: Ist nur die Antwortzeit zu lang, in der Zentrale die Wartezeit erhöhen – findet sie den Zähler danach, war das die "
                       "Ursache. Bei fehlerhaften Antworten „Leitung prüfen“ und „Verbindung testen“ mit Baudraten-Vergleich laufen lassen.",
                       "The meter answers, but not always without errors or not fast enough – the details are in the rows above. A central unit with few "
                       "retries or a short timeout then loses it.\n\n"
                       "Narrowing down: if only the reply time is too long, increase the timeout in the central unit – if it finds the meter afterwards, "
                       "that was the cause. With faulty replies, run “Check line” and “Test connection” with the baud rate comparison.");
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
    // Woran sich mehrere Geraete unter derselben Adresse erkennen lassen und was dann hilft
    const std::wstring scanTells = t.secondary
        ? std::wstring(T("Findet die Suche mehr als einen Zähler, auf den die Sekundäradresse passt, antworten mehrere Geräte",
                         "If the search finds more than one meter that matches the secondary address, several devices answer"))
        : Fmt(T("Findet die Suche mehr als einen Zähler mit Primäradresse %u, ist sie doppelt vergeben",
                "If the search finds more than one meter with primary address %u, it is used twice"),
              t.primary);
    const std::wstring remedy = t.secondary
        ? std::wstring(T("Abhilfe: die vollständige Sekundäradresse mit Hersteller, Version und Medium verwenden; doppelte Kennnummern unter „Adresse und Kennung“ ändern.",
                         "Remedy: use the complete secondary address with manufacturer, version and medium; change duplicate IDs on “Address and ID”."))
        : std::wstring(t.primary == 0 ? T("Neue Zähler haben ab Werk meist die Primäradresse 0. ", "New meters usually have primary address 0 from the factory. ") : L"") +
              T("Abhilfe: jedem Zähler unter „Adresse und Kennung“ eine eigene Primäradresse geben.",
                "Remedy: give each meter its own primary address on “Address and ID”.");
    if (q.second) {
        // Beweis: ein zweites vollstaendiges Telegramm nach der Antwort
        end.level = Level::Error;
        end.result = t.secondary ? std::wstring(T("Mindestens zwei Geräte passen auf diese Sekundäradresse", "At least two devices match this secondary address"))
                                 : Fmt(T("Mindestens zwei Geräte antworten auf Adresse %u", "At least two devices answer at address %u"), t.primary);
        end.detail = std::wstring(T("Gemessen: Nach einer Antwort kam ein zweites vollständiges Telegramm – das kann nur von einem zweiten Gerät kommen. ",
                                    "Measured: after a reply a second complete telegram arrived – that can only come from a second device. ")) +
                     remedy;
        end.fix = Fix::ScanSecondary;
        end.baud = m.Baud();
    } else if (const int odd = q.fault[(int)Fault::Unexpected]; odd && odd * 2 >= q.tries - q.ok) {
        end.level = Level::Error;
        end.result = T("Die Antworten gehören nicht zu den Anfragen", "The replies do not belong to the requests");
        end.detail = Fmt(T("Gemessen: Auf %d von %d Anfragen kam ein fehlerfreies Telegramm, das nicht zur Anfrage passt. ",
                           "Measured: %d of %d requests were followed by a valid telegram that does not match the request. "), odd, q.tries) +
                     UnexpectedText(t, q.why, de);
        end.fix = Fix::ScanSecondary;
        end.baud = m.Baud();
    } else if (q.ok == 0 && ackOk >= 2) {
        end.level = Level::Error;
        end.result = T("Bestätigung sauber, Daten immer verstümmelt", "acknowledge clean, data always mangled");
        end.detail = Fmt(T("Gemessen: Die Bestätigung (E5) kam %d von 3 Mal sauber an, die Daten in keinem von %d Versuchen.\n\n"
                           "Das passt zu zwei Ursachen: Mehrere Geräte antworten gleichzeitig – ihre gleichen Bestätigungen überlagern sich unauffällig, "
                           "ihre verschiedenen Daten nicht –, oder die Übertragung verfälscht lange Telegramme. Entscheiden lässt es sich so: Bus nach "
                           "Sekundäradressen durchsuchen (Knopf). %s; findet sie nur einen, liegt es an der Übertragung – dann „Leitung prüfen“ und "
                           "„Verbindung testen“ mit Baudraten-Vergleich.\n\n%s",
                           "Measured: the acknowledge (E5) arrived cleanly %d of 3 times, the data in none of %d attempts.\n\n"
                           "That fits two causes: several devices answer at the same time – their identical acknowledges overlap without trace, their "
                           "different data does not – or the transmission corrupts long telegrams. This decides it: scan the bus for secondary "
                           "addresses (button). %s; if it finds only one, the cause is the transmission – then run “Check line” and “Test connection” "
                           "with the baud rate comparison.\n\n%s"),
                         ackOk, q.tries, scanTells.c_str(), remedy.c_str());
        end.fix = Fix::ScanSecondary;
        end.baud = m.Baud();
    } else if (q.ok == 0) {
        end.level = Level::Error;
        end.result = T("Antworten kommen nur gestört an", "Replies arrive only garbled");
        end.detail = Fmt(T("Gemessen: Die Bestätigung (E5) kam %d von 3 Mal sauber an, die Daten in keinem von %d Versuchen.\n\n"
                           "Das passt zu mehreren Geräten unter derselben Adresse oder zu einer stark gestörten Übertragung. Zum Unterscheiden: "
                           "„Leitung prüfen“ – kommen Zeichen ohne Anfrage, ist die Übertragung gestört. Ist die Leitung ruhig, Bus nach "
                           "Sekundäradressen durchsuchen (Knopf). %s.",
                           "Measured: the acknowledge (E5) arrived cleanly %d of 3 times, the data in none of %d attempts.\n\n"
                           "That fits several devices at the same address or a heavily disturbed transmission. To tell them apart: “Check line” – if "
                           "characters arrive without a request, the transmission is disturbed. If the line is quiet, scan the bus for secondary "
                           "addresses (button). %s."),
                         ackOk, q.tries, scanTells.c_str());
        end.fix = Fix::ScanSecondary;
        end.baud = m.Baud();
    } else {
        end.level = Level::Warn;
        end.result = T("Zähler erreichbar, aber nicht zuverlässig", "Meter reachable, but not reliable");
        end.detail = Fmt(T("Gemessen: %d von %d Antworten kamen sauber an. Eine Zentrale mit wenig Wiederholungen verliert den Zähler dann zeitweise.\n\n",
                           "Measured: %d of %d replies arrived cleanly. A central unit with few retries then loses the meter at times.\n\n"),
                         q.ok, q.tries) +
                     NarrowGarbled(de);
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
    Result rb = mbus::FindBaud(m, t, found, progress, baud, true);
    if (Stop(rb)) return rb;
    if (rb == Result::Ok) {
        Frame id;
        const Result ri = m.ReqUd2Single(a, id, 1);
        if (Stop(ri)) return ri;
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
        if (ri == Result::Ok) mbus::AddressFromResponse(id, x.target.sec);      // vor dem Umstellen muss derselbe Zaehler antworten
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
            Result rq = m.ReqUd2Single(mbus::ADDR_TEST, f, 1);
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
                x.target.primary = f.a;
                mbus::AddressFromResponse(f, x.target.sec);      // vor dem Umadressieren muss derselbe Zaehler antworten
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
        add(Nobody(seen, de));
        return Result::Ok;
    }
    Finding x;
    x.level = Level::Error;
    x.check = T("Ergebnis", "Result");
    x.result = Fmt(T("Unter Adresse %u antwortet niemand, am Bus sind aber Geräte (%s)", "nobody answers at address %u, but there are devices on the bus (%s)"),
                   a, BaudList(bauds, de).c_str());
    x.detail = Fmt(T("Gemessen: Mit keiner Baudrate antwortet ein Gerät unter der Primäradresse %u; am Bus antworten aber Geräte.\n\n"
                     "Eingrenzen: Den Bus nach Primäradressen durchsuchen (Knopf; mit „Gefundene Geräte auslesen“ zeigt die Liste zu jeder Adresse die Kennnummer) und "
                     "den gesuchten Zähler an seiner Kennnummer erkennen – oft ist sie die aufgedruckte Seriennummer. Ist er dabei, hat er eine andere "
                     "Primäradresse: sie in der Zentrale eintragen oder dem Zähler die Adresse %u geben. Fehlt er, antwortet er gar nicht – dann den Zähler "
                     "einzeln mit kurzer Leitung direkt am Pegelwandler prüfen.",
                     "Measured: no device answers at primary address %u at any baud rate; but devices do answer on the bus.\n\n"
                     "Narrowing down: scan the bus for primary addresses (button; with “Read found devices” the list shows the ID for every address) and recognise "
                     "the meter by its ID – often it is the printed serial number. If it is there, it has a different primary address: enter that one in "
                     "the central unit or give the meter address %u. If it is missing, it does not answer at all – then check the meter on its own with "
                     "a short line directly at the level converter."),
                   a, a);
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
            Result rq = r == Result::Ok ? m.ReqUd2Single(mbus::ADDR_NETWORK, f, 1) : r;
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
        Frame id;
        const Result ri = m.ReqUd2Single(mbus::ADDR_NETWORK, id, 1);
        if (Stop(ri)) return ri;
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
        mbus::SecondaryAddress have;
        if (ri == Result::Ok && mbus::AddressFromResponse(id, have) && have.man != 0xFFFF) x.target.sec = have;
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
        add(Nobody(seen, de));
        return Result::Ok;
    }
    Finding x;
    x.level = Level::Error;
    x.check = T("Ergebnis", "Result");
    x.result = Fmt(T("Kein Gerät mit Kennnummer %s, am Bus sind aber Geräte (%s)", "no device with ID %s, but there are devices on the bus (%s)"),
                   mbus::BcdId(t.sec.id).c_str(), BaudList(bauds, de).c_str());
    x.detail = Fmt(T("Gemessen: Mit keiner Baudrate meldet sich ein Gerät mit der Kennnummer %s; am Bus antworten aber Geräte.\n\n"
                     "Eingrenzen: Den Bus nach Sekundäradressen durchsuchen (Knopf) und die gefundenen Zähler zuordnen – Hersteller und Medium helfen dabei; "
                     "die Sekundäradresse ist nicht immer die aufgedruckte Seriennummer. Steht der Zähler mit einer anderen Kennnummer in der Liste, diese "
                     "in der Zentrale eintragen. Fehlt er, antwortet er gar nicht – dann den Zähler einzeln mit kurzer Leitung direkt am Pegelwandler prüfen.",
                     "Measured: no device with ID %s reports at any baud rate; but devices do answer on the bus.\n\n"
                     "Narrowing down: scan the bus for secondary addresses (button) and assign the meters found – manufacturer and medium help; the "
                     "secondary address is not always the printed serial number. If the meter is in the list with a different ID, enter that one in the "
                     "central unit. If it is missing, it does not answer at all – then check the meter on its own with a short line directly at the "
                     "level converter."),
                   mbus::BcdId(t.sec.id).c_str());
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
    if (Judge(ls) == LineVerdict::Low) {
        Finding x;
        x.level = Level::Error;
        x.check = T("Ergebnis", "Result");
        x.result = T("Prüfung beendet – erst den Pegel 0 klären", "check stopped – clear up the level 0 first");
        x.detail = T("Solange die Empfangsleitung auf Pegel 0 steht, kann keine Antwort ankommen; weitere Abfragen würden nichts zeigen.\n\n"
                     "Nächster Schritt: Den Bus an den Klemmen des Pegelwandlers abklemmen und „Leitung prüfen“ wiederholen. Bleibt der Pegel 0 ohne "
                     "Bus, liegt es nicht an Leitung oder Zählern, sondern am Pegelwandler oder an seinem Anschluss am PC. Die weiteren Schritte "
                     "stehen in der Zeile „Leitung“.",
                     "As long as the receive line is at level 0, no reply can arrive; further requests would show nothing.\n\n"
                     "Next step: disconnect the bus at the terminals of the level converter and repeat “Check line”. If the level 0 stays without the "
                     "bus, the cause is not the line or the meters but the level converter or its connection to the PC. The further steps are in the "
                     "row “Line”.");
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
    const std::wstring why = m.Why();
    if (rr == Result::Ok) return AssistFound(m, t, baud, f, info, add, progress);
    if (info.fault == Fault::Low) {
        Finding x;
        x.level = Level::Error;
        x.check = Fmt(T("Abfrage wie die Zentrale: Adresse %s mit %d Baud", "Request like the central unit: address %s at %d baud"), t.Text().c_str(), baud);
        x.result = T("Pegel 0 statt Antwort – Prüfung beendet", "level 0 instead of a reply – check stopped");
        x.detail = std::wstring(T("Gemessen: Auf die Anfrage kamen statt einer Antwort nur Nullbytes – die Empfangsleitung stand auf Pegel 0. Solange sie "
                                  "auf 0 steht, kann keine Antwort ankommen; weitere Abfragen würden nichts zeigen.\n\n",
                                  "Measured: only zero bytes arrived instead of a reply to the request – the receive line was at level 0. As long as it "
                                  "is at 0, no reply can arrive; further requests would show nothing.\n\n")) +
                   NarrowLow(de, false);
        add(x);
        return Result::Ok;
    }
    Finding first;
    first.level = rr == Result::NoReply ? Level::Error : Level::Warn;
    first.check = Fmt(T("Abfrage wie die Zentrale: Adresse %s mit %d Baud", "Request like the central unit: address %s at %d baud"), t.Text().c_str(), baud);
    if (rr == Result::NoReply) {
        first.result = T("keine Antwort", "no reply");
        first.detail = T("Genau so fragt die Zentrale – und bekommt keine Antwort. Die folgenden Prüfungen suchen den Grund.",
                         "This is exactly how the central unit asks – and it gets no reply. The following checks look for the reason.");
    } else if (info.fault == Fault::Unexpected) {
        first.result = T("Antwort passt nicht zur Anfrage", "reply does not match the request");
        first.detail = why + T(". Die folgenden Prüfungen suchen den Grund.", ". The following checks look for the reason.");
    } else {
        first.result = std::wstring(T("Antwort gestört: ", "reply garbled: ")) + mbus::FaultText(info.fault, de);
        first.detail = T("Es kommt eine Antwort, aber verstümmelt. Die folgenden Prüfungen suchen den Grund.",
                         "A reply comes, but mangled. The following checks look for the reason.");
    }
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
             "• Widerstand zwischen den Adern bei abgeklemmter Leitung (Zähler und Pegelwandler ab): Ein niedriger Wert bedeutet eine Verbindung "
             "zwischen den Adern\n"
             "• Polung: beim M-Bus egal – vertauschte Adern sind kein Fehler\n"
             "• Eine zweite Zentrale (Master) darf beim Test mit dem Micro-Master nicht angeschlossen sein",
             "What no software can measure – check with a meter:\n"
             "• Bus voltage at the terminals of the farthest meter while the central unit is connected: well above the minimum voltage in the "
             "meter's data sheet\n"
             "• Quiescent current of the branch: each meter usually loads the bus with one unit load (1.5 mA). Compare the total with the capacity of "
             "the level converter (data sheet of the central unit or the Micro-Master)\n"
             "• Line: length and cross-section. The longer the line and the more meters, the lower the baud rate should be\n"
             "• Resistance between the wires with the line disconnected (meters and level converter off): a low value means a connection between "
             "the wires\n"
             "• Polarity: does not matter on the M-Bus – swapped wires are not a fault\n"
             "• A second central unit (master) must not be connected while testing with the Micro-Master");
}

} // namespace diag
