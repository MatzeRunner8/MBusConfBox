// MBusConfBox - USB-Seriell-Adapter erkennen und fehlende Treiber ueber Windows Update installieren
#include "drivers.h"
#include <initguid.h>
#include <setupapi.h>
#include <devguid.h>
#include <devpkey.h>
#include <cfgmgr32.h>
#include <shellapi.h>
#include <wuapi.h>
#include <wbemidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwchar>
#include <cwctype>

#pragma comment(lib, "wbemuuid.lib")

using Microsoft::WRL::ComPtr;

namespace drivers {

namespace {

const wchar_t* kSiLabs = L"https://www.silabs.com/developer-tools/usb-to-uart-bridge-vcp-drivers";
const wchar_t* kFtdi = L"https://ftdichip.com/drivers/vcp-drivers/";
const wchar_t* kWch = L"https://www.wch-ic.com/downloads/CH341SER_EXE.html";

const Chip kChips[] = {
    { 0x10C4, 0xEA60, L"Silicon Labs CP210x", kSiLabs },
    { 0x10C4, 0xEA61, L"Silicon Labs CP210x", kSiLabs },
    { 0x10C4, 0xEA63, L"Silicon Labs CP210x", kSiLabs },
    { 0x10C4, 0xEA70, L"Silicon Labs CP2105", kSiLabs },
    { 0x10C4, 0xEA71, L"Silicon Labs CP2108", kSiLabs },
    { 0x10C4, 0xEA7A, L"Silicon Labs CP210x", kSiLabs },
    { 0x10C4, 0xEA7B, L"Silicon Labs CP210x", kSiLabs },
    { 0x0403, 0x6001, L"FTDI FT232R", kFtdi },
    { 0x0403, 0x6010, L"FTDI FT2232", kFtdi },
    { 0x0403, 0x6011, L"FTDI FT4232", kFtdi },
    { 0x0403, 0x6014, L"FTDI FT232H", kFtdi },
    { 0x0403, 0x6015, L"FTDI FT-X", kFtdi },
    { 0x1A86, 0x7523, L"WCH CH340", kWch },
    { 0x1A86, 0x7522, L"WCH CH340", kWch },
    { 0x1A86, 0x5523, L"WCH CH341", kWch },
    { 0x1A86, 0x55D3, L"WCH CH343", nullptr },
    { 0x1A86, 0x55D4, L"WCH CH9102", nullptr },
    { 0x067B, 0x2303, L"Prolific PL2303", nullptr },
    { 0x067B, 0x23A3, L"Prolific PL2303", nullptr },
};

std::wstring Lower(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring Upper(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towupper(c);
    return s;
}

bool LooksSerial(const std::wstring& name)
{
    std::wstring n = Lower(name);
    for (const wchar_t* k : { L"serial", L"seriell", L"uart", L"m-bus", L"mbus", L"rs232", L"rs-232", L"rs485", L"rs-485", L"com port", L"optokopf", L"optical" })
        if (n.find(k) != std::wstring::npos) return true;
    return false;
}

std::wstring RegString(HDEVINFO di, SP_DEVINFO_DATA& dd, DWORD prop)
{
    wchar_t b[1024] = {};
    if (!SetupDiGetDeviceRegistryPropertyW(di, &dd, prop, nullptr, (BYTE*)b, sizeof b - 2 * sizeof(wchar_t), nullptr)) return {};
    return b;
}

std::vector<std::wstring> RegMulti(HDEVINFO di, SP_DEVINFO_DATA& dd, DWORD prop)
{
    std::vector<std::wstring> out;
    wchar_t b[4096] = {};
    if (!SetupDiGetDeviceRegistryPropertyW(di, &dd, prop, nullptr, (BYTE*)b, sizeof b - 2 * sizeof(wchar_t), nullptr)) return out;
    for (const wchar_t* p = b; *p; p += wcslen(p) + 1) out.push_back(p);
    return out;
}

std::wstring PropString(HDEVINFO di, SP_DEVINFO_DATA& dd, const DEVPROPKEY& key)
{
    wchar_t b[512] = {};
    DEVPROPTYPE t = 0;
    if (!SetupDiGetDevicePropertyW(di, &dd, &key, &t, (BYTE*)b, sizeof b - sizeof(wchar_t), nullptr, 0) || t != DEVPROP_TYPE_STRING) return {};
    return b;
}

uint16_t HexAfter(const std::wstring& up, const wchar_t* key)
{
    size_t p = up.find(key);
    if (p == std::wstring::npos || p + 8 > up.size()) return 0;
    return (uint16_t)wcstoul(up.substr(p + 4, 4).c_str(), nullptr, 16);
}

int PortNumber(const std::wstring& s)
{
    size_t i = 0;
    while (i < s.size() && !iswdigit(s[i])) ++i;
    return i < s.size() ? _wtoi(s.c_str() + i) : 0;
}

struct Bstr {
    BSTR b;
    explicit Bstr(const wchar_t* s) : b(SysAllocString(s)) {}
    ~Bstr() { SysFreeString(b); }
};

std::wstring TakeBstr(BSTR b)
{
    std::wstring s = b ? b : L"";
    SysFreeString(b);
    return s;
}

HRESULT NewSession(ComPtr<IUpdateSession>& s)
{
    HRESULT hr = CoCreateInstance(__uuidof(UpdateSession), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s));
    if (SUCCEEDED(hr)) {
        Bstr id(L"MBusConfBox");
        s->put_ClientApplicationID(id.b);
    }
    return hr;
}

// Neuestes noch nicht installiertes Treiber-Update fuer eine der Hardware-IDs
HRESULT FindUpdate(IUpdateSession* s, const std::vector<std::wstring>& ids, ComPtr<IUpdate>& best, std::wstring& title)
{
    ComPtr<IUpdateSearcher> se;
    HRESULT hr = s->CreateUpdateSearcher(&se);
    if (FAILED(hr)) return hr;
    se->put_Online(VARIANT_TRUE);
    Bstr crit(L"IsInstalled=0 and Type='Driver'");
    ComPtr<ISearchResult> res;
    hr = se->Search(crit.b, &res);
    if (FAILED(hr)) return hr;
    OperationResultCode rc = orcNotStarted;
    res->get_ResultCode(&rc);
    if (rc != orcSucceeded && rc != orcSucceededWithErrors) return E_FAIL;
    ComPtr<IUpdateCollection> ups;
    hr = res->get_Updates(&ups);
    if (FAILED(hr)) return hr;
    LONG n = 0;
    ups->get_Count(&n);
    DATE bestDate = 0;
    std::vector<std::wstring> want;
    for (const auto& id : ids) want.push_back(Lower(id));
    for (LONG i = 0; i < n; ++i) {
        ComPtr<IUpdate> up;
        ComPtr<IWindowsDriverUpdate> du;
        if (FAILED(ups->get_Item(i, &up)) || FAILED(up.As(&du))) continue;
        BSTR hw = nullptr;
        if (FAILED(du->get_DriverHardwareID(&hw))) continue;
        std::wstring h = Lower(TakeBstr(hw));
        if (h.empty() || std::find(want.begin(), want.end(), h) == want.end()) continue;
        DATE d = 0;
        du->get_DriverVerDate(&d);
        if (!best || d > bestDate) {
            best = up;
            bestDate = d;
            BSTR t = nullptr;
            up->get_Title(&t);
            title = TakeBstr(t);
        }
    }
    return S_OK;
}

WuResult InstallInProcess(const std::vector<std::wstring>& ids)
{
    WuResult r;
    ComPtr<IUpdateSession> s;
    ComPtr<IUpdate> best;
    if (FAILED(r.hr = NewSession(s)) || FAILED(r.hr = FindUpdate(s.Get(), ids, best, r.title))) return r;
    if (!best) {
        r.code = WuResult::NotFound;
        return r;
    }
    VARIANT_BOOL eula = VARIANT_FALSE;
    best->get_EulaAccepted(&eula);
    if (!eula) {                       // Lizenzannahme ueberlassen wir Windows Update selbst
        r.code = WuResult::Eula;
        return r;
    }
    ComPtr<IUpdateCollection> coll;
    if (FAILED(r.hr = CoCreateInstance(__uuidof(UpdateCollection), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&coll)))) return r;
    LONG idx = 0;
    coll->Add(best.Get(), &idx);

