// MBusConfBox - serielle Schnittstelle (Win32)
#include "port.h"
#include <initguid.h>
#include <setupapi.h>
#include <devguid.h>
#include <devpkey.h>
#include <algorithm>
#include <cwchar>

namespace port {

namespace {

bool ContainsNoCase(std::wstring a, std::wstring b)
{
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.find(b) != std::wstring::npos;
}

std::wstring SysError(DWORD e)
{
    wchar_t* m = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, (LPWSTR)&m, 0, nullptr);
    std::wstring s = m ? m : L"";
    if (m) LocalFree(m);
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ')) s.pop_back();
    wchar_t n[32];
    swprintf_s(n, L" (%lu)", e);
    return s + n;
}

int PortNumber(const std::wstring& s)
{
    size_t i = 0;
    while (i < s.size() && !iswdigit(s[i])) ++i;
    return i < s.size() ? _wtoi(s.c_str() + i) : 0;
}

class Serial : public Port {
public:
    explicit Serial(std::wstring name) : name_(std::move(name)) {}
    ~Serial() override { Close(); }

    bool Open(int baud, std::wstring& err) override
    {
        Close();
        std::wstring path = L"\\\\.\\" + name_;
        // USB-Adapter (z. B. CP210x) melden sich nach dem Energiesparmodus beim Oeffnen manchmal komplett neu
        // an; dann ist der Anschluss ein bis zwei Sekunden lang "nicht vorhanden". So lange erneut versuchen.
        const DWORD start = GetTickCount();
        for (;;) {
            h_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h_ != INVALID_HANDLE_VALUE) break;
            DWORD e = GetLastError();
            bool transient = e == ERROR_NO_SUCH_DEVICE || e == ERROR_FILE_NOT_FOUND || e == ERROR_GEN_FAILURE ||
                             e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_NOT_READY || e == ERROR_BAD_COMMAND;
            if (!transient || GetTickCount() - start > 6000) {
                err = name_ + L": " + SysError(e);
                return false;
            }
            Sleep(250);
        }
        SetupComm(h_, 4096, 4096);
        if (!Configure(baud, Parity::Even, err)) {
            Close();
            return false;
        }
        Purge();
        return true;
    }

    void Close() override
    {
        if (h_ != INVALID_HANDLE_VALUE) {
            CloseHandle(h_);
            h_ = INVALID_HANDLE_VALUE;
        }
    }

    bool Configure(int baud, Parity parity, std::wstring& err) override
    {
        DCB d{ sizeof d };
        if (!GetCommState(h_, &d)) {
            err = SysError(GetLastError());
            return false;
        }
        d.BaudRate = (DWORD)baud;
        d.ByteSize = 8;
        d.Parity = parity == Parity::Even ? EVENPARITY : NOPARITY;
        d.StopBits = ONESTOPBIT;
        d.fBinary = TRUE;
        d.fParity = parity == Parity::Even;
        d.fOutxCtsFlow = FALSE;
        d.fOutxDsrFlow = FALSE;
        d.fDtrControl = dtr_ ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
        d.fRtsControl = rts_ ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
        d.fDsrSensitivity = FALSE;
        d.fTXContinueOnXoff = TRUE;
        d.fOutX = FALSE;
        d.fInX = FALSE;
        d.fErrorChar = FALSE;
        d.fNull = FALSE;
        d.fAbortOnError = FALSE;
        if (!SetCommState(h_, &d)) {
            err = SysError(GetLastError());
            return false;
        }
        baud_ = baud;
        return true;
    }

    bool Write(const uint8_t* p, size_t n, std::wstring& err) override
    {
        COMMTIMEOUTS t{};
        t.ReadIntervalTimeout = MAXDWORD;
        t.WriteTotalTimeoutConstant = 2000 + (DWORD)(n * 11000 / std::max(baud_, 300));
        SetCommTimeouts(h_, &t);
        DWORD done = 0;
        if (!WriteFile(h_, p, (DWORD)n, &done, nullptr)) {
            err = SysError(GetLastError());
            return false;
        }
        if (done != n) {
            err = L"write timeout";
            return false;
        }
        return true;
    }

    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override
    {
        // Sofort zurueck, wenn Daten da sind; sonst bis zu timeoutMs auf das erste Byte warten
        COMMTIMEOUTS t{};
        t.ReadIntervalTimeout = MAXDWORD;
        t.ReadTotalTimeoutMultiplier = MAXDWORD;
        t.ReadTotalTimeoutConstant = std::clamp<DWORD>(timeoutMs, 1, MAXDWORD - 1);
        SetCommTimeouts(h_, &t);
        DWORD got = 0;
        if (!ReadFile(h_, p, (DWORD)n, &got, nullptr)) return -1;
        return (int)got;
    }

    void Purge() override
    {
        PurgeComm(h_, PURGE_RXCLEAR | PURGE_TXCLEAR | PURGE_RXABORT | PURGE_TXABORT);
        DWORD e;
        ClearCommError(h_, &e, nullptr);
    }

    void SetLines(bool dtr, bool rts) override
    {
        dtr_ = dtr;
        rts_ = rts;
        if (h_ == INVALID_HANDLE_VALUE) return;
        EscapeCommFunction(h_, dtr ? SETDTR : CLRDTR);
        EscapeCommFunction(h_, rts ? SETRTS : CLRRTS);
    }

