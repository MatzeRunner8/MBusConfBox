#pragma once
// MBusConfBox - Schnittstellen: echte serielle Ports (Win32) und der eingebaute Zaehler-Simulator
#include <windows.h>
#include <cstdint>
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
};

struct PortInfo {
    std::wstring name;        // "COM3" oder "SIM"
    std::wstring label;       // "COM3 – USB-Serial (CH340)"
};

// Vorhandene COM-Ports (Registrierung + Geraete-Manager-Namen), numerisch sortiert
std::vector<PortInfo> Enumerate();

std::unique_ptr<Port> CreateSerial(const std::wstring& name);
std::unique_ptr<Port> CreateSimulator();

// Simulator: nachgestellte Fehlerbilder fuer die Fehlersuche (gilt fuer alle Simulator-Anschluesse der Sitzung)
enum class SimFault {
    None,           // alles in Ordnung
    Noise,          // Stoerimpulse auf der Leitung, ab und zu verfaelschte Antworten
    Short,          // Kurzschluss oder Ueberlast: Dauerpegel 0, kein Zaehler antwortet
    LongLine,       // lange Leitung: ab 4800 Baud gestoerte Antworten; Zaehler 1 steht auf 9600 Baud
    Slow,           // Zaehler 2 antwortet erst nach 250 ms
    WrongBaud,      // Zaehler 3 steht auf 300 Baud
    Loose,          // Wackelkontakt: Zaehler 4 antwortet nur manchmal
    Single,         // nur ein Zaehler angeschlossen (Primaeradresse 2)
    Count
};
void SetSimulatorFault(SimFault f);
SimFault SimulatorFault();

inline bool IsSimulator(const std::wstring& name) { return _wcsicmp(name.c_str(), L"SIM") == 0; }

} // namespace port
