#pragma once
// MBusConfBox - M-Bus-Master: Telegramme senden, Antworten abwarten, wiederholen, Bus durchsuchen
//
// Zeitverhalten wie beim bewaehrten Vorbild: Antwortfrist = ((Laenge + 30) * 11000) / Baud + 1000 ms
// plus Zusatzwartezeit, Zeichenabstand = 110000 / Baud + 1000 ms, Echo des Pegelwandlers wird
// ausgeblendet, FCB wechselt nach jeder erfolgreichen Antwort.
#include <atomic>
#include <functional>
#include <string>
#include "mbus.h"
#include "port.h"

namespace mbus {

enum class Result { Ok, NoReply, Collision, Invalid, PortError, Cancelled };
const wchar_t* ResultText(Result r, bool de);

// Was beim letzten Telegrammwechsel schiefging (fuer die Fehlersuche)
enum class Fault {
    None,
    NoReply,        // nichts empfangen
    Uart,           // Paritaets-, Rahmen- oder Ueberlauffehler der Schnittstelle
    Checksum,       // Pruefsumme falsch
    Garbled,        // kein Startzeichen, Kopf oder Stoppzeichen falsch
    Incomplete,     // Antwort brach ab
    Extra,          // weitere Zeichen nach dem Telegramm (zweites Geraet oder Stoerung; Beweis: ExchangeInfo::second)
    Unexpected,     // gueltiges, aber unerwartetes Telegramm
    Low,            // statt einer Antwort nur Nullbytes: die Empfangsleitung stand auf Pegel 0
};
const wchar_t* FaultText(Fault f, bool de);

struct ExchangeInfo {
    Fault fault = Fault::None;
    double replyMs = -1;      // Antwortzeit des Zaehlers (ohne die eigene Sendedauer), -1 = keine Antwort
    DWORD uart = 0;           // CE_*-Fehlerflags der Schnittstelle
    bool second = false;      // nach der Antwort kam ein zweites vollstaendiges Telegramm (zweites Geraet)
};

// Antwortquote und Antwortzeit aller Versuche seit ResetCounters (Wiederholungen zaehlen einzeln)
struct Counters {
    int attempts = 0, ok = 0, replyN = 0;
    double replySum = 0, replyMax = 0;
};

// Spaeteste Antwort, die die Norm erlaubt: 330 Bitzeiten + 50 ms
inline double ReplyLimitMs(int baud) { return 330000.0 / (baud > 0 ? baud : 2400) + 50.0; }

enum class LogKind { Info, Tx, Rx, Warn, Error };

struct Options {
    int baud = 2400;
    int retries = 3;
    int extraTimeoutMs = 0;
    bool opto = false;        // ZVEI-Optokopf: vor dem ersten Telegramm 0x55-Weckfolge (8N1)
    bool mdk = false;         // induktiver Kopf (MDK/Sensus): RTS aus
    bool de = true;
    bool keepOpen = false;    // Anschluss nach dem Auftrag offen lassen (Oberflaeche: Busspannung bleibt an)
    int settleMs = 2500;      // nach dem Oeffnen eines echten Anschlusses warten, bis die Busspannung steht
};

// Zieladresse: primaer (0..250, 254 Test, 255 Rundruf) oder sekundaer (Auswahl, dann 253)
struct Target {
    bool secondary = false;
    uint8_t primary = 0;
    SecondaryAddress sec;
    std::wstring Text() const;
};
// "5", "254", "12345678", "1234FFFF ABC 01 07" ... ; Fehlertext in err
bool ParseTarget(const std::wstring& s, Target& t, std::wstring& err, bool de);

class Master {
public:
    using LogFn = std::function<void(LogKind, const std::wstring&)>;
    Master(port::Port& p, const Options& o, LogFn log, const std::atomic<bool>* cancel);

    bool Open(std::wstring& err);     // Port oeffnen (oder offenen weiterverwenden), Leitungen setzen, ggf. Optokopf wecken
    void Close();                     // schliesst nur, wenn Options::keepOpen nicht gesetzt ist

    Result SndNke(uint8_t a, int retries = -1);
    Result ReqUd2(uint8_t a, Frame& rsp, int retries = -1);
    Result SndUd(uint8_t a, uint8_t ci, const Bytes& data);
    Result Select(const SecondaryAddress& s, int retries = -1);
    Result Address(const Target& t);  // sekundaer: auswaehlen; primaer: nichts zu tun
    uint8_t Addr(const Target& t) const { return t.secondary ? (uint8_t)ADDR_NETWORK : t.primary; }