    ComPtr<IUpdateDownloader> dl;
    ComPtr<IDownloadResult> dr;
    if (FAILED(r.hr = s->CreateUpdateDownloader(&dl)) || FAILED(r.hr = dl->put_Updates(coll.Get())) || FAILED(r.hr = dl->Download(&dr))) return r;
    OperationResultCode rc = orcNotStarted;
    dr->get_ResultCode(&rc);
    if (rc != orcSucceeded && rc != orcSucceededWithErrors) {
        LONG h = 0;
        dr->get_HResult(&h);
        r.hr = h ? h : E_FAIL;
        return r;
    }

    ComPtr<IUpdateInstaller> in;
    ComPtr<IInstallationResult> ir;
    if (FAILED(r.hr = s->CreateUpdateInstaller(&in)) || FAILED(r.hr = in->put_Updates(coll.Get())) || FAILED(r.hr = in->Install(&ir))) return r;
    ir->get_ResultCode(&rc);
    LONG h = 0;
    ir->get_HResult(&h);
    VARIANT_BOOL reboot = VARIANT_FALSE;
    ir->get_RebootRequired(&reboot);
    r.reboot = reboot != VARIANT_FALSE;
    if (rc != orcSucceeded && rc != orcSucceededWithErrors) {
        r.hr = h ? h : E_FAIL;
        return r;
    }
    r.hr = S_OK;
    r.code = WuResult::Ok;
    return r;
}

std::wstring Join(const std::vector<std::wstring>& ids)
{
    std::wstring s;
    for (const auto& id : ids) {
        if (id.find_first_of(L"|\"") != std::wstring::npos) continue;
        if (!s.empty()) s += L'|';
        s += id;
    }
    return s;
}

} // namespace

