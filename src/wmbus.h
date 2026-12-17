#pragma once
// MBusConfBox - Funk-M-Bus (wM-Bus nach EN 13757-4, OMS): Telegramme pruefen, entschluesseln und auswerten,
// Empfang ueber USB-Funksticks (IMST iM871A, Amber AMB8465, CUL mit culfw) und ein Funk-Simulator.
//
// Aufbau eines Funktelegramms: L C M(2) A(6) [ELL] [AFL] TPL Daten
//   ELL (CI 8C-8F): erweiterte Sicherungsschicht, bei Kamstrup u. a. mit AES-CTR verschluesselt
//   AFL (CI 90):    Authentifizierung und Nachrichtenzaehler (fuer Sicherheitsmodus 7)
//   TPL (CI 72/7A/78/79): Kopf mit Zugriffsnummer, Status und Konfigurationswort (Sicherheitsmodus 5/7)
// Die Datensaetze sind dieselben wie beim drahtgebundenen M-Bus (mbus::DecodeResponse).
#include <windows.h>
#include <map>
#include <memory>
#include "aes.h"
#include "mbus.h"
#include "port.h"

namespace wmbus {

using mbus::Bytes;

uint16_t Crc16(const uint8_t* p, size_t n);            // CRC der Funk-Sicherungsschicht (EN 13757, Polynom 0x3D65)

// Blockpruefsummen der Sicherungsschicht entfernen. Erkennt Format A (T-/S-Modus), Format B (C-Modus)
// und Telegramme ohne Pruefsummen (so liefern sie die meisten USB-Sticks). false = Pruefsumme falsch.
enum class Crc { None, FormatA, FormatB };
bool StripCrc(Bytes& frame, Crc& kind);
Bytes AddCrcA(const Bytes& frame);                     // fuer den Simulator: Pruefsummen einfuegen
Bytes AddCrcB(const Bytes& frame);

enum class Crypt { None, Decrypted, NoKey, WrongKey, Unsupported };

struct Info {
    bool ok = false;                // Sicherungsschicht lesbar
    uint8_t c = 0;
    uint16_t man = 0;               // Hersteller und Adresse aus der Sicherungsschicht
    uint8_t id[4]{}, version = 0, type = 0;
    std::wstring idText;            // Kennnummer, 8 Ziffern
    bool ell = false, afl = false, compact = false;
    int mode = 0;                   // Sicherheitsmodus der TPL (0 offen, 5, 7 ...), -1 = AES-CTR der ELL
    int encBytes = 0;
    uint8_t access = 0, status = 0;
    Crypt crypt = Crypt::None;
    std::wstring layers;            // z. B. "ELL, TPL kompakt"
    std::wstring note;              // Hinweis (Fehler, nicht unterstuetzter Aufbau)
    bool decoded = false;           // tele enthaelt die Datensaetze
    mbus::Telegram tele;
    Bytes app;                      // Anwendungsdaten (nach dem Entschluesseln)
};

// Merkt sich die Datensatz-Formate der vollstaendigen Telegramme, um Kompakttelegramme (CI 79) zu lesen
class Decoder {
public:
    // frame: L-Feld zuerst, ohne Blockpruefsummen; key = nullptr: kein Schluessel bekannt
    Info Decode(const Bytes& frame, const aes::Key* key, bool de);
    void Forget() { formats_.clear(); }

private:
    std::map<uint16_t, Bytes> formats_;
};

std::wstring CryptText(Crypt c, bool de);
std::wstring ModeText(const Info& i, bool de);          // "AES-CBC (Modus 5)" ...
std::wstring CFieldText(uint8_t c, bool de);

// Schluesselliste (CSV neben der EXE, UTF-8, Semikolon): Kennnummer;Hersteller;Schluessel;Name
struct KeyEntry {
    std::wstring id, man, key, name;
};
bool LoadKeys(const std::wstring& path, std::vector<KeyEntry>& out);
bool SaveKeys(const std::wstring& path, const std::vector<KeyEntry>& keys);
// passender Eintrag (Kennnummer gleich, Hersteller gleich oder leer)
const KeyEntry* FindKey(const std::vector<KeyEntry>& keys, const std::wstring& id, const std::wstring& man);

// ------------------------------------------------------------------ USB-Funksticks
enum class StickType { IM871A, AMB8465, CUL, Count };
enum class LinkMode { C1T1, T1, C1, S1, Count };
std::wstring StickName(StickType t);
std::wstring LinkModeName(LinkMode m, bool de);
int StickBaud(StickType t);                 // 57600 / 9600 / 38400 (8N1)

struct Received {
    Bytes frame;                            // L zuerst, ohne Blockpruefsummen
    bool haveRssi = false;
    int rssi = 0;                           // dBm
};

class Stick {
public:
    virtual ~Stick() = default;
    // Empfang einstellen; der Anschluss ist schon offen (StickBaud, 8N1). info: was der Stick meldet
    virtual bool Start(LinkMode m, std::wstring& info, std::wstring& err) = 0;
    // wartet hoechstens ms auf Telegramme; false = Anschluss weg
    virtual bool Poll(std::vector<Received>& out, DWORD ms) = 0;
};
std::unique_ptr<Stick> CreateStick(StickType t, port::Port& p, bool de);

// Funk-Simulator: verhaelt sich am Anschluss wie der gewaehlte Stick und empfaengt Beispieltelegramme
std::unique_ptr<port::Port> CreateRadioSimulator(StickType t, DWORD intervalMs = 1500);
struct SimMeter {
    const wchar_t* id;
    const wchar_t* man;
    const wchar_t* key;                     // leer = unverschluesselt
    const wchar_t* what;                    // Beschreibung
};
const std::vector<SimMeter>& SimMeters();
// alle Telegramme des Simulators (L zuerst, ohne Pruefsummen), in der Reihenfolge, in der er sie sendet
std::vector<Bytes> SimTelegrams();

} // namespace wmbus