    // Alle Telegramme lesen (FCB-Wechsel, solange "weitere folgen" gemeldet wird)
    Result ReadAll(const Target& t, bool nkeFirst, bool allTelegrams, std::vector<Telegram>& out);
    // Baudrate des Zaehlers aendern und danach selbst umschalten
    Result ChangeBaud(const Target& t, int newBaud);
    // Nur die eigene Schnittstelle umstellen (der Zaehler bleibt unveraendert)
    bool SetBaud(int baud);
    // Rohe Bytes senden und eine beliebige Antwort abwarten
    Result Raw(const Bytes& tx, bool expectReply, Frame& rx);

    // Ergebnis des letzten Telegrammwechsels (Fehlerart, Antwortzeit)
    const ExchangeInfo& Last() const { return last_; }
    // Zaehler fuer die Statistik; baud != 0: nur Versuche mit dieser Baudrate zaehlen
    void ResetCounters(int baud = 0) { ctr_ = {}; ctrBaud_ = baud; }
    const Counters& GetCounters() const { return ctr_; }
    // Ohne zu senden lauschen (Leitungstest): wartet hoechstens timeoutMs, sammelt die Fehlerflags
    int Listen(uint8_t* buf, size_t n, DWORD timeoutMs, DWORD& uartFlags);
    bool Simulated() const { return port_.FastTimeout() != 0; }
    // transparentes Netzwerk-Gateway: Baudrate und Paritaet stellt man im Gateway ein, hier nicht umstellbar
    bool FixedBaud() const { return port_.FixedSettings(); }

    int Baud() const { return opt_.baud; }
    int Retries() const { return opt_.retries; }
    bool De() const { return opt_.de; }
    void Log(LogKind k, const std::wstring& s) const { if (log_) log_(k, s); }
    bool Cancelled() const { return !ignoreCancel_ && cancel_ && cancel_->load(); }
    // Abbruch voruebergehend ueberhoeren, z. B. um einen umgestellten Zaehler zurueckzustellen
    void SetIgnoreCancel(bool on) { ignoreCancel_ = on; }

private:
    Result Exchange(const Bytes& tx, bool expectReply, Frame& rx, int retries, const wchar_t* what);
    Result ReceiveOnce(const Bytes& tx, Frame& rx);
    Result Low(const Bytes& buf, DWORD fl);                  // statt einer Antwort nur Nullbytes: protokollieren, Fault::Low
    Result SendAck(uint8_t a, uint8_t ci, const Bytes& data, int retries);
    bool Wakeup(std::wstring& err);
    void Unexpected();                // gueltige Antwort, aber nicht die erwartete: als Fehler zaehlen
    bool OpenFresh(std::wstring& err);
    std::wstring Describe(const Bytes& b) const;

    port::Port& port_;
    Options opt_;
    LogFn log_;
    const std::atomic<bool>* cancel_;
    bool fcb_[256];
    bool echoSeen_ = false;
    ExchangeInfo last_;
    Counters ctr_;
    int ctrBaud_ = 0;
    bool lastCounted_ = false;
    bool ignoreCancel_ = false;
    LARGE_INTEGER txStart_{};
};

// Gefundenes Geraet bei der Bus-Suche
struct Found {
    bool viaSecondary = false, haveSec = false;
    uint8_t primary = 0;
    SecondaryAddress sec;
    std::wstring note;
};
using FoundFn = std::function<void(const Found&)>;
using ProgressFn = std::function<void(int pos, int max, const std::wstring& text)>;

// Primaeradressen from..to mit SND_NKE abfragen (optional danach Kopf lesen)
Result ScanPrimary(Master& m, int from, int to, bool readInfo, const FoundFn& found, const ProgressFn& progress);
// Platzhaltersuche ueber die Kennnummer (mask z. B. "FFFFFFFF"), filter liefert Hersteller/Version/Medium
Result ScanSecondary(Master& m, const std::wstring& mask, const SecondaryAddress& filter, const FoundFn& found, const ProgressFn& progress);

// Reihenfolge der Baudraten-Suche: die ueblichen zuerst
extern const int kBaudSearchOrder[8];
// Baudrate suchen, mit der der Zaehler an t antwortet (primaer: SND_NKE, sekundaer: Auswahl). Ok = gefunden,
// die Schnittstelle steht dann auf found. NoReply = keine Antwort, die alte Baudrate gilt wieder.
// skip: diese Baudrate nicht noch einmal probieren (0 = alle).
Result FindBaud(Master& m, const Target& t, int& found, const ProgressFn& progress, int skip = 0);

} // namespace mbus