const Chip* FindChip(uint16_t vid, uint16_t pid)
{
    for (const Chip& c : kChips)
        if (c.vid == vid && c.pid == pid) return &c;
    return nullptr;
}

std::wstring Adapter::UsbId() const
{
    if (!vid) return {};
    wchar_t b[16];
    swprintf_s(b, L"%04X:%04X", vid, pid);
    return b;
}

std::vector<std::wstring> Adapter::MatchIds() const
{
    std::vector<std::wstring> v = hardwareIds;
    v.insert(v.end(), compatibleIds.begin(), compatibleIds.end());
    return v;
}

std::vector<Adapter> Scan()
{
    std::vector<Adapter> out;
    HDEVINFO di = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (di == INVALID_HANDLE_VALUE) return out;
    // nur fuer Tests: MBCB_SCAN_ALL=1 zeigt alle USB-Geraete, =<VID hex> nur die dieses Herstellers
    wchar_t env[8] = {};
    const bool all = GetEnvironmentVariableW(L"MBCB_SCAN_ALL", env, _countof(env)) > 0;
    const uint16_t allVid = all && wcslen(env) == 4 ? (uint16_t)wcstoul(env, nullptr, 16) : 0;
    SP_DEVINFO_DATA dd{ sizeof dd };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(di, i, &dd); ++i) {
        std::wstring enumr = Upper(RegString(di, dd, SPDRP_ENUMERATOR_NAME));
        if (enumr == L"BTHENUM") continue;                        // Bluetooth-Seriell zaehlt nicht
        Adapter a;
        a.isPort = IsEqualGUID(dd.ClassGuid, GUID_DEVCLASS_PORTS) != FALSE;
        ULONG st = 0, prob = 0;
        if (CM_Get_DevNode_Status(&st, &prob, dd.DevInst, 0) == CR_SUCCESS && (st & DN_HAS_PROBLEM)) {
            a.hasProblem = true;
            a.problem = prob;
        }
        a.hardwareIds = RegMulti(di, dd, SPDRP_HARDWAREID);
        a.compatibleIds = RegMulti(di, dd, SPDRP_COMPATIBLEIDS);
        for (const auto& h : a.hardwareIds) {
            std::wstring u = Upper(h);
            if (!a.vid) a.vid = HexAfter(u, L"VID_");
            if (!a.pid) a.pid = HexAfter(u, L"PID_");
        }
        if (!a.vid) a.pid = 0;
        a.chip = FindChip(a.vid, a.pid);

        std::wstring bus = PropString(di, dd, DEVPKEY_Device_BusReportedDeviceDesc);
        std::wstring friendly = RegString(di, dd, SPDRP_FRIENDLYNAME);
        std::wstring desc = RegString(di, dd, SPDRP_DEVICEDESC);
        a.name = !bus.empty() ? bus : !friendly.empty() ? friendly : desc;

        if (a.isPort) {
            HKEY k = SetupDiOpenDevRegKey(di, &dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
            if (k != INVALID_HANDLE_VALUE) {
                wchar_t pn[64] = {};
                DWORD pl = sizeof pn - sizeof(wchar_t), type = 0;
                if (RegQueryValueExW(k, L"PortName", nullptr, &type, (BYTE*)pn, &pl) == ERROR_SUCCESS && type == REG_SZ) a.port = pn;
                RegCloseKey(k);
            }
            if (_wcsnicmp(a.port.c_str(), L"LPT", 3) == 0) continue;
            // Name ohne angehaengtes "(COM3)"
            std::wstring tail = L" (" + a.port + L")";
            if (!a.port.empty() && a.name.size() > tail.size() && _wcsicmp(a.name.c_str() + a.name.size() - tail.size(), tail.c_str()) == 0)
                a.name.resize(a.name.size() - tail.size());
        } else {
            // ohne passende Klasse nur USB-Geraete ohne Treiber, die nach Seriell-Adapter aussehen
            if (!a.vid || (!all && !a.NeedsDriver())) continue;
            if (!all && !a.chip && !LooksSerial(a.name) && !LooksSerial(desc)) continue;
            if (all && (enumr != L"USB" || (allVid && a.vid != allVid))) continue;
        }
        if (!a.hasProblem || a.isPort) {
            a.driverProvider = PropString(di, dd, DEVPKEY_Device_DriverProvider);
            a.driverVersion = PropString(di, dd, DEVPKEY_Device_DriverVersion);
        }
        wchar_t id[512] = {};
        if (SetupDiGetDeviceInstanceIdW(di, &dd, id, _countof(id), nullptr)) a.instanceId = id;
        out.push_back(std::move(a));
    }
    SetupDiDestroyDeviceInfoList(di);
    std::stable_sort(out.begin(), out.end(), [](const Adapter& x, const Adapter& y) {
        if (x.isPort != y.isPort) return x.isPort;
        return PortNumber(x.port) < PortNumber(y.port);
    });
    return out;
}

