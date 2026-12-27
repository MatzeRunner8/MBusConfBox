#pragma once
// MBusConfBox - M-Bus Protokoll nach EN 13757-2 (Sicherungsschicht) und EN 13757-3 (Anwendungsschicht)
//
// Reine Daten-Funktionen ohne Ein-/Ausgabe: Telegramme bauen, Telegramme aus einem Bytestrom
// herausloesen und pruefen, Antworttelegramme (RSP_UD) in lesbare Datensaetze uebersetzen.
#include <cstdint>
#include <string>
#include <vector>

namespace mbus {

using Bytes = std::vector<uint8_t>;

// ------------------------------------------------------------------ Sicherungsschicht
enum : uint8_t {
    ACK = 0xE5,
    C_SND_NKE = 0x40,
    C_SND_UD = 0x53,       // mit FCB = 0x73
    C_REQ_UD2 = 0x5B,      // mit FCB = 0x7B
    C_REQ_UD1 = 0x5A,      // mit FCB = 0x7A
    C_RSP_UD = 0x08,       // Bits ACD/DFC koennen gesetzt sein (0x08, 0x18, 0x28, 0x38)
    ADDR_UNCONFIGURED = 0,
    ADDR_NETWORK = 253,    // Sekundaeradressierung (nach Auswahl mit CI 0x52)
    ADDR_TEST = 254,       // Rundruf mit Antwort (nur ein Geraet am Bus!)
    ADDR_BROADCAST = 255,  // Rundruf ohne Antwort
    CI_DATA_SEND = 0x51,
    CI_SELECT = 0x52,
    CI_SELECT_MSB = 0x56,  // Auswahl im Modus 2
    CI_APP_RESET = 0x50,
    CI_SYNC = 0x5C,
    CI_RSP_VAR = 0x72,     // variable Datenstruktur, LSB zuerst
    CI_RSP_FIX = 0x73,     // feste Datenstruktur, LSB zuerst
    CI_RSP_VAR_MSB = 0x76,
    CI_RSP_FIX_MSB = 0x77,
    CI_RSP_VAR_NOHDR = 0x78,
    CI_RSP_VAR_SHORT = 0x7A,
    CI_BAUD_300 = 0xB8,    // 0xB8..0xBF = 300..38400 Baud
};

enum class FrameType { None, Ack, Short, Control, Long };

struct Frame {
    FrameType type = FrameType::None;
    uint8_t c = 0, a = 0, ci = 0;
    Bytes data;           // Nutzdaten nach dem CI-Feld (nur Long)
    Bytes raw;            // komplettes Telegramm
};

Bytes MakeShort(uint8_t c, uint8_t a);
// ohne Daten = Control-Frame. Das Laengenfeld ist ein Byte: hoechstens 252 Datenbytes, sonst leeres Ergebnis
constexpr size_t MAX_DATA = 252;
Bytes MakeLong(uint8_t c, uint8_t a, uint8_t ci, const Bytes& data);

enum class Parse { NeedMore, Ok, Bad };
// Sucht am Anfang von p ein vollstaendiges Telegramm. Bei Ok/Bad steht in used, wie viele Bytes
// verbraucht wurden; err beschreibt den Fehler (Pruefsumme, Laenge, Stoppzeichen).
Parse ParseFrame(const uint8_t* p, size_t n, Frame& f, size_t& used, std::wstring& err);

// Telegramm eines Masters, das einen Zaehler aendern kann: Befehl mit CI-Feld, ausser der Auswahl (sie betrifft nur die Adressierung)
bool CanChange(const Frame& f);
// Alle gueltigen Telegramme in rohen Bytes; Weckzeichen davor stoeren nicht
std::vector<Frame> FramesIn(const Bytes& tx);

// Baudraten-CI fuer 300..38400, 0 = nicht unterstuetzt
uint8_t BaudCI(int baud);
int CIToBaud(uint8_t ci);

// ------------------------------------------------------------------ Kennungen
std::wstring ManufacturerString(uint16_t code);           // 3 Buchstaben, z. B. "REL"
bool ManufacturerCode(const std::wstring& s, uint16_t& code);
// fixed: aus der festen Datenstruktur. Sie nennt bei Waerme keine Einbaustelle, und im Statusbyte bedeuten die Bits 0 und 1 etwas anderes
std::wstring MediumName(uint8_t medium, bool de, bool fixed = false);
std::wstring StatusText(uint8_t status, bool de, bool fixed = false);
std::wstring BcdId(const uint8_t* p);                     // 4 Byte BCD (LSB zuerst) -> 8 Ziffern
bool ParseBcdId(const std::wstring& s, uint8_t out[4], bool allowWildcard); // "12345678" oder mit 'F'

// Sekundaeradresse ID(4 BCD) + Hersteller(2) + Version(1) + Medium(1) = 8 Byte, LSB zuerst
struct SecondaryAddress {
    uint8_t id[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
    uint16_t man = 0xFFFF;
    uint8_t version = 0xFF, medium = 0xFF;
    Bytes Encode() const;
    std::wstring Text() const;                            // "12345678 REL v01 Wasser" ...
};
std::wstring AddressText(const SecondaryAddress& s);      // "12345678 REL 01 07" (wie die Adresszeile), * = beliebig
bool HasWildcard(const uint8_t id[4]);                    // Kennnummer mit F-Stellen: kann mehrere Zaehler meinen
// Kennung aus dem Kopf einer Antwort; false = kein Kopf mit Kennnummer. Die feste Datenstruktur nennt nur die
// Kennnummer, Hersteller, Version und Medium bleiben dann FF (unbekannt).
bool AddressFromResponse(const Frame& f, SecondaryAddress& s);
// Passt eine gelesene Kennung zur Auswahl? F-Stellen sowie FFFF/FF gelten auf beiden Seiten als beliebig bzw. unbekannt
bool Matches(const SecondaryAddress& select, const SecondaryAddress& have);

// ------------------------------------------------------------------ Anwendungsschicht
struct Header {
    bool present = false, fixed = false;
    uint8_t id[4]{};
    std::wstring idText;
    uint16_t man = 0;
    uint8_t version = 0, medium = 0, access = 0, status = 0;
    uint16_t signature = 0;
};

struct Record {
    Bytes dib, vib, data;     // Rohbytes
    int function = 0;         // 0 Momentan, 1 Maximum, 2 Minimum, 3 Fehlerwert
    uint64_t storage = 0;
    unsigned tariff = 0, subunit = 0;
    std::wstring name;        // Groesse, z. B. "Energie"
    std::wstring unit;        // z. B. "kWh"
    std::wstring value;       // fertig formatierter Wert
    std::wstring note;        // Zusatz aus VIFE (z. B. "pro Stunde")
    bool numeric = false;
    bool unreadable = false;  // Zahl mit ungueltigen BCD-Ziffern: value zeigt die Rohziffern
    uint8_t fixedUnit = 0xFF; // feste Datenstruktur: Einheitencode 00 bis 3F (dib und vib sind dann leer), sonst FF
    double number = 0;        // Wert in "unit" (nur wenn numeric)
};

struct Telegram {
    Header h;
    uint8_t address = 0;       // A-Feld der Antwort (Primaeradresse des Geraets)
    std::vector<Record> records;
    bool moreFollows = false;  // DIF 0x1F
    Bytes manufacturerData;    // nach DIF 0x0F / 0x1F
    std::wstring error;        // leer = in Ordnung
};

// Antwort (RSP_UD) entschluesseln. Fehler stehen in t.error, bereits gelesene Saetze bleiben erhalten.
bool DecodeResponse(const Frame& f, Telegram& t, bool de);

std::wstring FunctionName(int f, bool de);
std::wstring HexString(const uint8_t* p, size_t n);
inline std::wstring HexString(const Bytes& b) { return HexString(b.data(), b.size()); }
bool ParseHex(const std::wstring& s, Bytes& out);
// Ganze Zahl von 0 bis max aus einem Eingabefeld (Leerzeichen aussen erlaubt); false bei anderen Zeichen und bei Ueberlauf
bool ParseUInt(const std::wstring& s, unsigned long long& v, unsigned long long max);

// Datentyp-Aufbau (DIF/VIF) eines Schreib-Datensatzes; fuer die Standard-Schreibbefehle
Bytes CmdSetPrimary(uint8_t newAddr);                    // DIF 01 VIF 7A
Bytes CmdSetId(const uint8_t id[4]);                     // DIF 0C VIF 79
Bytes CmdSetSecondary(const SecondaryAddress& s);         // DIF 07 VIF 79 (ID+Hersteller+Version+Medium)

} // namespace mbus