    DWORD TakeErrorFlags() override
    {
        DWORD e = 0;
        if (h_ == INVALID_HANDLE_VALUE || !ClearCommError(h_, &e, nullptr)) return 0;
        return e;
    }

    int Baud() const override { return baud_; }
    bool IsOpen() const override { return h_ != INVALID_HANDLE_VALUE; }
    bool Alive() override
    {
        DWORD e = 0;
        return h_ != INVALID_HANDLE_VALUE && ClearCommError(h_, &e, nullptr);
    }

private:
    std::wstring name_;
    HANDLE h_ = INVALID_HANDLE_VALUE;
    int baud_ = 2400;
    bool dtr_ = true, rts_ = true;
};

} // namespace

std::vector<PortInfo> Enumerate()
{
    std::vector<PortInfo> out;
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        for (DWORD i = 0;; ++i) {
            wchar_t name[256], data[64];
            DWORD nl = _countof(name), dl = sizeof data, type = 0;
            LONG r = RegEnumValueW(k, i, name, &nl, nullptr, &type, (BYTE*)data, &dl);
            if (r == ERROR_NO_MORE_ITEMS) break;
            if (r != ERROR_SUCCESS || type != REG_SZ) continue;
            data[_countof(data) - 1] = 0;
            out.push_back({ data, data });
        }
        RegCloseKey(k);
    }

    // Anzeigenamen aus dem Geraete-Manager ("USB-SERIAL CH340 (COM3)")
    HDEVINFO di = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (di != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA dd{ sizeof dd };
        for (DWORD i = 0; SetupDiEnumDeviceInfo(di, i, &dd); ++i) {
            HKEY dk = SetupDiOpenDevRegKey(di, &dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
            if (dk == INVALID_HANDLE_VALUE) continue;
            wchar_t pn[64] = {};
            DWORD pl = sizeof pn - sizeof(wchar_t), type = 0;
            bool ok = RegQueryValueExW(dk, L"PortName", nullptr, &type, (BYTE*)pn, &pl) == ERROR_SUCCESS && type == REG_SZ;
            RegCloseKey(dk);
            if (!ok) continue;
            wchar_t fn[256] = {};
            if (!SetupDiGetDeviceRegistryPropertyW(di, &dd, SPDRP_FRIENDLYNAME, nullptr, (BYTE*)fn, sizeof fn - sizeof(wchar_t), nullptr)) continue;
            // Name, den das Geraet selbst meldet (z. B. "Relay M-Bus Micro-Master USB" statt nur des USB-Bausteins)
            wchar_t bus[256] = {};
            DEVPROPTYPE pt = 0;
            if (!SetupDiGetDevicePropertyW(di, &dd, &DEVPKEY_Device_BusReportedDeviceDesc, &pt, (BYTE*)bus, sizeof bus - sizeof(wchar_t), nullptr, 0) ||
                pt != DEVPROP_TYPE_STRING)
                bus[0] = 0;
            wchar_t inst[512] = {};
            if (!SetupDiGetDeviceInstanceIdW(di, &dd, inst, _countof(inst), nullptr)) inst[0] = 0;
            for (PortInfo& p : out)
                if (_wcsicmp(p.name.c_str(), pn) == 0) {
                    p.id = inst;
                    std::wstring f = fn;
                    std::wstring tail = L" (" + p.name + L")";     // "(COM3)" am Ende nicht doppelt zeigen
                    if (f.size() > tail.size() && _wcsicmp(f.c_str() + f.size() - tail.size(), tail.c_str()) == 0) f.resize(f.size() - tail.size());
                    std::wstring b = bus;
                    if (b.size() >= 4 && !ContainsNoCase(f, b)) p.label = p.name + L" – " + b + L"  (" + f + L")";
                    else p.label = p.name + L" – " + f;
                }
        }
        SetupDiDestroyDeviceInfoList(di);
    }

    std::sort(out.begin(), out.end(), [](const PortInfo& a, const PortInfo& b) {
        int x = PortNumber(a.name), y = PortNumber(b.name);
        return x != y ? x < y : _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    out.erase(std::unique(out.begin(), out.end(), [](const PortInfo& a, const PortInfo& b) { return _wcsicmp(a.name.c_str(), b.name.c_str()) == 0; }),
              out.end());
    return out;
}

std::wstring Port::ErrorText(DWORD e, bool de)
{
    std::wstring s;
    auto add = [&](const wchar_t* d, const wchar_t* en) {
        if (!s.empty()) s += L", ";
        s += de ? d : en;
    };
    if (e & CE_RXPARITY) add(L"Paritätsfehler", L"parity error");
    if (e & CE_FRAME) add(L"Rahmenfehler", L"framing error");
    if (e & (CE_OVERRUN | CE_RXOVER)) add(L"Überlauf", L"overrun");
    if (e & CE_BREAK) add(L"Unterbrechung (Break)", L"break");
    return s;
}

std::unique_ptr<Port> CreateSerial(const std::wstring& name) { return std::make_unique<Serial>(name); }

} // namespace port