WuResult SearchDriver(const std::vector<std::wstring>& ids)
{
    WuResult r;
    ComPtr<IUpdateSession> s;
    ComPtr<IUpdate> best;
    if (FAILED(r.hr = NewSession(s)) || FAILED(r.hr = FindUpdate(s.Get(), ids, best, r.title))) return r;
    r.code = best ? WuResult::Ok : WuResult::NotFound;
    return r;
}

std::vector<std::pair<std::wstring, std::wstring>> ListOffered(HRESULT* phr)
{
    std::vector<std::pair<std::wstring, std::wstring>> out;
    ComPtr<IUpdateSession> s;
    ComPtr<IUpdateSearcher> se;
    ComPtr<ISearchResult> res;
    ComPtr<IUpdateCollection> ups;
    Bstr crit(L"IsInstalled=0 and Type='Driver'");
    HRESULT hr = NewSession(s);
    if (SUCCEEDED(hr)) hr = s->CreateUpdateSearcher(&se);
    if (SUCCEEDED(hr)) hr = se->Search(crit.b, &res);
    if (SUCCEEDED(hr)) hr = res->get_Updates(&ups);
    LONG n = 0;
    if (SUCCEEDED(hr)) ups->get_Count(&n);
    for (LONG i = 0; i < n; ++i) {
        ComPtr<IUpdate> up;
        ComPtr<IWindowsDriverUpdate> du;
        if (FAILED(ups->get_Item(i, &up)) || FAILED(up.As(&du))) continue;
        BSTR t = nullptr, hw = nullptr;
        up->get_Title(&t);
        du->get_DriverHardwareID(&hw);
        std::wstring title = TakeBstr(t);
        out.emplace_back(title, TakeBstr(hw));
    }
    if (phr) *phr = hr;
    return out;
}

namespace {

// Startet diese EXE mit Administratorrechten und wartet auf das Ende. false: nicht gestartet (err gesetzt).
bool RunElevated(HWND owner, const std::wstring& params, DWORD& exitCode, DWORD& err)
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    SHELLEXECUTEINFOW sei{ sizeof sei };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        err = GetLastError();
        return false;
    }
    WaitForSingleObject(sei.hProcess, INFINITE);
    exitCode = 3;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);
    return true;
}

} // namespace

