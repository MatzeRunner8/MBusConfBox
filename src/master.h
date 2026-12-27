#pragma once
// MBusConfBox - M-Bus-Master: Telegramme senden, Antworten abwarten, wiederholen, Bus durchsuchen
//
// Zeitverhalten wie beim bewaehrten Vorbild: Antwortfrist = ((Laenge + 30) * 11000) / Baud + 1000 ms
// plus Zusatzwartezeit, Zeichenabstand = 110000 / Baud + 1000 ms, Echo des Pegelwandlers wird
// ausgeblendet, FCB wechselt nach jeder erfolgreichen Antwort (Lesen und Schreiben getrennt).
//
// Eine Antwort gilt nur, wenn sie zur Anfrage passt: bei Primaeradressen muss die Absenderadresse stimmen, nach einer
// Sekundaerauswahl die Kennung im Kopf. Geschrieben wird nur an ein eindeutiges Ziel (AddressForWrite).
#include <atomic>
#include <functional>
#include <string>
#include "mbus.h"
#include "port.h"

namespace mbus {

enum class Result { Ok, NoReply, Collision, Invalid, PortError, Cancelled,
                    Refused };      // nicht gesendet, z. B. weil das Schreibziel nicht eindeutig ist (Grund: Master::Why)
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
    Unexpected,     // gueltiges Telegramm, das nicht zur Anfrage passt, z. B. von einem anderen Zaehler (Grund: Master::Why)
    Low,            // statt einer Antwort nur Nullbytes: die Empfangsleitung stand auf Pegel 0
};
const wchar_t* FaultText(Fault f, bool de);

struct ExchangeInfo {
    Fault fault = Fault::None;
    double replyMs = -1;      // Antwortzeit des Zaehlers (ohne die eigene Sendedauer), -1 = keine Antwort
    DWORD uart = 0;           // CE_*-Fehlerflags der Schnittstelle
    bool second = false;      // zweites Geraet: nach der Antwort kam noch ein vollstaendiges Telegramm oder die naechste nannte eine andere Kennung
    bool blind = false;       // gesendet, ohne dass eine Antwort vorgesehen ist (Rundruf 255): nicht bestaetigt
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
    SecondaryAddress sec;             // bei Primaeradressen: Kennung, die dort antworten muss (alles FF = nicht pruefen)
    std::wstring Text() const;
};
// "5", "254", "12345678", "1234FFFF ABC 01 07" ... ; Fehlertext in err
bool ParseTarget(const std::wstring& s, Target& t, std::wstring& err, bool de);
// Warum an diese Adresse nie geschrieben wird (Platzhalter in der Kennnummer); leer = zulaessig
std::wstring NotWritable(const Target& t, bool de);

// Woran sich nicht feststellen laesst, ob nur ein Zaehler gemeint ist. Der Benutzer kann es wissen: Die Oberflaeche fragt nach und
// startet den Auftrag mit den bestaetigten Zweifeln (accept, verodert) noch einmal
enum Doubt : int {
    DOUBT_NONE = 0,
    DOUBT_TARGET = 1,       // an der Primaeradresse: keine Daten, oder erst nach gestoerten Antworten eine fehlerfreie
    DOUBT_BAUD = 2,         // mit der neuen Baudrate antwortet schon ein Geraet, ohne eine Kennung zu nennen
};

class Master {
public:
    using LogFn = std::function<void(LogKind, const std::wstring&)>;
    Master(port::Port& p, const Options& o, LogFn log, const std::atomic<bool>* cancel);

    bool Open(std::wstring& err);     // Port oeffnen (oder offenen weiterverwenden), Leitungen setzen, ggf. Optokopf wecken
    void Close();                     // schliesst nur, wenn Options::keepOpen nicht gesetzt ist

