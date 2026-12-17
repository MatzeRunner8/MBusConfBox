#pragma once
// MBusConfBox - USB-Seriell-Adapter erkennen und fehlende Treiber ueber Windows Update installieren
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace drivers {

// Bekannte USB-Seriell-Bausteine (in M-Bus-Pegelwandlern und Optokopf-Kabeln verbreitet)
struct Chip {
    uint16_t vid, pid;
    const wchar_t* name;
    const wchar_t* vendorUrl;   // Treiberseite des Herstellers oder nullptr
};
const Chip* FindChip(uint16_t vid, uint16_t pid);

struct Adapter {
    std::wstring instanceId;
    std::wstring name;                  // vom Geraet gemeldeter Name, sonst Name im Geraete-Manager
    std::wstring port;                  // "COM3" oder leer
    std::wstring driverProvider, driverVersion;
    std::vector<std::wstring> hardwareIds, compatibleIds;
    uint16_t vid = 0, pid = 0;
    const Chip* chip = nullptr;
    ULONG problem = 0;                  // Problemcode im Geraete-Manager (0 = keiner)
    bool hasProblem = false;
    bool isPort = false;                // Geraeteklasse "Anschluesse (COM & LPT)"

    bool NeedsDriver() const { return hasProblem && (problem == 28 || problem == 1 || problem == 18); }
    bool IsUsb() const { return vid != 0; }
    std::wstring UsbId() const;         // "10C4:EA60"
    std::vector<std::wstring> MatchIds() const;   // Hardware- und kompatible IDs fuer die Treibersuche
};

// Angeschlossene Seriell-Adapter: alle COM-Anschluesse (ohne Bluetooth) und USB-Geraete ohne Treiber,
// die nach Seriell-Adapter aussehen
std::vector<Adapter> Scan();

// Ergebnis einer Windows-Update-Suche oder -Installation
struct WuResult {
    enum Code { Ok = 0, NotFound = 1, Eula = 2, Failed = 3, Cancelled = 4 } code = Failed;
    std::wstring title;     // gefundenes bzw. installiertes Update
    HRESULT hr = S_OK;
    bool reboot = false;
};

// Sucht bei Windows Update einen (neueren) Treiber fuer eine der Hardware-IDs. Braucht keine
// Administratorrechte. Der aufrufende Thread muss COM initialisiert haben.
WuResult SearchDriver(const std::vector<std::wstring>& hardwareIds);

// Alle Treiber, die Windows Update fuer diesen PC anbietet (Titel, Hardware-ID) - fuer Tests
std::vector<std::pair<std::wstring, std::wstring>> ListOffered(HRESULT* hr = nullptr);

// Startet MBusConfBox mit Administratorrechten (Windows fragt nach), das den Treiber installiert,
// und wartet darauf. Blockiert bis zu einigen Minuten: nur aus einem Arbeits-Thread aufrufen.
WuResult InstallElevated(HWND owner, const std::vector<std::wstring>& hardwareIds);

// Einstieg fuer den Aufruf mit Administratorrechten: "--install-driver <ids> <ergebnisdatei>"
bool IsInstallCommand(int argc, wchar_t** argv);
int RunInstallCommand(int argc, wchar_t** argv);

} // namespace drivers