// Rueckgabe des Installationsprozesses: 0 = installiert, 5 = installiert und Neustart noetig,
// 1 = nichts gefunden, 2 = Lizenzannahme noetig, 3 = Fehler, ab 0x80000000 = Fehler-HRESULT
WuResult InstallElevated(HWND owner, const std::vector<std::wstring>& ids)
{
    WuResult r;
    DWORD ec = 3, err = 0;
    if (!RunElevated(owner, L"--install-driver \"" + Join(ids) + L"\"", ec, err)) {
        r.code = err == ERROR_CANCELLED ? WuResult::Cancelled : WuResult::Failed;
        r.hr = HRESULT_FROM_WIN32(err);
        return r;
    }
    switch (ec) {
    case 0: r.code = WuResult::Ok; break;
    case 5: r.code = WuResult::Ok; r.reboot = true; break;
    case 1: r.code = WuResult::NotFound; break;
    case 2: r.code = WuResult::Eula; break;
    default:
        r.code = WuResult::Failed;
        r.hr = (ec & 0x80000000) ? (HRESULT)ec : E_FAIL;
        break;
    }
    return r;
}

bool IsInstallCommand(int argc, wchar_t** argv) { return argc >= 3 && wcscmp(argv[1], L"--install-driver") == 0; }

int RunInstallCommand(int argc, wchar_t** argv)
{
    if (!IsInstallCommand(argc, argv)) return 3;
    std::vector<std::wstring> ids;
    std::wstring all = argv[2];
    for (size_t p = 0; p <= all.size();) {
        size_t q = all.find(L'|', p);
        if (q == std::wstring::npos) q = all.size();
        if (q > p) ids.push_back(all.substr(p, q - p));
        p = q + 1;
    }
    if (ids.empty()) return 3;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 3;
    WuResult r = InstallInProcess(ids);
    CoUninitialize();
    switch (r.code) {
    case WuResult::Ok: return r.reboot ? 5 : 0;
    case WuResult::NotFound: return 1;
    case WuResult::Eula: return 2;
    default: return FAILED(r.hr) ? (int)r.hr : 3;
    }
}

// ----------------------------------------------------------------------- Energiesparen

namespace {

HRESULT ConnectWmi(ComPtr<IWbemServices>& svc)
{
    ComPtr<IWbemLocator> loc;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&loc));
    if (FAILED(hr)) return hr;
    Bstr ns(L"ROOT\\WMI");
    hr = loc->ConnectServer(ns.b, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
    if (FAILED(hr)) return hr;
    return CoSetProxyBlanket(svc.Get(), RPC_C_AUTHN_DEFAULT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                             nullptr, EOAC_NONE);
}

// WMI-Instanzname "USB\VID_10C4&PID_EA60\6838_0" gehoert zur Geraeteinstanz "USB\VID_10C4&PID_EA60\6838"
bool SameDevice(const std::wstring& wmiName, const std::wstring& instanceId)
{
    if (instanceId.empty() || wmiName.size() <= instanceId.size() + 1) return false;
    if (_wcsnicmp(wmiName.c_str(), instanceId.c_str(), instanceId.size()) != 0 || wmiName[instanceId.size()] != L'_') return false;
    for (size_t i = instanceId.size() + 1; i < wmiName.size(); ++i)
        if (!iswdigit(wmiName[i])) return false;
    return true;
}

// Alle Schalter: Instanzname, Wert, WMI-Objekt
struct PowerEntry {
    std::wstring name;
    bool enable = true;
    ComPtr<IWbemClassObject> obj;
};

