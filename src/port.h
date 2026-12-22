#pragma once
// MBusConfBox - Schnittstellen: echte serielle Ports (Win32), Netzwerk-Gateways (TCP, RFC 2217) und der eingebaute Zaehler-Simulator
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace port {

enum class Parity { None, Even };

class Port {
public:
    virtual ~Port() = default;
    virtual bool Open(int baud, std::wstring& err) = 0;
    virtual void Close() = 0;
    virtual bool Configure(int baud, Parity parity, std::wstring& err) = 0;
    virtual bool Write(const uint8_t* p, size_t n, std::wstring& err) = 0;
    // Liest hoechstens n Bytes. Wartet hoechstens timeoutMs auf das erste Byte und gibt dann alles
    // zurueck, was schon da ist. 0 = nichts empfangen, -1 = Fehler.
    virtual int Read(uint8_t* p, size_t n, DWORD timeoutMs) = 0;
    virtual void Purge() = 0;
    virtual void SetLines(bool dtr, bool rts) = 0;
    // Paritaets-/Rahmen-/Ueberlauffehler seit dem letzten Aufruf (CE_RXPARITY, CE_FRAME, CE_OVERRUN, CE_RXOVER, CE_BREAK)
    virtual DWORD TakeErrorFlags() { return 0; }
    // dieselben Fehler als Text (leer = keine)
    std::wstring TakeErrors(bool de) { return ErrorText(TakeErrorFlags(), de); }
    static std::wstring ErrorText(DWORD flags, bool de);
    virtual int Baud() const = 0;
    virtual bool IsOpen() const = 0;
    // Antwortet der geoeffnete Anschluss noch? (USB-Adapter koennen sich beim Aufwachen neu anmelden)
    virtual bool Alive() { return IsOpen(); }
    // Simulator: kurze feste Wartezeit in ms statt der Zeitformel fuer echte Leitungen (0 = Formel)
    virtual DWORD FastTimeout() const { return 0; }
    // Netzwerk-Gateway: keine Wartezeit fuer die Busspannung, Antwortzeiten enthalten die Netzlaufzeit
    virtual bool IsNetwork() const { return false; }
    // Meldet der Anschluss Paritaetsfehler zuverlaessig? Viele Gateways nicht, macOS auch an USB-Adaptern nicht
    virtual bool SeesParity() const { return !IsNetwork(); }
    // Netzwerk-Gateway ohne RFC 2217: Baudrate und Paritaet stellt man im Gateway ein, nicht hier
    virtual bool FixedSettings() const { return false; }
    // Hinweis nach Open/Configure, z. B. fehlende Bestaetigung des Gateways (leer = keiner); jeder kommt nur einmal
    virtual std::wstring TakeNote() { return {}; }
};

struct PortInfo {
    std::wstring name;        // "COM3" oder "SIM"
    std::wstring label;       // "COM3 – USB-Serial (CH340)"
    std::wstring id;          // Geraet dahinter (Windows: Instanz-ID), leer = unbekannt
};

// Vorhandene COM-Ports (Registrierung + Geraete-Manager-Namen), numerisch sortiert
std::vector<PortInfo> Enumerate();

std::unique_ptr<Port> CreateSerial(const std::wstring& name);
std::unique_ptr<Port> CreateSimulator();

// Simulator: nachgestellte Fehlerbilder fuer die Fehlersuche (gilt fuer alle Simulator-Anschluesse der Sitzung)
enum class SimFault {
    None,           // alles in Ordnung
    Noise,          // Stoerimpulse auf der Leitung, ab und zu verfaelschte Antworten
    Short,          // Kurzschluss am Bus: Dauerpegel 0, kein Zaehler antwortet
    LongLine,       // lange Leitung: ab 4800 Baud gestoerte Antworten; Zaehler 1 steht auf 9600 Baud
    Slow,           // Zaehler 2 antwortet erst nach 250 ms
    WrongBaud,      // Zaehler 3 steht auf 300 Baud
    Loose,          // Wackelkontakt: Zaehler 4 antwortet nur manchmal
    Single,         // nur ein Zaehler angeschlossen (Primaeradresse 2)
    OtherMaster,    // eine andere Zentrale fragt den Bus reihum ab: deren Antworten kommen an, ohne dass gefragt wurde
    Count
};
void SetSimulatorFault(SimFault f);
SimFault SimulatorFault();

inline bool IsSimulator(const std::wstring& name) { return _wcsicmp(name.c_str(), L"SIM") == 0; }

// ------------------------------------------------------------------ Netzwerk-Gateways
// Name eines Gateways: "tcp://host:port" (transparenter TCP-Server) oder "rfc2217://host:port"
// (Telnet mit COM-Port-Steuerung: Baudrate, Paritaet und Leitungen stellt MBusConfBox selbst ein)
struct NetAddress {
    std::wstring host;
    int port = 0;
    bool rfc2217 = false;
};
bool ParseNetworkName(const std::wstring& name, NetAddress& a);
void SetLanguage(bool de);                                   // Sprache der Fehlertexte der Gateways
std::wstring NetworkName(const NetAddress& a);
inline bool IsNetwork(const std::wstring& name)
{
    NetAddress a;
    return ParseNetworkName(name, a);
}
std::unique_ptr<Port> CreateNetwork(const std::wstring& name);
// passender Anschluss zum Namen: "SIM", "tcp://…", "rfc2217://…" oder ein COM-Port
std::unique_ptr<Port> Create(const std::wstring& name);
// Verbindung pruefen: aufbauen, bei RFC 2217 aushandeln, wieder trennen. Ergebnis als Text.
// Unconfirmed: Verbindung und RFC 2217 stehen, das Gateway hat die Baudrate aber nicht bestaetigt.
enum class NetTest { Failed, Unconfirmed, Ok };
NetTest TestNetwork(const std::wstring& name, int baud, std::wstring& text, bool de);

// Stellt einen Anschluss (z. B. den Simulator) als TCP-Server bereit, wie ein Netzwerk-Gateway.
// Fuer den Selbsttest und "mbuscli serve"; lauscht nur auf 127.0.0.1, ausser any = true.
class Bridge {
public:
    ~Bridge();
    bool Start(int tcpPort, bool rfc2217, bool any, std::function<std::unique_ptr<Port>()> make, std::wstring& err);
    void Stop();
    int LocalPort() const { return port_; }
    int Clients() const { return clients_; }
    // Selbsttest, RFC 2217: Gateway ohne Bestaetigungen bzw. eines, das nur diese Baudrate kann (0 = alle)
    void Emulate(bool noAck, int onlyBaud) { noAck_ = noAck, onlyBaud_ = onlyBaud; }

private:
    static DWORD WINAPI Run(void* p);
    void Serve(uintptr_t s);
    uintptr_t listen_ = ~(uintptr_t)0;
    HANDLE thread_ = nullptr;
    volatile bool stop_ = false, noAck_ = false;
    volatile int onlyBaud_ = 0;
    bool rfc_ = false;
    int port_ = 0;
    volatile int clients_ = 0;
    std::function<std::unique_ptr<Port>()> make_;
};

} // namespace port