    Result SndNke(uint8_t a, int retries = -1);
    Result ReqUd2(uint8_t a, Frame& rsp, int retries = -1);
    // Wie ReqUd2, fuer Schluesse wie "dort antwortet genau ein Zaehler" (Suche, Schreiben, Fehlersuche): lauscht nach der Antwort so
    // lange weiter, wie ein zweiter Zaehler nach der Norm noch antworten darf, und endet sofort, wenn sich einer zeigt (Last().second).
    // Meldet der Anschluss keine Paritaetsfehler (viele Gateways, macOS), zwei Anfragen, deren Antworten zusammenpassen muessen
    Result ReqUd2Single(uint8_t a, Frame& rsp, int retries = -1);
    // Gestoerte oder fremde Antworten waehrend der letzten Anfrage, auch wenn danach eine Wiederholung gelang: Sie koennen von einem
    // zweiten Geraet stammen, das dann einmal schwieg
    int Trouble() const { return odd_; }
    Result SndUd(uint8_t a, uint8_t ci, const Bytes& data);
    Result Select(const SecondaryAddress& s, int retries = -1);
    Result Address(const Target& t, int retries = -1);   // sekundaer: auswaehlen; primaer: nichts zu tun
    // Wie Address, aber vor dem Schreiben: Genau ein Zaehler muss gemeint sein. Refused (Grund: Why), wenn die Adresse
    // mehrere meinen kann, keine fehlerfreie Antwort kommt oder ein anderer Zaehler antwortet als in t.sec verlangt.
    // Ohne Pruefung bleibt nur der Rundruf 255 (die Oberflaeche fragt vorher).
    // exact: Ziel fuer das Schreiben, mit der Kennung aus der Antwort. Koennte die Adresse mehr als diesen Zaehler erreichen (254,
    //   gestoerte Antworten davor), ist es seine vollstaendige Sekundaeradresse, sofern er auf sie hoert, sonst t. Das FCB beginnt neu:
    //   Das Schreiben muss das naechste Telegramm sein. Fehlt exact, wird nur geprueft; der Aufrufer schreibt dann selbst an t.
    // retries: Wiederholungen beim Nachsehen (-1 = mindestens 3)
    // accept: vom Benutzer bestaetigte Zweifel (Doubt)
    Result AddressForWrite(const Target& t, Target* exact = nullptr, int retries = -1, int accept = DOUBT_NONE);
    // Dasselbe vor einem Telegramm, das Byte fuer Byte feststeht: Antwortet unter a genau ein Zaehler? Fragt nur Daten ab, denn SND_NKE
    // und eine Auswahl setzten das FCB zurueck, das im Telegramm schon steht (fcb). Die letzte Abfrage traegt immer das andere FCB, sonst
    // hielte ein Zaehler, der sich nur eines fuer beide Richtungen merkt, das Telegramm fuer eine Wiederholung. Abgelehnt wird nur, wenn
    // mehrere Geraete nachgewiesen sind; alles andere ist ein Zweifel (Unsure), den der Benutzer ausraeumen kann.
    Result CheckRawTarget(uint8_t a, bool fcb, int accept = DOUBT_NONE);
    // Der Zweifel (Doubt), an dem der Auftrag zuletzt scheiterte; DOUBT_NONE = keiner, den der Benutzer ausraeumen koennte
    int Unsure() const { return unsure_; }
    uint8_t Addr(const Target& t) const { return t.secondary ? (uint8_t)ADDR_NETWORK : t.primary; }

    // Alle Telegramme lesen (FCB-Wechsel, solange "weitere folgen" gemeldet wird). Kuendigt der Zaehler nach
    // MAX_TELEGRAMS noch weitere an, steht das als Fehler im letzten Telegramm.
    static constexpr int MAX_TELEGRAMS = 16;
    Result ReadAll(const Target& t, bool nkeFirst, bool allTelegrams, std::vector<Telegram>& out);
    // Antwortet der Zaehler t mit der eingestellten Baudrate? Manche bestaetigen SND_NKE nicht, liefern aber Daten. Nennen die Daten
    // eine andere Kennung als t.sec, ist es ein anderer Zaehler: Invalid mit Fault::Unexpected
    Result Answers(const Target& t, int retries = -1);
    // Baudrate des Zaehlers aendern und danach selbst umschalten: AddressForWrite, BaudFree, SwitchBaud
    Result ChangeBaud(const Target& t, int newBaud, int accept = DOUBT_NONE);
    // Die Schritte einzeln, fuer den Vergleich der Baudraten; x stammt aus AddressForWrite.
    // BaudFree: Refused, wenn mit baud unter x schon ein anderer antwortet (danach waeren beide nicht mehr zu trennen, auch nicht beim
    //   Zurueckstellen) oder der Anschluss die Baudrate nicht kann. Zaehler, die die Baudrate selbst erkennen, antworten mit jeder;
    //   an der Kennung zeigt sich, dass es derselbe ist. Die Schnittstelle hat danach wieder die alte Baudrate.
    // SwitchBaud: Ok = der Zaehler antwortet mit newBaud. Sonst steht in Why, ob er bei der alten Baudrate geblieben oder ob es offen
    //   ist; die Schnittstelle hat dann wieder die alte. Ein Abbruch wirkt erst, wenn der Zustand geklaert ist.
    Result BaudFree(const Target& x, int baud, int accept = DOUBT_NONE);
    Result SwitchBaud(const Target& x, int newBaud);
    // Nur die eigene Schnittstelle umstellen (der Zaehler bleibt unveraendert). false: der Anschluss kann die Baudrate nicht oder ist
    // ausgefallen (PortAlive)
    bool SetBaud(int baud);
    bool PortAlive() const { return port_.Alive(); }                  // false: der Anschluss ist ausgefallen
    // Rohe Bytes senden und eine beliebige Antwort abwarten
    Result Raw(const Bytes& tx, bool expectReply, Frame& rx);

