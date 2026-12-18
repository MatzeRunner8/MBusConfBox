#pragma once
// MBusConfBox - Fehlersuche am M-Bus: Leitungstest, Verbindungsqualitaet, Baudraten am Bus und ein Assistent
// fuer "die Zentrale findet den Zaehler nicht". Alles laeuft im Auftrags-Thread mit einem offenen Master.
#include <functional>
#include <string>
#include <vector>
#include "master.h"

namespace diag {

enum class Level { Info, Ok, Warn, Error };

// Abhilfe, die die Oberflaeche per Knopf anbietet
enum class Fix {
    None,
    MeterBaud,      // Zaehler target (antwortet mit from Baud) auf baud umstellen
    PrimaryAddr,    // Zaehler an Primaeradresse from (antwortet mit baud) bekommt die Primaeradresse value
    UseAddress,     // text oben als Adresse eintragen und in die Zwischenablage kopieren
    UseBaud,        // oben baud einstellen
    ScanPrimary,    // Bus mit baud nach Primaeradressen durchsuchen
    ScanSecondary,  // Bus mit baud nach Sekundaeradressen durchsuchen
};

struct Finding {
    Level level = Level::Info;
    std::wstring check;       // was geprueft wurde
    std::wstring result;      // Ergebnis in einer Zeile
    std::wstring detail;      // Erklaerung und was zu tun ist
    Fix fix = Fix::None;
    mbus::Target target;
    int baud = 0, from = 0, value = 0;
    std::wstring text;
};
using FindingFn = std::function<void(const Finding&)>;

const wchar_t* LevelText(Level l, bool de);
std::wstring FixText(const Finding& f, bool de);           // Beschriftung des Abhilfe-Knopfs, leer = keiner
std::wstring AddressText(const mbus::SecondaryAddress& s); // "12345678 REL 01 07" (wie die Adresszeile)

// ---- Leitungstest: lauschen, ohne zu senden
struct LineStats {
    DWORD ms = 0;
    int baud = 0;                                           // gelauscht mit dieser Baudrate
    int bytes = 0, zeros = 0, bursts = 0;
    int parity = 0, framing = 0, overrun = 0, breaks = 0;   // Leseabschnitte mit diesem Fehler
    DWORD longestMs = 0;                                    // laengste zusammenhaengende Stoerung
    DWORD lowMs = 0, longestLowMs = 0;                      // Zeit mit Pegel 0 (Break oder Nullbytes): zusammen und am Stueck
    bool lowAtEnd = false;                                  // beim Ende des Lauschens noch Pegel 0
    int requests = 0, replies = 0, frameBytes = 0;          // vollstaendige Telegramme mit stimmender Pruefsumme (Master / Zaehler)
    std::wstring firstFrame;                                // das erste davon (hex, gekuerzt)
};
// Quiet: nichts empfangen. Low: ueberwiegend Pegel 0. Traffic: vollstaendige Telegramme, obwohl niemand gefragt hat.
// Noise: sonstige Zeichen ohne Anfrage.
enum class LineVerdict { Quiet, Noise, Traffic, Low };
mbus::Result LineTest(mbus::Master& m, DWORD ms, LineStats& st, const mbus::ProgressFn& progress);
LineVerdict Judge(const LineStats& st);
Finding LineFinding(const LineStats& st, bool de);
// Sucht in empfangenen Zeichen vollstaendige Telegramme und zaehlt sie in st (Teil des Leitungstests)
void CountFrames(const uint8_t* p, size_t n, LineStats& st);

// ---- Verbindungsqualitaet: count Abfragen (REQ_UD2) ohne Wiederholung
struct Quality {
    int baud = 0, tries = 0, ok = 0, more = 0;
    int fault[(int)mbus::Fault::Low + 1] = {};              // Anzahl je mbus::Fault
    int second = 0;                                         // Antworten, nach denen ein zweites vollstaendiges Telegramm kam
    int replyN = 0;
    double replyMin = 0, replyMax = 0, replySum = 0;
    bool unsupported = false;                               // Vergleich: Zaehler liess sich nicht umstellen
};
mbus::Result QualityTest(mbus::Master& m, const mbus::Target& t, int count, Quality& q, const mbus::ProgressFn& progress);
Finding QualityFinding(const mbus::Target& t, const Quality& q, bool de);
// Vergleich mit 300, 2400 und 9600 Baud: stellt den Zaehler voruebergehend um und am Ende zurueck
mbus::Result QualityCompare(mbus::Master& m, const mbus::Target& t, int count, const FindingFn& add, const mbus::ProgressFn& progress);

// ---- Welche Baudraten am Bus vorkommen (Testadresse 254, dann Sekundaer-Platzhalter)
struct BaudSeen {
    int baud = 0;
    bool answered = false, garbled = false;
    bool low = false;                                       // statt einer Antwort nur Nullbytes (Pegel 0)
};
mbus::Result BaudPresence(mbus::Master& m, std::vector<BaudSeen>& out, const mbus::ProgressFn& progress);
Finding PresenceFinding(const std::vector<BaudSeen>& seen, int askBaud, bool de);

// ---- Assistent: t so abfragen, wie die Zentrale fragt (baud), und bei Fehlern die Ursache suchen
mbus::Result Assistant(mbus::Master& m, const mbus::Target& t, int baud, const FindingFn& add, const mbus::ProgressFn& progress);

// Messungen von Hand, die keine Software ersetzt (fuer den Diagnosebericht)
std::wstring MeasureHints(bool de);

} // namespace diag