HRESULT QueryPower(IWbemServices* svc, std::vector<PowerEntry>& out)
{
    ComPtr<IEnumWbemClassObject> en;
    Bstr lang(L"WQL"), q(L"SELECT * FROM MSPower_DeviceEnable");
    HRESULT hr = svc->ExecQuery(lang.b, q.b, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
    if (FAILED(hr)) return hr;
    CoSetProxyBlanket(en.Get(), RPC_C_AUTHN_DEFAULT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    for (;;) {
        ComPtr<IWbemClassObject> o;
        ULONG got = 0;
        hr = en->Next(10000, 1, &o, &got);
        if (FAILED(hr)) return hr;
        if (got == 0) break;
        PowerEntry e;
        VARIANT v;
        VariantInit(&v);
        if (SUCCEEDED(o->Get(L"InstanceName", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR) e.name = v.bstrVal;
        VariantClear(&v);
        if (SUCCEEDED(o->Get(L"Enable", 0, &v, nullptr, nullptr)) && v.vt == VT_BOOL) e.enable = v.boolVal != VARIANT_FALSE;
        VariantClear(&v);
        e.obj = o;
        out.push_back(std::move(e));
    }
    return S_OK;
}

} // namespace

HRESULT ReadPower(std::vector<Adapter>& adapters)
{
    ComPtr<IWbemServices> svc;
    std::vector<PowerEntry> all;
    HRESULT hr = ConnectWmi(svc);
    if (SUCCEEDED(hr)) hr = QueryPower(svc.Get(), all);
    for (Adapter& a : adapters) {
        a.power = Adapter::Power::Unknown;
        if (!a.IsUsb() || a.hasProblem) continue;
        for (const PowerEntry& e : all)
            if (SameDevice(e.name, a.instanceId)) {
                a.power = e.enable ? Adapter::Power::On : Adapter::Power::Off;
                break;
            }
    }
    return hr;
}

HRESULT SetPower(const std::wstring& instanceId, bool allow)
{
    ComPtr<IWbemServices> svc;
    std::vector<PowerEntry> all;
    HRESULT hr = ConnectWmi(svc);
    if (SUCCEEDED(hr)) hr = QueryPower(svc.Get(), all);
    if (FAILED(hr)) return hr;
    bool found = false;
    for (PowerEntry& e : all) {
        if (!SameDevice(e.name, instanceId)) continue;
        found = true;
        if (e.enable == allow) continue;
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BOOL;
        v.boolVal = allow ? VARIANT_TRUE : VARIANT_FALSE;
        hr = e.obj->Put(L"Enable", 0, &v, 0);
        if (SUCCEEDED(hr)) hr = svc->PutInstance(e.obj.Get(), WBEM_FLAG_UPDATE_ONLY, nullptr, nullptr);
        if (FAILED(hr)) return hr;
    }
    if (!found) return S_FALSE;
    // nachlesen: hat Windows den Wert uebernommen?
    std::vector<PowerEntry> check;
    if (SUCCEEDED(QueryPower(svc.Get(), check)))
        for (const PowerEntry& e : check)
            if (SameDevice(e.name, instanceId) && e.enable != allow) return E_FAIL;
    return S_OK;
}

// Rueckgabe des Prozesses: 0 = gesetzt, 1 = Schalter fehlt, 3 = Fehler, ab 0x80000000 = Fehler-HRESULT
PowerResult SetPowerElevated(HWND owner, const std::wstring& instanceId, bool allow)
{
    PowerResult r;
    DWORD ec = 3, err = 0;
    if (!RunElevated(owner, L"--adapter-power \"" + instanceId + L"\" " + (allow ? L"on" : L"off"), ec, err)) {
        r.code = err == ERROR_CANCELLED ? PowerResult::Cancelled : PowerResult::Failed;
        r.hr = HRESULT_FROM_WIN32(err);
        return r;
    }
    if (ec == 0) r.code = PowerResult::Ok;
    else if (ec == 1) r.code = PowerResult::NotSupported;
    else r.hr = (ec & 0x80000000) ? (HRESULT)ec : E_FAIL;
    return r;
}

bool IsPowerCommand(int argc, wchar_t** argv)
{
    return argc >= 4 && wcscmp(argv[1], L"--adapter-power") == 0 && (wcscmp(argv[3], L"on") == 0 || wcscmp(argv[3], L"off") == 0);
}

int RunPowerCommand(int argc, wchar_t** argv)
{
    if (!IsPowerCommand(argc, argv)) return 3;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 3;
    HRESULT hr = SetPower(argv[2], wcscmp(argv[3], L"on") == 0);
    CoUninitialize();
    if (hr == S_OK) return 0;
    if (hr == S_FALSE) return 1;
    return FAILED(hr) ? (int)hr : 3;
}

} // namespace drivers