    // Ergebnis des letzten Telegrammwechsels (Fehlerart, Antwortzeit)
    const ExchangeInfo& Last() const { return last_; }
    // Grund in Worten: warum nicht gesendet oder eine Antwort verworfen wurde; sonst leer
    const std::wstring& Why() const { return why_; }
    // Auftrag ablehnen, ohne zu senden: Grund merken und protokollieren
    Result Refuse(const std::wstring& why, int doubt = DOUBT_NONE);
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
    // Passt die empfangene Antwort zur Anfrage? Sonst Grund in why
    using CheckFn = std::function<bool(const Frame& rx, std::wstring& why)>;
    Result Exchange(const Bytes& tx, bool expectReply, Frame& rx, int retries, const wchar_t* what, const CheckFn& check = nullptr);
    Result ReceiveOnce(const Bytes& tx, Frame& rx);
    void Drain();                     // warten, bis die Leitung ruhig ist
    bool IsAck(const Frame& f, std::wstring& why) const;
    bool IsDataFrom(uint8_t a, const Frame& f, std::wstring& why);
    Result Low(const Bytes& buf, DWORD fl);                  // statt einer Antwort nur Nullbytes: protokollieren, Fault::Low
    Result SendAck(uint8_t a, uint8_t ci, const Bytes& data, int retries);
    Result PrimaryForWrite(const Target& t, Target* exact, int retries, int accept);
    Result SecondaryForWrite(const Target& t, Target* exact, int retries, int accept);
    Result Steady(const SecondaryAddress& s);
    std::wstring NotSingle(const std::wstring& addr, Fault garbled) const;
    std::wstring LateReply(const std::wstring& addr, Fault garbled, bool deaf = false) const;
    bool Wakeup(std::wstring& err);
    bool OpenFresh(std::wstring& err);
    std::wstring Describe(const Bytes& b) const;

    port::Port& port_;
    Options opt_;
    LogFn log_;
    const std::atomic<bool>* cancel_;
    bool fcbReq_[256], fcbSnd_[256];  // naechstes FCB je Adresse, fuer REQ_UD2 und SND_UD getrennt
    SecondaryAddress sel_;            // zuletzt bestaetigte Auswahl (Adresse 253)
    bool haveSel_ = false, noIdLogged_ = false;
    bool echoSeen_ = false;
    ExchangeInfo last_;
    int odd_ = 0;                     // siehe Trouble
    Fault oddFault_ = Fault::None;
    bool single_ = false;             // ReqUd2Single laeuft
    int unsure_ = DOUBT_NONE;
    std::wstring why_;
    Counters ctr_;
    int ctrBaud_ = 0;
    bool ignoreCancel_ = false;
    LARGE_INTEGER txStart_{};
};

// Gefundenes Geraet bei der Bus-Suche
struct Found {
    bool viaSecondary = false, haveSec = false;
    bool ambiguous = false;           // es koennen mehrere Zaehler gemeint sein: kein Ziel zum Uebernehmen
    uint8_t primary = 0;
    SecondaryAddress sec;
    std::wstring note;
};
// Adresse eines Treffers fuer die Adresszeile; leer, wenn er nicht eindeutig ist
std::wstring FoundAddress(const Found& f);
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
// thorough: Antwortet niemand auf SND_NKE, alle Baudraten noch einmal mit einer Datenabfrage (manche Zaehler bestaetigen SND_NKE nicht).
Result FindBaud(Master& m, const Target& t, int& found, const ProgressFn& progress, int skip = 0, bool thorough = false);

} // namespace mbus
