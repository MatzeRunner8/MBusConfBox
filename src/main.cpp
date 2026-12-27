// MBusConfBox - Oberflaeche (Win32, ein Fenster mit Seitenleiste)
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "diag.h"
#include "drivers.h"
#include "master.h"
#include "meters.h"
#include "port.h"
#include "relay.h"
#include "theme.h"
#include "version.h"
#include "wmbus.h"

using namespace gui;
using mbus::Bytes;
using mbus::Result;

namespace {

enum Page { PgRead, PgScan, PgMeters, PgIdent, PgCmd, PgRecord, PgRaw, PgDrivers, PgDiag, PgGateways, PgRelay, PgWmbus, PgCount };
// Reihenfolge in der Seitenleiste (die Seitennummern bleiben fuer die INI-Datei gleich)
const int kNavOrder[PgCount] = { PgRead, PgScan, PgMeters, PgWmbus, PgIdent, PgRelay, PgCmd, PgRecord, PgRaw, PgDrivers, PgGateways, PgDiag };
int NavRow(int page)
{
    for (int r = 0; r < PgCount; ++r)
        if (kNavOrder[r] == page) return r;
    return 0;
}

enum : int {
    ID_PORT = 100, ID_REFRESH, ID_BAUD, ID_ADDR, ID_READ, ID_CANCEL, ID_OPTO, ID_MDK, ID_RETRIES, ID_EXTRA, ID_NAV, ID_LOG, ID_STATUS,
    ID_NKE = 200, ID_ALLTELE, ID_RECORDS, ID_COPY, ID_CSV,
    ID_SC_PRIM = 300, ID_SC_FROM, ID_SC_TO, ID_SC_READ, ID_SC_SEC, ID_SC_MASK, ID_SC_MAN, ID_SC_START, ID_SC_LIST, ID_SC_USE, ID_SC_BAUD, ID_SC_TOLIST,
    ID_ID_PRIM = 400, ID_ID_PRIMBTN, ID_ID_ID, ID_ID_MAN, ID_ID_VER, ID_ID_MED, ID_ID_SECBTN, ID_ID_BAUD, ID_ID_BAUDBTN,
    ID_CM_NKE = 500, ID_CM_RESETSUB, ID_CM_RESET, ID_CM_DESEL, ID_CM_FREEZE, ID_CM_LONG, ID_CM_SHORT, ID_CM_PROT,
    ID_RC_DIF = 600, ID_RC_STOR, ID_RC_TARIF, ID_RC_SUB, ID_RC_VIF, ID_RC_VIFHEX, ID_RC_VAL, ID_RC_WRITE,
    ID_RW_UD = 700, ID_RW_C, ID_RW_CI, ID_RW_DATA, ID_RW_FULL, ID_RW_HEX, ID_RW_REPLY, ID_RW_SEND,
    ID_DR_LIST = 800, ID_DR_SCAN, ID_DR_INSTALL, ID_DR_DEVMGMT, ID_DR_VENDOR, ID_DR_POWER,
    ID_MT_LIST = 1000, ID_MT_NAME, ID_MT_LOC, ID_MT_ADDR, ID_MT_BAUD, ID_MT_ADD, ID_MT_CHANGE, ID_MT_REMOVE, ID_MT_UP, ID_MT_DOWN, ID_MT_FROMTOP,
    ID_MT_READALL, ID_MT_READSEL, ID_MT_CSV, ID_MT_ALLREC, ID_MT_AUTOBAUD,
    ID_MT_CYCSTART = 1020, ID_MT_CYCMIN, ID_MT_CYCSEL, ID_MT_HIST, ID_MT_HISTBROWSE, ID_MT_HISTOPEN,
    ID_DG_ASSIST = 1100, ID_DG_LINE, ID_DG_DUR, ID_DG_QUAL, ID_DG_COUNT, ID_DG_COMPARE, ID_DG_BAUDS, ID_DG_SIM, ID_DG_LIST, ID_DG_DETAIL, ID_DG_FIX,
    ID_DG_REPORT, ID_DG_CLEAR,
    ID_GW_LIST = 1200, ID_GW_NAME, ID_GW_HOST, ID_GW_PORT, ID_GW_MODE, ID_GW_ADD, ID_GW_CHANGE, ID_GW_REMOVE, ID_GW_TEST, ID_GW_USE,
    ID_RL_CHAN = 1300, ID_RL_READ, ID_RL_PRIM, ID_RL_ID, ID_RL_MED, ID_RL_UNIT, ID_RL_COUNT, ID_RL_NUM, ID_RL_DEN, ID_RL_TARA, ID_RL_TARB,
    ID_RL_SAMPLE, ID_RL_TIME, ID_RL_NOW, ID_RL_PCCLOCK, ID_RL_DUE, ID_RL_WRITE,
    ID_RL_FREEZE = 1330, ID_RL_SHORT, ID_RL_LONG, ID_RL_ERASE, ID_RL_PROT,        // Reihenfolge = RelayCmd
    ID_WM_PORT = 1400, ID_WM_STICK, ID_WM_MODE, ID_WM_START, ID_WM_LIST, ID_WM_RECS, ID_WM_KEY, ID_WM_KEYSAVE, ID_WM_KEYDEL, ID_WM_HEX,
    ID_WM_DECODE, ID_WM_CLEAR, ID_WM_CSV,
};
enum { TIMER_DEVCHANGE = 1, TIMER_CYCLE };
enum {
    IDM_COPY = 900, IDM_CSV, IDM_SAVELOG, IDM_CLEARLOG, IDM_EXIT, IDM_AUTOREAD, IDM_HELP, IDM_ABOUT, IDM_READ, IDM_RELEASE,
    IDM_LANG0 = 920, IDM_THEME0 = 930
};
enum { WM_APP_LOG = WM_APP + 1, WM_APP_READ, WM_APP_FOUND, WM_APP_PROGRESS, WM_APP_DONE, WM_APP_OPENPORT, WM_APP_DRVDONE, WM_APP_METER, WM_APP_FINDING, WM_APP_GWTEST, WM_APP_RADIO };
enum { ProgScan, ProgMeters, ProgBaud, ProgDiag };         // Art der Fortschrittsmeldung in der Statuszeile

const int kBauds[] = { 300, 600, 1200, 2400, 4800, 9600, 19200, 38400 };
const int kExtra[] = { 0, 100, 200, 500, 1000, 2000, 5000 };
const int kCycleMin[] = { 1, 2, 5, 10, 15, 30, 60, 120, 360, 720, 1440 };   // Abstaende fuer das zyklische Auslesen (teilen 24 h)
const int kLineSec[] = { 5, 30, 60, 600, 3600, 28800 };                     // Dauer des Leitungstests
const int kQualCount[] = { 10, 20, 50, 100, 200 };                           // Abfragen beim Verbindungstest

struct Settings {
    std::wstring port, addr = L"254", lang = L"auto";
    int baud = 2400, retries = 3, extra = 0, page = PgRead;
    bool opto = false, mdk = false, nke = true, allTele = true, autoRead = true;
    int scanMode = 0, scanFrom = 0, scanTo = 250;
    bool scanRead = true;
    std::wstring scanMask = L"FFFFFFFF", scanMan;
    int rcDif = 0, rcVif = 19;
    std::wstring rcStor = L"0", rcTarif = L"0", rcSub = L"0", rcVifHex, rcVal;
    int rawMode = 0;
    std::wstring rawC = L"53", rawCi = L"51", rawData, rawHex;
    bool rawReply = true;
    bool mtAllRec = false, mtAutoBaud = true;
    int cycMin = 15;
    bool cycSel = false;
    std::wstring histPath;
    int dgDur = 1, dgCount = 1;
    bool dgCompare = false;
    std::wstring wmPort;                        // Funkstick (leer = Simulator)
    int wmStick = 0, wmMode = 0, rlChan = 0;
    ThemeMode theme = ThemeMode::System;
    int x = INT_MIN, y = INT_MIN, w = 0, h = 0;
    bool maximized = false;
} g_set;

struct Ctl {
    HWND h;
    int page;                                   // -1 = immer sichtbar
    std::function<std::wstring()> text;         // Beschriftung (wird bei Sprachwechsel neu gesetzt)
};

struct Ui {
    HWND lblPort, port, refresh, lblBaud, baud, lblAddr, addr, read, cancel, opto, mdk, lblRetries, retries, lblExtra, extra;
    HWND nav, lblLog, log, status, tip;
    HWND info, nke, allTele, records, copy, csv;
    HWND scPrim, scFrom, scToLbl, scTo, scRead, scSec, scMask, scManLbl, scMan, scBaud, scStart, scHint, scList, scUse, scToList;
    HWND mtHead, mtText, mtNameLbl, mtName, mtLocLbl, mtLoc, mtAddrLbl, mtAddr, mtBaudLbl, mtBaud, mtAdd, mtChange, mtRemove, mtUp, mtDown, mtFromTop,
        mtList, mtAutoBaud, mtReadAll, mtReadSel, mtCsv, mtAllRec, mtCycLbl, mtCycStart, mtCycEvery, mtCycMin, mtCycSel, mtCycInfo, mtHistLbl, mtHist,
        mtHistBrowse, mtHistOpen;
    HWND idHead1, idPrimLbl, idPrim, idPrimBtn, idHead2, idIdLbl, idId, idManLbl, idMan, idVerLbl, idVer, idMedLbl, idMed, idSecBtn, idHead3,
        idBaudLbl, idBaud, idBaudBtn, idBaudNote;
    HWND cmHead1, cmNke, cmNkeTxt, cmResetSub, cmReset, cmResetTxt, cmDesel, cmDeselTxt, cmHead2, cmWarn, cmFreeze, cmFreezeTxt, cmLong, cmLongTxt,
        cmShort, cmShortTxt, cmProt, cmProtTxt;
    HWND rcHead, rcDifLbl, rcDif, rcSTLbl, rcStor, rcTarif, rcSub, rcVifLbl, rcVif, rcVifHex, rcValLbl, rcVal, rcPrevLbl, rcPrev, rcWrite, rcNote;
    HWND rwHead, rwUd, rwCLbl, rwC, rwCiLbl, rwCi, rwDataLbl, rwData, rwFull, rwHex, rwReply, rwSend, rwNote;
    HWND drHead, drText, drList, drScan, drInstall, drDevmgmt, drVendor, drResult, drPower;
    HWND dgHead, dgText, dgAssist, dgAssistTxt, dgLine, dgDur, dgBauds, dgQual, dgCount, dgCompare, dgSimLbl, dgSim, dgList, dgDetail, dgFix,
        dgReport, dgClear;
    HWND gwHead, gwText, gwNameLbl, gwName, gwHostLbl, gwHost, gwPortLbl, gwPort, gwModeLbl, gwMode, gwAdd, gwChange, gwRemove, gwTest, gwUse,
        gwList, gwResult;
    HWND rlHead, rlChanLbl, rlChan, rlRead, rlDev, rlInfo, rlPrimLbl, rlPrim, rlIdLbl, rlId, rlMedLbl, rlMed, rlUnitLbl, rlUnit, rlCountLbl, rlCount,
        rlCountTxt, rlPulseLbl, rlNum, rlSlash, rlDen, rlPulseTxt, rlTarA, rlTarB, rlSample, rlTime, rlNow, rlPcClock, rlDueLbl, rlDue, rlWrite,
        rlFreeze, rlShort, rlLong, rlErase, rlProt;
    HWND wmPortLbl, wmPort, wmStickLbl, wmStick, wmModeLbl, wmMode, wmStart, wmStatus, wmClear, wmCsv, wmList, wmRecs, wmKeyLbl, wmKey, wmKeySave,
        wmKeyDel, wmHexLbl, wmHex, wmDecode;
} u;

// Was ein Auftrag ausser seiner Arbeit mitbringt. Es steht vor dem Start fest: Waehrend einer Rueckfrage laeuft das Programm weiter, und
// der Dauerbetrieb kann einen eigenen Auftrag beginnen. Wer danach noch an g_job schriebe, traefe den falschen
struct JobOpt {
    std::wstring port;                          // fester Anschluss; leer = der oben gewaehlte
    int progress = ProgScan;                    // was die Statuszeile waehrend des Auftrags zeigt
    bool quiet = false;                         // Fehler nur protokollieren, kein Meldungsfenster
    bool diag = false;                          // Pruefung der Seite "Fehlersuche": Ergebnis steht in deren Liste
    bool write = false;                         // aendert einen Zaehler: den Grund eines Fehlschlags als Meldung zeigen
    bool readAfter = false;                     // nach Erfolg neu lesen (Menue "Einstellungen")
    std::function<void()> onOk;                 // im Oberflaechen-Thread nach Erfolg
    std::function<void(Result)> onDone;         // im Oberflaechen-Thread nach jedem Ende (auch Fehler, Abbruch)
    std::function<void(int)> again;             // derselbe Auftrag noch einmal, mit diesem bestaetigten Zweifel (mbus::Doubt)
};

struct Job : JobOpt {
    std::wstring title;
    port::Port* dev = nullptr;                  // gehoert g_dev; bleibt nach dem Auftrag offen
    mbus::Options opt;
    std::function<Result(mbus::Master&)> work;
    Result result = Result::Ok;
    int doubt = mbus::DOUBT_NONE;               // Zweifel, an dem er scheiterte und den der Benutzer ausraeumen kann
    std::wstring openError;
    std::wstring why;                           // Grund in Worten (Master::Why), z. B. warum nicht gesendet wurde
    bool blind = false;                         // gesendet, ohne dass ein Zaehler bestaetigt (Rundruf)
};

// Zaehlerliste: Eintrag der Datei plus Ergebnis der letzten Ablesung in dieser Sitzung
struct MeterRow {
    meters::Meter m;
    bool pending = false, read = false;
    bool sim = false;                           // die Ablesung stammt vom Simulator
    int readBaud = 0;                           // Baudrate, mit der er geantwortet hat (0 = keine Antwort)
    Result result = Result::Ok;
    std::wstring when, error;
    std::wstring mismatch;                      // Kennung der Ablesung passt nicht zum Eintrag: Unterschied in Worten
    meters::Summary sum;
    std::vector<mbus::Telegram> tele;
    mbus::Counters ctr;                         // Statistik aller Ablesungen dieser Sitzung (Telegramme einzeln)
};
struct MeterDone {                              // vom Ablese-Thread an die Oberflaeche
    int key = 0;
    int baud = 0, newBaud = 0;                  // gefragt mit baud; newBaud: er antwortete mit einer anderen
    bool sim = false;
    Result result = Result::Ok;
    std::wstring when, error;
    std::vector<mbus::Telegram> tele;
    mbus::Counters ctr;
};

HINSTANCE g_inst;
HWND g_wnd;
HFONT g_fUi, g_fBold, g_fHead, g_fMono;
HIMAGELIST g_navImg;
UINT g_dpi = 96;
bool g_de = true;
int g_page = PgRead;
std::vector<Ctl> g_ctl;
std::vector<port::PortInfo> g_ports;            // Auswahlliste oben: COM-Anschluesse, Gateways, Simulator
std::vector<port::PortInfo> g_com;              // vorhandene COM-Anschluesse beim letzten Einlesen
bool g_devicesChanged = false;                  // waehrend eines Auftrags oder einer Rueckfrage kam oder ging ein Geraet: danach neu einlesen
int g_asking = 0;                               // offene Meldungsfenster: So lange bleiben die Auswahl oben und die Listen, wie sie sind
std::vector<mbus::Telegram> g_tele;
std::vector<mbus::Found> g_found;
std::vector<uint8_t> g_medCodes;
std::unique_ptr<Job> g_job;
std::unique_ptr<port::Port> g_dev;              // zuletzt benutzter Anschluss, bleibt offen (Busspannung an)
std::wstring g_devName;
std::wstring g_released;                        // vom Benutzer fuer andere Programme freigegeben: nicht von selbst wieder oeffnen
std::vector<drivers::Adapter> g_adapters;       // Seite "Adapter und Treiber"
std::vector<std::wstring> g_noDriverSeen;       // schon gemeldete Adapter ohne Treiber (Instanz-IDs)
HANDLE g_drvThread = nullptr;
std::map<std::wstring, std::wstring> g_drvNote;  // letztes Ergebnis der Treibersuche je Geraet
std::wstring g_drvPending;                      // nach der Installation dessen Anschluss waehlen
HANDLE g_thread = nullptr;
std::atomic<bool> g_cancel{ false };
bool g_closing = false;
int g_rowH = 23;
std::vector<MeterRow> g_meters;
int g_meterKey = 0;
bool g_metersDirty = false;                     // letzte Aenderung der Zaehlerliste ist noch nicht gespeichert
bool g_metersUnread = false;                    // Datei beim Start nicht lesbar: vor dem Ueberschreiben sichern
int g_progressKind = ProgScan;
int g_mtOk = 0, g_mtFail = 0;                   // Ergebnis der laufenden Ablesung
std::vector<int> g_mtOther;                     // darin: Zaehler (Schluessel) mit einer anderen Kennung als in der Liste
std::wstring g_mtWhy;                           // Grund, wenn Zaehler wegen des Anschlusses nicht mehr gefragt wurden
bool g_mtNone = false;                          // dann: kein einziger wurde gefragt
std::vector<diag::Finding> g_findings;          // Seite "Fehlersuche"
size_t g_runStart = 0;                          // erster Eintrag der laufenden Pruefung

// Netzwerk-Gateways (Seite "Netzwerk-Gateways", INI-Abschnitt [Gateways])
struct Gateway {
    std::wstring name;
    port::NetAddress a;
    std::wstring result;                        // letzter Verbindungstest
};
std::vector<Gateway> g_gws;
bool g_gwTesting = false;

std::wstring GatewayLabel(const Gateway& g)
{
    const std::wstring n = port::NetworkName(g.a);
    return g.name.empty() ? n : g.name + L" – " + n;
}

// Relay-Impulsadapter: Stand der letzten Ablesung auf der Seite "Impulsadapter"
relay::State g_rl;
bool g_rlHave = false;                          // g_rl gilt fuer Anschluss g_rlPort und Adresse g_rlAddr
std::wstring g_rlWhy, g_rlHint, g_rlAddr, g_rlPort;
std::wstring g_rlWhen;                          // Zeit der Ablesung: Der Zaehlerstand geht beim Schreiben mit, spaetere Impulse gehen verloren
bool g_rlNowAuto = true;                        // Uhrzeitfeld folgt der PC-Uhr (nicht von Hand geaendert)
std::vector<uint8_t> g_rlMed;                   // Medium-Codes der Auswahlliste

// Funkzaehler (wM-Bus): ein Eintrag je Zaehler mit dem zuletzt empfangenen Telegramm
struct RadioMeter {
    std::wstring id, man;                       // Kennnummer, Hersteller (3 Buchstaben)
    wmbus::Info info;
    Bytes frame;
    std::vector<Bytes> recent;                  // die letzten Telegramme: lehren nach dem Eintragen des Schluessels den Aufbau der Kompakttelegramme
    bool haveRssi = false;
    int rssi = 0, count = 0;
    std::wstring when, source;
};
std::vector<RadioMeter> g_rm;
wmbus::Decoder g_rdec;
std::vector<wmbus::KeyEntry> g_keys;            // MBusConfBox-wmbus.csv
std::vector<port::PortInfo> g_radioPorts;

struct RadioJob {                               // gehoert dem Empfangs-Thread, solange er laeuft
    std::wstring port;
    wmbus::StickType type = wmbus::StickType::IM871A;
    wmbus::LinkMode mode = wmbus::LinkMode::C1T1;
    bool de = true;
    std::atomic<bool> stop{ false };
};
struct RadioMsg {                               // vom Empfangs-Thread: 0 gestartet, 1 Telegramm, 2 Fehler/Ende, 3 beendet
    int kind = 0;
    std::wstring text, when;
    wmbus::Received rx;
};
std::unique_ptr<RadioJob> g_radio;
HANDLE g_radioThread = nullptr;
std::wstring g_radioInfo;
int g_radioCount = 0;

// Zyklisches Auslesen (Dauerbetrieb): liest die Zaehler in festen Abstaenden und haengt die Werte an die Verlaufsdatei
struct Cycle {
    bool on = false;                            // eingeschaltet
    bool running = false;                       // ein Durchlauf liest gerade
    bool allRec = false;                        // Format der Verlaufsdatei: eine Zeile je Wert
    int minutes = 15;
    std::wstring port, portLabel, portId;       // fester Anschluss: beim Start gewaehlt, mit dem Geraet, das dort hing
    std::wstring path;
    std::vector<int> keys;                      // Zaehler (Schluessel) des Dauerbetriebs
    std::vector<int> done;                      // im laufenden Durchlauf gelesen
    uint64_t next = 0, started = 0, since = 0;  // Ortszeit in 100 ns
    uint64_t clock = 0, up = 0;                 // Ortszeit und Laufzeit des PCs beim letzten Takt: So faellt eine zurueckgestellte Uhr auf
    uint64_t retryAt = 0;                       // Laufzeit, ab der eine gesperrte Verlaufsdatei wieder versucht wird
    uint64_t brokeAt = 0;                       // Laufzeit, zu der eine Ablesung an einem Anschluss scheiterte, den Windows noch meldete
    bool missed = false;                        // Anschluss fehlte: Ablesung nachholen, sobald er wieder da ist
    bool catchUp = false;                       // der laufende Durchlauf holt nach (nur einmal je Termin)
    int runs = 0, rows = 0;
    int lost = 0;                               // ausgefallene Ablesungen: kein Zaehler gefragt, weil der Anschluss fehlte
    std::wstring pending;                       // noch nicht geschriebene Zeilen (Datei gesperrt)
    int pendingRows = 0;
    std::wstring fileWhy;                       // warum die Verlaufsdatei die Zeilen gerade nicht annimmt (leer = alles in Ordnung)
    std::wstring info;                          // zuletzt angezeigter Zustand
} g_cyc;

#define TR(d, e) (g_de ? L##d : L##e)
#define TXT(d, e) [] { return std::wstring(TR(d, e)); }

int S(int v) { return MulDiv(v, (int)g_dpi, 96); }

std::wstring Fmt(const wchar_t* f, ...)
{
    wchar_t b[2048];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

std::wstring GetText(HWND h)
{
    int n = GetWindowTextLengthW(h);
    std::wstring s((size_t)n, L'\0');
    if (n) GetWindowTextW(h, s.data(), n + 1);
    return s;
}

std::wstring Trim(const std::wstring& s)
{
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

std::wstring FirstLine(const std::wstring& s)
{
    const size_t n = s.find_first_of(L"\r\n");
    return n == std::wstring::npos ? s : s.substr(0, n);
}

bool Checked(HWND h) { return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED; }
void SetCheck(HWND h, bool on) { SendMessageW(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
int ComboSel(HWND h) { return (int)SendMessageW(h, CB_GETCURSEL, 0, 0); }

// Solange das Fenster offen ist, laufen Zeitgeber, Geraetemeldungen und der Dauerbetrieb weiter (siehe g_asking, StartJob)
int MsgBox(const std::wstring& text, UINT flags)
{
    ++g_asking;
    const int r = DarkMessageBox(g_wnd, text, APP_NAME, flags, TR("&Ja", "&Yes"), TR("&Nein", "&No"), L"OK", TR("Abbrechen", "Cancel"));
    if (--g_asking == 0 && !g_thread && std::exchange(g_devicesChanged, false)) SetTimer(g_wnd, TIMER_DEVCHANGE, 100, nullptr);
    return r;
}

// ----------------------------------------------------------------------- Einstellungen (INI neben der EXE)

std::wstring IniPath()
{
    wchar_t p[1024];
    GetModuleFileNameW(nullptr, p, _countof(p));
    PathRemoveFileSpecW(p);
    return std::wstring(p) + L"\\MBusConfBox.ini";
}

std::wstring IniStr(const wchar_t* key, const std::wstring& def)
{
    wchar_t b[2048];
    GetPrivateProfileStringW(L"Settings", key, def.c_str(), b, _countof(b), IniPath().c_str());
    return b;
}
int IniInt(const wchar_t* key, int def) { return _wtoi(IniStr(key, std::to_wstring(def)).c_str()); }
bool IniBool(const wchar_t* key, bool def) { return IniInt(key, def ? 1 : 0) != 0; }
void IniSet(const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(L"Settings", key, v.c_str(), IniPath().c_str()); }
void IniSet(const wchar_t* key, int v) { IniSet(key, std::to_wstring(v)); }

void LoadSettings()
{
    Settings& s = g_set;
    s.port = IniStr(L"Port", L"");
    s.baud = IniInt(L"Baud", 2400);
    if (std::find(std::begin(kBauds), std::end(kBauds), s.baud) == std::end(kBauds)) s.baud = 2400;
    s.addr = IniStr(L"Address", L"254");
    s.retries = std::clamp(IniInt(L"Retries", 3), 0, 5);
    s.extra = IniInt(L"ExtraTimeout", 0);
    s.opto = IniBool(L"OpticalHead", false);
    s.mdk = IniBool(L"InductiveHead", false);
    s.nke = IniBool(L"ResetBeforeRead", true);
    s.allTele = IniBool(L"ReadAllTelegrams", true);
    s.autoRead = IniBool(L"ReadAfterWrite", true);
    s.page = std::clamp(IniInt(L"Page", 0), 0, PgCount - 1);
    s.scanMode = std::clamp(IniInt(L"ScanMode", 0), 0, 2);
    s.scanFrom = std::clamp(IniInt(L"ScanFrom", 0), 0, 250);
    s.scanTo = std::clamp(IniInt(L"ScanTo", 250), 0, 250);
    s.scanRead = IniBool(L"ScanReadInfo", true);
    s.scanMask = IniStr(L"ScanMask", L"FFFFFFFF");
    s.scanMan = IniStr(L"ScanManufacturer", L"");
    s.rcDif = IniInt(L"RecordType", 0);
    s.rcVif = IniInt(L"RecordUnit", 19);
    s.rcStor = IniStr(L"RecordStorage", L"0");
    s.rcTarif = IniStr(L"RecordTariff", L"0");
    s.rcSub = IniStr(L"RecordSubunit", L"0");
    s.rcVifHex = IniStr(L"RecordVifHex", L"");
    s.rcVal = IniStr(L"RecordValue", L"");
    s.rawMode = IniInt(L"RawMode", 0) ? 1 : 0;
    s.rawC = IniStr(L"RawC", L"73");
    s.rawCi = IniStr(L"RawCI", L"51");
    s.rawData = IniStr(L"RawData", L"");
    s.rawHex = IniStr(L"RawHex", L"");
    s.rawReply = IniBool(L"RawWaitReply", true);
    s.mtAllRec = IniBool(L"MeterCsvAllRecords", false);
    s.mtAutoBaud = IniBool(L"MeterAutoBaud", true);
    s.cycMin = IniInt(L"CycleMinutes", 15);
    if (std::find(std::begin(kCycleMin), std::end(kCycleMin), s.cycMin) == std::end(kCycleMin)) s.cycMin = 15;
    s.cycSel = IniBool(L"CycleSelectedOnly", false);
    s.histPath = IniStr(L"HistoryFile", L"");
    s.dgDur = std::clamp(IniInt(L"DiagLineDuration", 1), 0, (int)_countof(kLineSec) - 1);
    s.dgCount = std::clamp(IniInt(L"DiagRequests", 1), 0, (int)_countof(kQualCount) - 1);
    s.dgCompare = IniBool(L"DiagCompareBauds", false);
    s.wmPort = IniStr(L"RadioPort", L"");
    s.wmStick = std::clamp(IniInt(L"RadioStick", 0), 0, (int)wmbus::StickType::Count - 1);
    s.wmMode = std::clamp(IniInt(L"RadioMode", 0), 0, (int)wmbus::LinkMode::Count - 1);
    s.rlChan = std::clamp(IniInt(L"RelayChannel", 0), 0, 4);
    s.lang = IniStr(L"Language", L"auto");
    s.theme = ParseThemeMode(IniStr(L"Theme", L"system"));
    s.x = IniInt(L"X", INT_MIN);
    s.y = IniInt(L"Y", INT_MIN);
    s.w = IniInt(L"Width", 0);
    s.h = IniInt(L"Height", 0);
    s.maximized = IniBool(L"Maximized", false);
}

void SaveSettings()
{
    const Settings& s = g_set;
    IniSet(L"Port", s.port);
    IniSet(L"Baud", s.baud);
    IniSet(L"Address", s.addr);
    IniSet(L"Retries", s.retries);
    IniSet(L"ExtraTimeout", s.extra);
    IniSet(L"OpticalHead", s.opto);
    IniSet(L"InductiveHead", s.mdk);
    IniSet(L"ResetBeforeRead", s.nke);
    IniSet(L"ReadAllTelegrams", s.allTele);
    IniSet(L"ReadAfterWrite", s.autoRead);
    IniSet(L"Page", s.page);
    IniSet(L"ScanMode", s.scanMode);
    IniSet(L"ScanFrom", s.scanFrom);
    IniSet(L"ScanTo", s.scanTo);
    IniSet(L"ScanReadInfo", s.scanRead);
    IniSet(L"ScanMask", s.scanMask);
    IniSet(L"ScanManufacturer", s.scanMan);
    IniSet(L"RecordType", s.rcDif);
    IniSet(L"RecordUnit", s.rcVif);
    IniSet(L"RecordStorage", s.rcStor);
    IniSet(L"RecordTariff", s.rcTarif);
    IniSet(L"RecordSubunit", s.rcSub);
    IniSet(L"RecordVifHex", s.rcVifHex);
    IniSet(L"RecordValue", s.rcVal);
    IniSet(L"RawMode", s.rawMode);
    IniSet(L"RawC", s.rawC);
    IniSet(L"RawCI", s.rawCi);
    IniSet(L"RawData", s.rawData);
    IniSet(L"RawHex", s.rawHex);
    IniSet(L"RawWaitReply", s.rawReply);
    IniSet(L"MeterCsvAllRecords", s.mtAllRec);
    IniSet(L"MeterAutoBaud", s.mtAutoBaud);
    IniSet(L"CycleMinutes", s.cycMin);
    IniSet(L"CycleSelectedOnly", s.cycSel);
    IniSet(L"HistoryFile", s.histPath);
    IniSet(L"DiagLineDuration", s.dgDur);
    IniSet(L"DiagRequests", s.dgCount);
    IniSet(L"DiagCompareBauds", s.dgCompare);
    IniSet(L"RadioPort", s.wmPort);
    IniSet(L"RadioStick", s.wmStick);
    IniSet(L"RadioMode", s.wmMode);
    IniSet(L"RelayChannel", s.rlChan);
    IniSet(L"Language", s.lang);
    IniSet(L"Theme", ThemeModeName(s.theme));
    if (s.x != INT_MIN) {
        IniSet(L"X", s.x);
        IniSet(L"Y", s.y);
        IniSet(L"Width", s.w);
        IniSet(L"Height", s.h);
    }
    IniSet(L"Maximized", s.maximized);
}

void ResolveLanguage()
{
    std::wstring l = g_set.lang;
    wchar_t env[16];
    if (GetEnvironmentVariableW(L"MBCB_LANG", env, _countof(env))) l = env;     // nur fuer Tests
    if (_wcsicmp(l.c_str(), L"de") == 0) g_de = true;
    else if (_wcsicmp(l.c_str(), L"en") == 0) g_de = false;
    else g_de = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    port::SetLanguage(g_de);                    // Fehlertexte der Gateways
}

// ----------------------------------------------------------------------- Hersteller und Geraete

const wchar_t* ManufacturerName(const std::wstring& code)
{
    struct M { const wchar_t* c; const wchar_t* n; };
    static const M tab[] = {
        { L"ABB", L"ABB" }, { L"ACW", L"Itron (Actaris)" }, { L"AMT", L"Aquametro" }, { L"APA", L"Apator" }, { L"BEC", L"Berg" },
        { L"DME", L"Diehl Metering" }, { L"DZG", L"DZG Metering" }, { L"EFE", L"Engelmann" }, { L"ELS", L"Elster" }, { L"ELV", L"Elvaco" },
        { L"EMH", L"EMH metering" }, { L"EMU", L"EMU Elektronik" }, { L"GMC", L"GMC-I Messtechnik" }, { L"GWF", L"GWF" },
        { L"HYD", L"Hydrometer" }, { L"ISK", L"Iskraemeco" }, { L"ITW", L"Itron" }, { L"KAM", L"Kamstrup" }, { L"KST", L"Kundo SystemTechnik" },
        { L"LSE", L"Landis & Staefa" }, { L"LUG", L"Landis+Gyr" }, { L"MAD", L"Maddalena" }, { L"NZR", L"NZR" }, { L"QDS", L"Qundis" },
        { L"REL", L"Relay" }, { L"SBC", L"Saia-Burgess" }, { L"SEN", L"Sensus" }, { L"SLB", L"Schlumberger" }, { L"SON", L"Sontex" },
        { L"SPX", L"Sensus (Spanner-Pollux)" }, { L"TCH", L"Techem" }, { L"ZRI", L"Zenner" }, { L"ZRM", L"Zenner" },
    };
    for (const M& m : tab)
        if (code == m.c) return m.n;
    return nullptr;
}

std::wstring ManText(uint16_t man)
{
    std::wstring c = mbus::ManufacturerString(man);
    const wchar_t* n = ManufacturerName(c);
    return n ? c + L" (" + n + L")" : c;
}

// Relay-Geraete erkennt das Vorbild an der oberen Haelfte des Versionsbytes
std::wstring DeviceName(const mbus::Header& h)
{
    if (!h.present || h.fixed || mbus::ManufacturerString(h.man) != L"REL") return {};
    const wchar_t* n = nullptr;
    switch (h.version >> 4) {
    case 0x0: n = L"PadPuls M1"; break;
    case 0x1: n = L"PadPuls M4"; break;
    case 0x2: n = L"PadIn4"; break;
    case 0x3: n = L"AnDi4"; break;
    case 0x4: n = L"PadPuls M2"; break;
    case 0x5: n = L"PadPuls M2W"; break;
    case 0x9: n = L"CS-M-Bus"; break;
    }
    if (!n) return {};
    return Fmt(TR("Relay %s (erkannt an Version %02X)", "Relay %s (identified by version %02X)"), n, h.version);
}

// ----------------------------------------------------------------------- Steuerelemente anlegen

HWND Make(const wchar_t* cls, DWORD style, int id, int page, std::function<std::wstring()> text = nullptr, DWORD ex = 0)
{
    HWND h = CreateWindowExW(ex, cls, L"", WS_CHILD | style | ((page < 0 || page == g_page) ? WS_VISIBLE : 0), 0, 0, 10, 10, g_wnd,
                             (HMENU)(INT_PTR)id, g_inst, nullptr);
    g_ctl.push_back({ h, page, std::move(text) });
    return h;
}
HWND Label(int page, std::function<std::wstring()> t, DWORD extra = SS_CENTERIMAGE)
{
    return Make(WC_STATICW, SS_LEFT | SS_NOPREFIX | extra, 0, page, std::move(t));
}
HWND Edit(int page, int id, DWORD extra = 0) { return Make(WC_EDITW, WS_TABSTOP | ES_AUTOHSCROLL | extra, id, page, nullptr, WS_EX_CLIENTEDGE); }
HWND Combo(int page, int id) { return Make(WC_COMBOBOXW, WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, id, page); }
HWND Button(int page, int id, std::function<std::wstring()> t) { return Make(WC_BUTTONW, WS_TABSTOP | BS_PUSHBUTTON, id, page, std::move(t)); }
HWND Check(int page, int id, std::function<std::wstring()> t) { return Make(WC_BUTTONW, WS_TABSTOP | BS_AUTOCHECKBOX, id, page, std::move(t)); }
HWND Radio(int page, int id, std::function<std::wstring()> t) { return Make(WC_BUTTONW, WS_TABSTOP | BS_RADIOBUTTON, id, page, std::move(t)); }
HWND List(int page, int id, DWORD style)
{
    HWND h = Make(WC_LISTVIEWW, WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | style, id, page, nullptr, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    return h;
}

void AddTip(HWND ctl, std::function<std::wstring()> text)
{
    // Text wird bei Bedarf abgefragt (LPSTR_TEXTCALLBACK), damit der Sprachwechsel greift
    TTTOOLINFOW ti{ sizeof ti };
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g_wnd;
    ti.uId = (UINT_PTR)ctl;
    ti.lpszText = LPSTR_TEXTCALLBACKW;
    SendMessageW(u.tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    SetPropW(ctl, L"MBCB.Tip", (HANDLE) new std::function<std::wstring()>(std::move(text)));
}

void AddColumn(HWND lv, int i, int width, int fmt = LVCFMT_LEFT)
{
    LVCOLUMNW c{};
    c.mask = LVCF_WIDTH | LVCF_FMT | LVCF_TEXT;
    c.fmt = fmt;
    c.cx = S(width);
    c.pszText = (LPWSTR)L"";
    ListView_InsertColumn(lv, i, &c);
}

void SetColumns(HWND lv, const std::vector<const wchar_t*>& names)
{
    for (int i = 0; i < (int)names.size(); ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT;
        c.pszText = (LPWSTR)names[i];
        ListView_SetColumn(lv, i, &c);
    }
}

void SetCell(HWND lv, int row, int col, const std::wstring& s)
{
    if (col == 0) {
        LVITEMW it{};
        it.mask = LVIF_TEXT;
        it.iItem = row;
        it.pszText = (LPWSTR)s.c_str();
        ListView_InsertItem(lv, &it);
    } else {
        ListView_SetItemText(lv, row, col, (LPWSTR)s.c_str());
    }
}

// ----------------------------------------------------------------------- Auswahllisten

struct DifType { uint8_t dif; int len; bool bcd; const wchar_t *de, *en; };
const DifType kDif[] = {
    { 0x0C, 4, true, L"8 Ziffern BCD (DIF 0C)", L"8-digit BCD (DIF 0C)" },
    { 0x0E, 6, true, L"12 Ziffern BCD (DIF 0E)", L"12-digit BCD (DIF 0E)" },
    { 0x0B, 3, true, L"6 Ziffern BCD (DIF 0B)", L"6-digit BCD (DIF 0B)" },
    { 0x0A, 2, true, L"4 Ziffern BCD (DIF 0A)", L"4-digit BCD (DIF 0A)" },
    { 0x09, 1, true, L"2 Ziffern BCD (DIF 09)", L"2-digit BCD (DIF 09)" },
    { 0x04, 4, false, L"Ganzzahl 32 Bit (DIF 04)", L"Integer 32 bit (DIF 04)" },
    { 0x02, 2, false, L"Ganzzahl 16 Bit (DIF 02)", L"Integer 16 bit (DIF 02)" },
    { 0x01, 1, false, L"Ganzzahl 8 Bit (DIF 01)", L"Integer 8 bit (DIF 01)" },
    { 0x03, 3, false, L"Ganzzahl 24 Bit (DIF 03)", L"Integer 24 bit (DIF 03)" },
    { 0x06, 6, false, L"Ganzzahl 48 Bit (DIF 06)", L"Integer 48 bit (DIF 06)" },
    { 0x07, 8, false, L"Ganzzahl 64 Bit (DIF 07)", L"Integer 64 bit (DIF 07)" },
};

// Einheiten wie im Vorbild: VIF 00..1F, Heizkostenverteiler, beliebige VIF, dazu eigene VIF in Hex
int VifCount() { return 32 + 3; }
int VifCode(int i) { return i < 32 ? i : i == 32 ? 0x6E : i == 33 ? 0x7E : -1; }
std::wstring VifLabel(int i)
{
    static const wchar_t* steps[4][8] = {
        { L"1 mWh", L"10 mWh", L"100 mWh", L"1 Wh", L"10 Wh", L"100 Wh", L"1 kWh", L"10 kWh" },
        { L"1 J", L"10 J", L"100 J", L"1 kJ", L"10 kJ", L"100 kJ", L"1 MJ", L"10 MJ" },
        { L"1 ml", L"10 ml", L"100 ml", L"1 l", L"10 l", L"100 l", L"1 m³", L"10 m³" },
        { L"1 g", L"10 g", L"100 g", L"1 kg", L"10 kg", L"100 kg", L"1 t", L"10 t" },
    };
    if (i < 32) {
        const wchar_t* g = (i < 16) ? TR("Energie", "Energy") : (i < 24) ? TR("Volumen", "Volume") : TR("Masse", "Mass");
        return Fmt(L"%s %s   (VIF %02X)", g, steps[i / 8][i % 8], i);
    }
    if (i == 32) return TR("Heizkostenverteiler-Einheiten   (VIF 6E)", "H.C.A. units   (VIF 6E)");
    if (i == 33) return TR("beliebige Größe   (VIF 7E)", "any quantity   (VIF 7E)");
    return TR("eigene VIF/VIFE in Hex …", "own VIF/VIFE in hex …");
}

struct ResetSub { int code; const wchar_t *de, *en; };
const ResetSub kReset[] = {
    { -1, L"ohne Subcode", L"without subcode" },
    { 0x00, L"00 – alles", L"00 – all" },
    { 0x10, L"10 – Benutzerdaten", L"10 – user data" },
    { 0x20, L"20 – einfache Abrechnung (kurzes Telegramm)", L"20 – simple billing (short telegram)" },
    { 0x30, L"30 – erweiterte Abrechnung (langes Telegramm)", L"30 – enhanced billing (long telegram)" },
    { 0x40, L"40 – Mehrtarif-Abrechnung", L"40 – multi-tariff billing" },
    { 0x50, L"50 – Momentanwerte", L"50 – instantaneous values" },
    { 0x60, L"60 – Lastmanagement", L"60 – load management" },
    { 0x80, L"80 – Installation und Inbetriebnahme", L"80 – installation and startup" },
    { 0x90, L"90 – Test", L"90 – testing" },
    { 0xA0, L"A0 – Kalibrierung", L"A0 – calibration" },
    { 0xB0, L"B0 – Herstellung", L"B0 – manufacturing" },
    { 0xC0, L"C0 – Entwicklung", L"C0 – development" },
    { 0xD0, L"D0 – Selbsttest", L"D0 – self-test" },
};

void FillCombos()
{
    auto refill = [](HWND cb, int count, const std::function<std::wstring(int)>& text) {
        int sel = ComboSel(cb);
        SendMessageW(cb, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < count; ++i) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)text(i).c_str());
        if (sel >= 0) SendMessageW(cb, CB_SETCURSEL, sel, 0);
    };
    refill(u.baud, _countof(kBauds), [](int i) { return std::to_wstring(kBauds[i]); });
    refill(u.idBaud, _countof(kBauds), [](int i) { return std::to_wstring(kBauds[i]); });
    refill(u.mtBaud, _countof(kBauds), [](int i) { return std::to_wstring(kBauds[i]); });
    refill(u.mtCycMin, _countof(kCycleMin), [](int i) {
        const int m = kCycleMin[i];
        if (m < 60) return m == 1 ? std::wstring(TR("1 Minute", "1 minute")) : Fmt(TR("%d Minuten", "%d minutes"), m);
        return m == 60 ? std::wstring(TR("1 Stunde", "1 hour")) : Fmt(TR("%d Stunden", "%d hours"), m / 60);
    });
    refill(u.retries, 6, [](int i) { return std::to_wstring(i); });
    refill(u.dgDur, _countof(kLineSec), [](int i) {
        const int s = kLineSec[i];
        return s < 60 ? Fmt(L"%d s", s) : s < 3600 ? Fmt(L"%d min", s / 60) : Fmt(TR("%d Std.", "%d h"), s / 3600);
    });
    refill(u.dgCount, _countof(kQualCount), [](int i) { return Fmt(TR("%d Abfragen", "%d requests"), kQualCount[i]); });
    refill(u.dgSim, (int)port::SimFault::Count, [](int i) {
        static const wchar_t* de[] = { L"kein Fehler", L"Störimpulse auf der Leitung", L"Kurzschluss am Bus (Dauerpegel 0)", L"lange Leitung (Zähler 1 auf 9600 Baud)",
                                       L"langsamer Zähler (Zähler 2)", L"falsche Baudrate (Zähler 3 auf 300 Baud)", L"Wackelkontakt (Zähler 4)",
                                       L"nur ein Zähler am Bus (Adresse 2)", L"andere Zentrale fragt am Bus" };
        static const wchar_t* en[] = { L"no fault", L"interference on the line", L"short circuit on the bus (permanent 0 level)", L"long line (meter 1 at 9600 baud)",
                                       L"slow meter (meter 2)", L"wrong baud rate (meter 3 at 300 baud)", L"loose contact (meter 4)",
                                       L"only one meter on the bus (address 2)", L"another central unit asks on the bus" };
        static_assert(_countof(de) == (size_t)port::SimFault::Count && _countof(en) == (size_t)port::SimFault::Count, "ein Name je Fehlerbild");
        return std::wstring(g_de ? de[i] : en[i]);
    });
    refill(u.extra, _countof(kExtra), [](int i) { return Fmt(L"%d ms", kExtra[i]); });
    refill(u.rcDif, _countof(kDif), [](int i) { return std::wstring(g_de ? kDif[i].de : kDif[i].en); });
    refill(u.rcVif, VifCount(), [](int i) { return VifLabel(i); });
    refill(u.cmResetSub, _countof(kReset), [](int i) { return std::wstring(g_de ? kReset[i].de : kReset[i].en); });
    g_medCodes.clear();
    g_medCodes.push_back(0xFF);
    for (int m = 0; m <= 0x36; ++m) {
        std::wstring n = mbus::MediumName((uint8_t)m, true);
        if (n.rfind(L"reserviert", 0) == 0) continue;
        g_medCodes.push_back((uint8_t)m);
    }
    refill(u.idMed, (int)g_medCodes.size(), [](int i) {
        if (i == 0) return std::wstring(TR("unverändert", "unchanged"));
        return Fmt(L"%02X – %s", g_medCodes[i], mbus::MediumName(g_medCodes[i], g_de).c_str());
    });
    g_rlMed.assign(g_medCodes.begin() + 1, g_medCodes.end());
    refill(u.rlMed, (int)g_rlMed.size(), [](int i) { return Fmt(L"%02X – %s", g_rlMed[i], mbus::MediumName(g_rlMed[i], g_de).c_str()); });
    refill(u.rlUnit, (int)relay::Units().size(), [](int i) {
        const uint8_t v = relay::Units()[i].vif;
        return Fmt(L"%s   (VIF %02X)", relay::UnitText(v).c_str(), v);
    });
    refill(u.rlChan, 5, [](int i) { return i == 0 ? std::wstring(TR("automatisch", "automatic")) : Fmt(TR("Eingang %d", "input %d"), i); });
    refill(u.gwMode, 2, [](int i) {
        return std::wstring(i == 0 ? TR("transparent (Baudrate im Gateway)", "transparent (baud rate in the gateway)")
                                   : TR("RFC 2217 (stellt die Baudrate selbst ein)", "RFC 2217 (sets the baud rate itself)"));
    });
    refill(u.wmStick, (int)wmbus::StickType::Count, [](int i) { return wmbus::StickName((wmbus::StickType)i); });
    refill(u.wmMode, (int)wmbus::LinkMode::Count, [](int i) { return wmbus::LinkModeName((wmbus::LinkMode)i, g_de); });
}

int DropWidth(HWND cb, const std::vector<port::PortInfo>& ports)
{
    HDC dc = GetDC(cb);
    HGDIOBJ old = SelectObject(dc, g_fUi);
    int w = 0;
    for (const auto& p : ports) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, p.label.c_str(), (int)p.label.size(), &sz);
        w = std::max(w, (int)sz.cx);
    }
    SelectObject(dc, old);
    ReleaseDC(cb, dc);
    return w + S(30);
}

int FindPort(const std::vector<port::PortInfo>& list, const std::wstring& name)
{
    for (int i = 0; i < (int)list.size(); ++i)
        if (_wcsicmp(list[i].name.c_str(), name.c_str()) == 0) return i;
    return -1;
}

// COM-Anschluss, der gerade nicht vorhanden ist (abgezogen oder an diesem PC nie da gewesen)
bool PortMissing(const std::wstring& name)
{
    return !name.empty() && !port::IsSimulator(name) && !port::IsNetwork(name) && FindPort(g_com, name) < 0;
}

// Anschlussliste in die Auswahl eintragen und want waehlen. Fehlt er, bleibt er als "nicht angeschlossen" gewaehlt: Auf einen
// anderen Anschluss oder den Simulator wechselt nur der Benutzer, sonst kaemen die Werte unbemerkt von einem anderen Bus.
// none: Auswahl, solange noch nichts gewaehlt ist (-1 = keine)
void FillPortCombo(HWND cb, std::vector<port::PortInfo>& list, const std::wstring& want, int none)
{
    int pick = want.empty() ? none : FindPort(list, want);
    if (pick < 0 && !want.empty()) {
        list.insert(list.begin(), { want, want + TR(" – nicht angeschlossen", " – not connected") });
        pick = 0;
    }
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    for (const port::PortInfo& pi : list) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)pi.label.c_str());
    SendMessageW(cb, CB_SETCURSEL, pick, 0);
    // aufgeklappte Liste so breit, dass lange Geraetenamen ganz lesbar sind
    SendMessageW(cb, CB_SETDROPPEDWIDTH, DropWidth(cb, list), 0);
}

// Funkstick: dieselben COM-Anschluesse wie oben, dazu der Funk-Simulator (Standard, solange nichts gewaehlt ist)
void FillRadioPorts()
{
    if (!u.wmPort) return;
    const int sel = ComboSel(u.wmPort);
    const std::wstring want = sel >= 0 && sel < (int)g_radioPorts.size() ? g_radioPorts[sel].name : g_set.wmPort;
    g_radioPorts = g_com;
    g_radioPorts.push_back({ L"SIM", TR("SIM – Funk-Simulator (Beispielzähler)", "SIM – radio simulator (sample meters)") });
    FillPortCombo(u.wmPort, g_radioPorts, want, (int)g_radioPorts.size() - 1);
}

void FillPorts()
{
    std::wstring want = g_set.port;             // zuletzt gewaehlter Anschluss (kommt z. B. nach dem Wiedereinstecken zurueck)
    const int none = g_ports.empty() && want.empty() ? 0 : -1;       // nur beim ersten Start ist der erste Anschluss vorgewaehlt
    g_com = port::Enumerate();
    g_ports = g_com;
    for (const Gateway& g : g_gws) g_ports.push_back({ port::NetworkName(g.a), GatewayLabel(g) });     // Seite "Netzwerk-Gateways"
    if (port::IsNetwork(want) && FindPort(g_ports, want) < 0) want.clear();                            // Gateway aus der Liste entfernt
    g_ports.push_back({ L"SIM", TR("SIM – Simulator (ohne Zähler ausprobieren)", "SIM – simulator (try without a meter)") });
    FillPortCombo(u.port, g_ports, want, none);
    const int pick = ComboSel(u.port);
    g_set.port = pick >= 0 ? g_ports[pick].name : std::wstring();
    FillRadioPorts();
}

// Name des oben gewaehlten Anschlusses, leer = keiner gewaehlt
std::wstring TopPortName()
{
    const int pi = ComboSel(u.port);
    return pi >= 0 && pi < (int)g_ports.size() ? g_ports[pi].name : std::wstring();
}

// ----------------------------------------------------------------------- Protokoll und Statuszeile

void SetStatus(int part, const std::wstring& s) { SendMessageW(u.status, SB_SETTEXTW, part, (LPARAM)s.c_str()); }

std::wstring Stamp()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Fmt(L"%02d:%02d:%02d.%03d", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
}

void AppendLog(mbus::LogKind k, const std::wstring& text, const std::wstring& stamp)
{
    static const wchar_t* mark[] = { L"  ", L"\u2192 ", L"\u2190 ", L"! ", L"\u00D7 " };
    std::wstring line = stamp + L"  " + mark[(int)k] + text + L"\r\n";
    int len = GetWindowTextLengthW(u.log);
    if (len > 400000) {                                  // aelteren Teil abschneiden
        int cut = (int)SendMessageW(u.log, EM_LINEINDEX, (WPARAM)SendMessageW(u.log, EM_LINEFROMCHAR, 100000, 0) + 1, 0);
        SendMessageW(u.log, EM_SETSEL, 0, cut);
        SendMessageW(u.log, EM_REPLACESEL, FALSE, (LPARAM)L"");
        len = GetWindowTextLengthW(u.log);
    }
    SendMessageW(u.log, EM_SETSEL, len, len);
    SendMessageW(u.log, EM_REPLACESEL, FALSE, (LPARAM)line.c_str());
}
void LogUi(mbus::LogKind k, const std::wstring& text) { AppendLog(k, text, Stamp()); }

struct LogMsg { mbus::LogKind kind; std::wstring text, stamp; };
void PostLog(mbus::LogKind k, const std::wstring& s) { PostMessageW(g_wnd, WM_APP_LOG, 0, (LPARAM) new LogMsg{ k, s, Stamp() }); }
void PostFound(const mbus::Found& f) { PostMessageW(g_wnd, WM_APP_FOUND, 0, (LPARAM) new mbus::Found(f)); }
void PostProgress(int pos, int max, const std::wstring& t)
{
    PostMessageW(g_wnd, WM_APP_PROGRESS, MAKEWPARAM(pos, max), (LPARAM) new std::wstring(t));
}

// ----------------------------------------------------------------------- Seiten

void UpdatePreview();
void UpdateDiagSim();

void ShowPage(int p)
{
    if (p < 0 || p >= PgCount) return;
    g_page = p;
    g_set.page = p;
    for (const Ctl& c : g_ctl)
        if (c.page >= 0) ShowWindow(c.h, c.page == p ? SW_SHOWNA : SW_HIDE);
    UpdatePreview();
    UpdateDiagSim();
    if (ListView_GetNextItem(u.nav, -1, LVNI_SELECTED) != NavRow(p)) {
        ListView_SetItemState(u.nav, NavRow(p), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

bool AnyNeedsDriver()
{
    for (const auto& a : g_adapters)
        if (a.NeedsDriver()) return true;
    return false;
}

// Seitenleiste: Warnzeichen, solange ein Adapter keinen Treiber hat
void UpdateNavDriverMark()
{
    std::wstring s = TR("Adapter und Treiber", "Adapters and drivers");
    if (AnyNeedsDriver()) s += L"  (!)";
    ListView_SetItemText(u.nav, NavRow(PgDrivers), 0, (LPWSTR)s.c_str());
}

void FillNav()
{
    ListView_DeleteAllItems(u.nav);
    const wchar_t* names[PgCount] = {
        TR("Auslesen", "Read"), TR("Bus durchsuchen", "Scan bus"), TR("Zählerliste", "Meter list"), TR("Adresse und Kennung", "Address and ID"),
        TR("Befehle", "Commands"), TR("Datensatz schreiben", "Write record"), TR("Eigenes Telegramm", "Own telegram"),
        TR("Adapter und Treiber", "Adapters and drivers"), TR("Fehlersuche", "Troubleshooting"), TR("Netzwerk-Gateways", "Network gateways"),
        TR("Impulsadapter (Relay)", "Pulse adapters (Relay)"), TR("Funkzähler (wM-Bus)", "Radio meters (wM-Bus)"),
    };
    for (int r = 0; r < PgCount; ++r) SetCell(u.nav, r, 0, names[kNavOrder[r]]);
    UpdateNavDriverMark();
    ListView_SetItemState(u.nav, NavRow(g_page), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

std::wstring InfoText()
{
    if (g_tele.empty())
        return TR("Noch nichts gelesen. Oben Anschluss und Adresse wählen, dann „Lesen“ (F5).\n"
                  "Ohne Zähler: Anschluss „SIM – Simulator“ wählen; dort antworten Geräte an den Adressen 1 bis 4.",
                  "Nothing read yet. Choose port and address above, then “Read” (F5).\n"
                  "Without a meter: choose the port “SIM – simulator”; devices answer at addresses 1 to 4.");
    const mbus::Header& h = g_tele[0].h;
    size_t nrec = 0;
    for (auto& t : g_tele) nrec += t.records.size();
    std::wstring s;
    if (h.present)
        s = Fmt(TR("Kennnummer %s      Hersteller %s      Version %s      Medium %02X – %s", "ID %s      Manufacturer %s      Version %s      Medium %02X – %s"),
                h.idText.c_str(), h.fixed ? L"–" : ManText(h.man).c_str(), h.fixed ? L"–" : Fmt(L"%02X", h.version).c_str(), h.medium,
                mbus::MediumName(h.medium, g_de, h.fixed).c_str());
    else
        s = TR("Antwort ohne Kennnummer (kurzer oder fehlender Datenkopf)", "Reply without ID (short or missing header)");
    s += L"\n" + Fmt(TR("Zugriffsnummer %u      Status %02X – %s      %u Telegramm(e), %u Datensätze", "Access number %u      Status %02X – %s      %u telegram(s), %u records"),
                     h.access, h.status, mbus::StatusText(h.status, g_de, h.fixed).c_str(), (unsigned)g_tele.size(), (unsigned)nrec);
    std::wstring dev = DeviceName(h);
    if (!dev.empty()) s += L"\n" + std::wstring(TR("Gerät: ", "Device: ")) + dev;
    for (auto& t : g_tele)
        if (!t.error.empty()) {
            s += L"\n" + std::wstring(TR("Hinweis: ", "Note: ")) + t.error;
            break;
        }
    return s;
}

void FillRecords()
{
    SendMessageW(u.records, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.records);
    int row = 0;
    for (size_t ti = 0; ti < g_tele.size(); ++ti) {
        const mbus::Telegram& t = g_tele[ti];
        for (const mbus::Record& r : t.records) {
            SetCell(u.records, row, 0, std::to_wstring(row + 1));
            SetCell(u.records, row, 1, r.name);
            SetCell(u.records, row, 2, r.value);
            SetCell(u.records, row, 3, r.unit);
            SetCell(u.records, row, 4, mbus::FunctionName(r.function, g_de));
            SetCell(u.records, row, 5, std::to_wstring(r.storage));
            SetCell(u.records, row, 6, std::to_wstring(r.tariff));
            SetCell(u.records, row, 7, std::to_wstring(r.subunit));
            SetCell(u.records, row, 8, r.note);
            if (!r.dib.empty()) SetCell(u.records, row, 9, mbus::HexString(r.dib) + L" | " + mbus::HexString(r.vib));      // feste Struktur: ohne
            SetCell(u.records, row, 10, mbus::HexString(r.data));
            ++row;
        }
        if (!t.manufacturerData.empty()) {
            SetCell(u.records, row, 0, std::to_wstring(row + 1));
            SetCell(u.records, row, 1, TR("Herstellerdaten", "Manufacturer data"));
            SetCell(u.records, row, 2, Fmt(TR("%u Byte", "%u bytes"), (unsigned)t.manufacturerData.size()));
            SetCell(u.records, row, 9, t.moreFollows ? L"1F" : L"0F");
            SetCell(u.records, row, 10, mbus::HexString(t.manufacturerData));
            ++row;
        }
    }
    SendMessageW(u.records, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(u.records, nullptr, TRUE);
    SetWindowTextW(u.info, InfoText().c_str());
}

std::wstring FoundText(const mbus::Found& f, int col)
{
    bool sec = f.haveSec || f.viaSecondary;
    switch (col) {
    case 0: return std::to_wstring(f.primary);
    case 1: return sec ? mbus::BcdId(f.sec.id) : L"–";
    case 2: return sec && f.sec.man != 0xFFFF ? ManText(f.sec.man) : L"–";
    case 3: return sec && f.sec.version != 0xFF ? Fmt(L"%02X", f.sec.version) : L"–";
    case 4: return sec && f.sec.medium != 0xFF ? Fmt(L"%02X – %s", f.sec.medium, mbus::MediumName(f.sec.medium, g_de, f.sec.man == 0xFFFF).c_str()) : L"–";
    default: return f.note;
    }
}

void AddFoundRow(const mbus::Found& f)
{
    int row = ListView_GetItemCount(u.scList);
    for (int c = 0; c < 6; ++c) SetCell(u.scList, row, c, FoundText(f, c));
}

void FillAdapters();
void FillMeters();
void UpdateCycleUi();
void FillFindings();
void FillGateways();
void RedecodeRadio();
void ShowRelayState();
void UpdateRelayPreview();
void UpdateRelayButtons(bool busy);
void UpdateRadioButtons();
std::wstring RadioIdleText();

void UpdateTexts()
{
    for (const Ctl& c : g_ctl)
        if (c.text) SetWindowTextW(c.h, c.text().c_str());
    SetColumns(u.mtList, { L"Name", TR("Ort", "Location"), TR("Adresse", "Address"), L"Baud", TR("Kennnummer", "ID"), TR("Hersteller", "Manufacturer"),
                           L"Medium", TR("Größe", "Quantity"), TR("Zählerstand", "Reading"), TR("Einheit", "Unit"), TR("Stichtagswert", "Due-date value"),
                           TR("Stichtag", "Due date"), TR("Gelesen", "Read at"), TR("Erfolg", "Success"), TR("Antwortzeit", "Reply time"), L"Status" });
    FillMeters();
    SetColumns(u.dgList, { TR("Bewertung", "Rating"), TR("Prüfung", "Check"), TR("Ergebnis", "Result") });
    FillFindings();
    SetColumns(u.records, { L"Nr", TR("Größe", "Quantity"), TR("Wert", "Value"), TR("Einheit", "Unit"), TR("Funktion", "Function"),
                            TR("Speicher", "Storage"), TR("Tarif", "Tariff"), TR("Untereinh.", "Subunit"), TR("Zusatz", "Extension"),
                            L"DIF | VIF", TR("Daten (hex)", "Data (hex)") });
    SetColumns(u.scList, { TR("Primär", "Primary"), TR("Kennnummer", "ID"), TR("Hersteller", "Manufacturer"), L"Version", L"Medium",
                           TR("Hinweis", "Note") });
    SetColumns(u.drList, { TR("Anschluss", "Port"), TR("Gerät", "Device"), TR("Baustein", "Chip"), L"USB-ID", TR("Treiber", "Driver"),
                           TR("Zustand", "State"), TR("Energiesparen", "Power saving") });
    SetColumns(u.gwList, { L"Name", TR("Adresse", "Address"), L"Port", TR("Betriebsart", "Mode"), TR("Verbindungstest", "Connection test") });
    SetColumns(u.wmList, { TR("Kennnummer", "ID"), TR("Hersteller", "Manufacturer"), TR("Gerät", "Device"), TR("Zählerstand", "Reading"),
                           TR("Verschlüsselung", "Encryption"), TR("Empfang", "Signal"), TR("Anzahl", "Count"), TR("Zuletzt", "Last") });
    SetColumns(u.wmRecs, { L"Nr", TR("Größe", "Quantity"), TR("Wert", "Value"), TR("Einheit", "Unit"), TR("Funktion", "Function"),
                           TR("Speicher", "Storage"), TR("Tarif", "Tariff"), TR("Zusatz", "Extension") });
    FillCombos();
    FillNav();
    // Simulator-Eintrag der Portliste uebersetzen
    if (!g_ports.empty()) FillPorts();
    FillAdapters();
    FillRecords();
    SendMessageW(u.scList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.scList);
    for (const auto& f : g_found) AddFoundRow(f);
    SendMessageW(u.scList, WM_SETREDRAW, TRUE, 0);
    g_cyc.info.clear();
    UpdateCycleUi();
    FillGateways();
    RedecodeRadio();
    ShowRelayState();
    UpdateRelayPreview();
    UpdateRadioButtons();
    if (!g_radio) SetWindowTextW(u.wmStatus, RadioIdleText().c_str());
}

// ----------------------------------------------------------------------- Datensatz bauen

using mbus::ParseUInt;

bool BuildRecord(Bytes& out, std::wstring& err)
{
    out.clear();
    int di = ComboSel(u.rcDif);
    if (di < 0 || di >= (int)_countof(kDif)) di = 0;
    const DifType& dt = kDif[di];
    unsigned long long stor, tar, sub;
    if (!ParseUInt(GetText(u.rcStor), stor, 0x1FFFFFFFFULL) || !ParseUInt(GetText(u.rcTarif), tar, 0xFFFFF) || !ParseUInt(GetText(u.rcSub), sub, 0x3FF)) {
        err = TR("Speicher, Tarif und Untereinheit müssen ganze Zahlen ab 0 sein.", "Storage, tariff and subunit must be whole numbers from 0.");
        return false;
    }
    out.push_back((uint8_t)(dt.dif | ((stor & 1) << 6)));
    unsigned long long s = stor >> 1, t = tar, n = sub;
    int dife = 0;
    while (s || t || n) {
        if (++dife > 10) {
            err = TR("Zu viele DIFE.", "Too many DIFEs.");
            return false;
        }
        out.back() |= 0x80;
        out.push_back((uint8_t)((s & 15) | ((t & 3) << 4) | ((n & 1) << 6)));
        s >>= 4;
        t >>= 2;
        n >>= 1;
    }
    int vi = ComboSel(u.rcVif);
    int code = VifCode(vi);
    if (code >= 0) {
        out.push_back((uint8_t)code);
    } else {
        Bytes v;
        if (!mbus::ParseHex(GetText(u.rcVifHex), v) || v.empty()) {
            err = TR("Eigene VIF bitte als Hexbytes eingeben, z. B. 13 oder FD 48.", "Please enter the own VIF as hex bytes, e.g. 13 or FD 48.");
            return false;
        }
        for (size_t i = 0; i + 1 < v.size(); ++i)
            if (!(v[i] & 0x80)) {
                err = TR("Bei mehreren VIF-Bytes muss in allen außer dem letzten das Erweiterungsbit (80) gesetzt sein.",
                         "With several VIF bytes, all but the last must have the extension bit (80) set.");
                return false;
            }
        if (v.back() & 0x80) {
            err = TR("Im letzten VIF-Byte darf das Erweiterungsbit (80) nicht gesetzt sein.", "The last VIF byte must not have the extension bit (80) set.");
            return false;
        }
        out.insert(out.end(), v.begin(), v.end());
    }
    std::wstring val = Trim(GetText(u.rcVal));
    if (val.empty()) {
        err = TR("Bitte einen Wert eingeben.", "Please enter a value.");
        return false;
    }
    if (dt.bcd) {
        unsigned long long v;
        if (!std::all_of(val.begin(), val.end(), iswdigit) || (int)val.size() > dt.len * 2 || !ParseUInt(val, v, ~0ULL)) {
            err = Fmt(TR("Der Wert muss eine ganze Zahl mit höchstens %d Ziffern sein.", "The value must be a whole number with at most %d digits."), dt.len * 2);
            return false;
        }
        for (int i = 0; i < dt.len; ++i) {
            int lo = (int)(v % 10);
            v /= 10;
            int hi = (int)(v % 10);
            v /= 10;
            out.push_back((uint8_t)(hi << 4 | lo));
        }
    } else {
        bool neg = val[0] == L'-';
        unsigned long long v;
        unsigned long long lim = dt.len >= 8 ? ~0ULL : ((1ULL << (dt.len * 8)) - 1);
        if (!ParseUInt(neg ? val.substr(1) : val, v, neg ? (lim >> 1) + 1 : lim)) {
            err = Fmt(TR("Der Wert passt nicht in %d Bit.", "The value does not fit into %d bits."), dt.len * 8);
            return false;
        }
        if (neg) v = (unsigned long long)(-(long long)v);
        for (int i = 0; i < dt.len; ++i) out.push_back((uint8_t)(v >> (8 * i)));
    }
    return true;
}

void UpdatePreview()
{
    ShowWindow(u.rcVifHex, (g_page == PgRecord && VifCode(ComboSel(u.rcVif)) < 0) ? SW_SHOWNA : SW_HIDE);
    Bytes b;
    std::wstring err;
    SetWindowTextW(u.rcPrev, BuildRecord(b, err) ? (L"SND_UD  CI 51  " + mbus::HexString(b)).c_str() : err.c_str());
}

// ----------------------------------------------------------------------- Auftraege (laufen in eigenem Thread)

void ShowFinding();

void SetRunning(bool on)
{
    for (const Ctl& c : g_ctl) {
        // Treiber- und Funkseite laufen unabhaengig; die Impulsadapter-Knoepfe haengen vom gelesenen Modell ab
        if (c.h == u.cancel || c.page == PgDrivers || c.page == PgWmbus || c.page == PgRelay) continue;
        wchar_t cls[32];
        GetClassNameW(c.h, cls, 32);
        if (_wcsicmp(cls, WC_BUTTONW) == 0 && (GetWindowLongW(c.h, GWL_STYLE) & BS_TYPEMASK) == BS_PUSHBUTTON) {
            if (c.h == u.copy || c.h == u.csv || c.h == u.scUse || c.h == u.mtCycStart || c.h == u.mtHistOpen || c.h == u.dgReport) continue;
            EnableWindow(c.h, !on);
        }
    }
    EnableWindow(u.port, !on);
    EnableWindow(u.baud, !on);
    EnableWindow(u.dgSim, !on);
    EnableWindow(u.cancel, on);
    HMENU m = GetMenu(g_wnd);
    EnableMenuItem(m, IDM_READ, on ? MF_GRAYED : MF_ENABLED);
    UpdateRelayButtons(on);
    if (!on && g_gwTesting) EnableWindow(u.gwTest, FALSE);
    UpdateCycleUi();
    if (!on) ShowFinding();                     // Abhilfe-Knopf nur, wenn die gewaehlte Zeile eine hat
}

DWORD WINAPI JobProc(void* p)
{
    Job* j = (Job*)p;
    mbus::Master m(*j->dev, j->opt, [](mbus::LogKind k, const std::wstring& s) { PostLog(k, s); }, &g_cancel);
    std::wstring err;
    if (!m.Open(err)) {
        j->openError = err;
        j->result = Result::PortError;
        j->dev->Close();
    } else {
        j->result = j->work(m);
        j->why = m.Why();
        if (j->result == Result::Refused) j->doubt = m.Unsure();
        j->blind = j->result == Result::Ok && m.Last().blind;
        m.Close();
        if (j->result == Result::PortError) j->dev->Close();      // beim naechsten Auftrag neu oeffnen
    }
    PostMessageW(g_wnd, WM_APP_DONE, 0, 0);
    return 0;
}

// portName: fester Anschluss oder leer, dann der oben gewaehlte
bool CollectOptions(mbus::Options& o, std::wstring& portName)
{
    if (portName.empty()) portName = TopPortName();
    if (portName.empty()) {
        MsgBox(TR("Bitte einen Anschluss wählen.", "Please choose a port."), MB_OK | MB_ICONWARNING);
        return false;
    }
    int bi = ComboSel(u.baud);
    o.baud = kBauds[bi < 0 ? 3 : bi];
    o.retries = std::max(0, ComboSel(u.retries));
    o.extraTimeoutMs = kExtra[std::max(0, ComboSel(u.extra))];
    o.opto = Checked(u.opto);
    o.mdk = Checked(u.mdk);
    o.de = g_de;
    return true;
}

bool CollectTarget(mbus::Target& t, bool forRead)
{
    std::wstring err;
    if (!mbus::ParseTarget(GetText(u.addr), t, err, g_de)) {
        MsgBox(err, MB_OK | MB_ICONWARNING);
        SetFocus(u.addr);
        return false;
    }
    if (forRead && !t.secondary && t.primary == mbus::ADDR_BROADCAST) {
        MsgBox(TR("Auf Adresse 255 (Rundruf) antwortet kein Zähler. Zum Lesen eine Primäradresse, 254 oder eine Sekundäradresse eingeben.",
                  "No meter answers on address 255 (broadcast). To read, enter a primary address, 254 or a secondary address."),
               MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

bool DriverInstallRunning();

// Was gerade keinen neuen Auftrag zulaesst (leer = nichts)
std::wstring BusyWith()
{
    if (g_thread) return Fmt(TR("Es läuft schon ein Auftrag: %s.", "A job is already running: %s."), g_job ? g_job->title.c_str() : L"?");
    if (DriverInstallRunning()) return TR("Der Treiber wird gerade installiert.", "The driver is being installed right now.");
    if (g_gwTesting) return TR("Das Gateway wird gerade geprüft.", "The gateway is being tested right now.");
    return {};
}

// true: Dieser Auftrag laeuft. false: Er hat nicht begonnen, und der Benutzer weiss es (ausser bei quiet)
bool StartJob(const std::wstring& title, std::function<Result(mbus::Master&)> work, JobOpt o = {})
{
    if (const std::wstring busy = BusyWith(); !busy.empty()) {
        if (o.quiet) return false;
        if (g_thread || o.write)                 // waehrend einer Rueckfrage begonnen, z. B. vom Dauerbetrieb: nicht stillschweigend uebergehen
            MsgBox(title + (o.write ? TR(": nicht gesendet", ": not sent") : TR(": nicht gestartet", ": not started")) + L"\n\n" + busy +
                       TR(" Bitte danach noch einmal versuchen.", " Please try again afterwards."),
                   MB_OK | MB_ICONWARNING);
        else
            SetStatus(0, TR("Bitte warten: ", "Please wait: ") + busy);
        return false;
    }
    auto j = std::make_unique<Job>();
    static_cast<JobOpt&>(*j) = std::move(o);
    if (!CollectOptions(j->opt, j->port)) return false;
    if (g_radio && !port::IsSimulator(j->port) && _wcsicmp(g_radio->port.c_str(), j->port.c_str()) == 0) {
        if (!j->quiet)
            MsgBox(Fmt(TR("%s ist gerade vom Funkempfang belegt (Seite „Funkzähler“).", "%s is in use by radio reception (page “Radio meters”)."),
                       j->port.c_str()),
                   MB_OK | MB_ICONWARNING);
        return false;
    }
    if (_wcsicmp(g_released.c_str(), j->port.c_str()) == 0) g_released.clear();      // wird jetzt wieder gebraucht
    if (!g_dev || _wcsicmp(g_devName.c_str(), j->port.c_str()) != 0) {
        if (g_dev) g_dev->Close();
        g_dev = port::Create(j->port);
        g_devName = j->port;
    }
    j->dev = g_dev.get();
    j->opt.keepOpen = !port::IsNetwork(j->port);   // Gateways nach jedem Auftrag freigeben: viele nehmen nur eine Verbindung an
    j->title = title;
    j->work = std::move(work);
    g_progressKind = j->progress;
    g_cancel = false;
    LogUi(mbus::LogKind::Info, Fmt(L"%s – %s, %d Baud%s", title.c_str(), j->port.c_str(), j->opt.baud,
                                   j->opt.opto ? TR(", Optokopf", ", optical head") : L""));
    SetStatus(0, title + L" …");
    g_job = std::move(j);
    SetRunning(true);
    g_thread = CreateThread(nullptr, 0, JobProc, g_job.get(), 0, nullptr);
    if (!g_thread) {
        g_job.reset();
        SetRunning(false);
        SetStatus(0, TR("Fehler", "Error"));
    }
    return g_thread != nullptr;
}

void StartRead()
{
    mbus::Target t;
    if (!CollectTarget(t, true)) return;
    bool nke = Checked(u.nke), all = Checked(u.allTele);
    ShowPage(PgRead);
    StartJob(TR("Lesen", "Read"), [t, nke, all](mbus::Master& m) {
        std::vector<mbus::Telegram> ts;
        Result r = m.ReadAll(t, nke, all, ts);
        if (!ts.empty()) PostMessageW(g_wnd, WM_APP_READ, 0, (LPARAM) new std::vector<mbus::Telegram>(std::move(ts)));
        return r;
    });
}

// Echten Anschluss gleich oeffnen, damit der Pegelwandler die Busspannung aufbaut, waehrend die Adresse
// eingegeben wird (USB-Wandler schalten sie im Energiesparmodus ab)
void OpenPortEarly()
{
    if (g_thread) return;
    const std::wstring name = TopPortName();
    if (name.empty() || port::IsSimulator(name) || port::IsNetwork(name) || PortMissing(name)) return;
    if (_wcsicmp(g_released.c_str(), name.c_str()) == 0) return;       // sonst naehme ihn jedes angesteckte Geraet dem anderen Programm wieder weg
    if (g_dev && g_dev->IsOpen() && _wcsicmp(g_devName.c_str(), name.c_str()) == 0) return;
    JobOpt o;
    o.quiet = true;
    StartJob(TR("Anschluss öffnen", "Open port"), [](mbus::Master&) { return Result::Ok; }, std::move(o));
}

// Der oben gewaehlte Anschluss bleibt zu, bis ihn ein Auftrag braucht oder der Benutzer ihn neu waehlt
void ReleasePort()
{
    if (g_thread) {
        MsgBox(TR("Der Anschluss ist noch nicht freigegeben.\n\n", "The port is not released yet.\n\n") + BusyWith() +
                   TR(" Bitte danach noch einmal versuchen.", " Please try again afterwards."),
               MB_OK | MB_ICONINFORMATION);
        return;
    }
    g_released = TopPortName();
    if (!g_dev || !g_dev->IsOpen()) {
        SetStatus(0, TR("Kein Anschluss geöffnet – nichts freizugeben", "No port open – nothing to release"));
        return;
    }
    g_dev->Close();
    std::wstring s = g_devName + TR(" freigegeben", " released");
    if (g_cyc.on && g_cyc.next && _wcsicmp(g_cyc.port.c_str(), g_devName.c_str()) == 0)
        s += Fmt(TR(" – der Dauerbetrieb öffnet ihn zur nächsten Ablesung %s wieder", " – continuous reading opens it again for the next reading %s"),
                 meters::SlotText(g_cyc.next, g_de).c_str());
    LogUi(mbus::LogKind::Info, s);
    SetStatus(0, s);
}

// ----------------------------------------------------------------------- Adapter und Treiber

void UpdatePortStatus();

struct DrvJob {
    bool install = false;
    bool power = false, allow = false;          // Energiesparen setzen statt Treiber suchen/installieren
    std::wstring instanceId, name;
    std::vector<std::wstring> ids;
    drivers::WuResult res;
    drivers::PowerResult pres;
};
std::unique_ptr<DrvJob> g_drvJob;

bool DriverInstallRunning() { return g_drvThread && g_drvJob && g_drvJob->install; }

const drivers::Adapter* FindAdapter(const std::wstring& instanceId)
{
    for (const auto& a : g_adapters)
        if (_wcsicmp(a.instanceId.c_str(), instanceId.c_str()) == 0) return &a;
    return nullptr;
}

int SelectedAdapter()
{
    int i = ListView_GetNextItem(u.drList, -1, LVNI_SELECTED);
    return i >= 0 && i < (int)g_adapters.size() ? i : -1;
}

std::wstring AdapterState(const drivers::Adapter& a)
{
    if (!a.hasProblem) return TR("in Ordnung", "OK");
    if (a.NeedsDriver()) return Fmt(TR("kein Treiber (Code %lu)", "no driver (code %lu)"), a.problem);
    if (a.problem == 22) return TR("deaktiviert", "disabled");
    return Fmt(TR("Problem (Code %lu)", "problem (code %lu)"), a.problem);
}

std::wstring AdapterDriver(const drivers::Adapter& a)
{
    if (a.NeedsDriver()) return TR("fehlt", "missing");
    std::wstring s = a.driverProvider;
    if (!a.driverVersion.empty()) s += (s.empty() ? L"" : L" ") + a.driverVersion;
    return s;
}

std::wstring AdapterChip(const drivers::Adapter& a)
{
    if (a.chip) return a.chip->name;
    return a.IsUsb() ? TR("unbekannt", "unknown") : L"";
}

std::wstring InstallButtonText()
{
    int i = SelectedAdapter();
    if (i >= 0 && !g_adapters[i].NeedsDriver()) return TR("Bei Windows Update nach neuerem Treiber suchen …", "Look for a newer driver on Windows Update …");
    return TR("Treiber über Windows Update installieren …", "Install driver via Windows Update …");
}

std::wstring AdapterPower(const drivers::Adapter& a)
{
    switch (a.power) {
    case drivers::Adapter::Power::On: return TR("an", "on");
    case drivers::Adapter::Power::Off: return TR("aus", "off");
    default: return L"–";
    }
}

std::wstring PowerButtonText()
{
    int i = SelectedAdapter();
    if (i >= 0 && g_adapters[i].power == drivers::Adapter::Power::Off) return TR("Energiesparen wieder erlauben …", "Allow power saving again …");
    return TR("Energiesparen ausschalten …", "Turn off power saving …");
}

void UpdateDriverButtons()
{
    int i = SelectedAdapter();
    bool busy = g_drvThread != nullptr;
    EnableWindow(u.drScan, !busy);
    EnableWindow(u.drInstall, !busy && i >= 0 && !g_adapters[i].MatchIds().empty());
    EnableWindow(u.drVendor, i >= 0 && g_adapters[i].chip && g_adapters[i].chip->vendorUrl);
    EnableWindow(u.drPower, !busy && i >= 0 && g_adapters[i].power != drivers::Adapter::Power::Unknown);
    SetWindowTextW(u.drInstall, InstallButtonText().c_str());
    SetWindowTextW(u.drPower, PowerButtonText().c_str());
}

void ShowAdapterDetails()
{
    int i = SelectedAdapter();
    std::wstring s;
    if (g_adapters.empty())
        s = TR("Kein serieller Anschluss und kein USB-Seriell-Adapter gefunden. Adapter anstecken – die Liste aktualisiert sich von selbst.",
               "No serial port and no USB serial adapter found. Plug in the adapter – the list updates by itself.");
    else if (i < 0)
        s = TR("Einen Adapter in der Liste wählen.", "Choose an adapter in the list.");
    else {
        const auto& a = g_adapters[i];
        s = a.name + (a.port.empty() ? std::wstring() : L" – " + a.port) + L"\n";
        if (a.IsUsb()) s += Fmt(TR("Baustein: %s (USB %s)\n", "Chip: %s (USB %s)\n"), AdapterChip(a).c_str(), a.UsbId().c_str());
        s += Fmt(TR("Treiber: %s – %s", "Driver: %s – %s"), AdapterDriver(a).c_str(), AdapterState(a).c_str());
        if (a.power == drivers::Adapter::Power::On)
            s += TR("\nEnergiesparen an: Windows schaltet den Adapter nach kurzer Ruhe ab (beim Micro-Master fällt dann die Busspannung weg).",
                    "\nPower saving on: Windows switches the adapter off after a short idle time (the Micro-Master then loses the bus voltage).");
        else if (a.power == drivers::Adapter::Power::Off)
            s += TR("\nEnergiesparen aus: Windows lässt den Adapter eingeschaltet, auch wenn kein Programm ihn benutzt.",
                    "\nPower saving off: Windows keeps the adapter switched on, even if no program uses it.");
        else if (a.IsUsb() && !a.hasProblem)
            s += TR("\nEnergiesparen: Der Treiber bietet dafür keinen Schalter an.", "\nPower saving: the driver offers no switch for it.");
        auto it = g_drvNote.find(a.instanceId);
        if (it != g_drvNote.end())
            s += L"\n" + it->second;
        else if (a.NeedsDriver())
            s += TR("\nMit dem Knopf unten sucht MBusConfBox bei Windows Update nach dem passenden Treiber und installiert ihn nach Rückfrage.",
                    "\nThe button below looks for the matching driver on Windows Update and installs it after asking you.");
    }
    SetWindowTextW(u.drResult, s.c_str());
    UpdateDriverButtons();
}

// Adapter neu einlesen; die Auswahl bleibt, sonst: Adapter ohne Treiber, dann der gewaehlte Anschluss
void FillAdapters()
{
    std::wstring sel;
    if (int i = SelectedAdapter(); i >= 0) sel = g_adapters[i].instanceId;
    g_adapters = drivers::Scan();
    drivers::ReadPower(g_adapters);                 // WMI, wenige Millisekunden
    std::wstring curPort;
    if (int pi = ComboSel(u.port); pi >= 0 && pi < (int)g_ports.size()) curPort = g_ports[pi].name;
    int pick = -1, noDrv = -1, onPort = -1;
    SendMessageW(u.drList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.drList);
    for (int r = 0; r < (int)g_adapters.size(); ++r) {
        const auto& a = g_adapters[r];
        SetCell(u.drList, r, 0, a.port.empty() ? L"–" : a.port);
        SetCell(u.drList, r, 1, a.name);
        SetCell(u.drList, r, 2, AdapterChip(a));
        SetCell(u.drList, r, 3, a.UsbId());
        SetCell(u.drList, r, 4, AdapterDriver(a));
        SetCell(u.drList, r, 5, AdapterState(a));
        SetCell(u.drList, r, 6, AdapterPower(a));
        if (!sel.empty() && _wcsicmp(a.instanceId.c_str(), sel.c_str()) == 0) pick = r;
        if (noDrv < 0 && a.NeedsDriver()) noDrv = r;
        if (onPort < 0 && !a.port.empty() && _wcsicmp(a.port.c_str(), curPort.c_str()) == 0) onPort = r;
    }
    if (pick < 0) pick = noDrv >= 0 ? noDrv : onPort >= 0 ? onPort : g_adapters.empty() ? -1 : 0;
    if (pick >= 0) ListView_SetItemState(u.drList, pick, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(u.drList, WM_SETREDRAW, TRUE, 0);
    UpdateNavDriverMark();
    ShowAdapterDetails();
}

// Neue Adapter ohne Treiber einmal im Protokoll melden
void AnnounceMissingDrivers()
{
    for (const auto& a : g_adapters) {
        if (!a.NeedsDriver() || std::find(g_noDriverSeen.begin(), g_noDriverSeen.end(), a.instanceId) != g_noDriverSeen.end()) continue;
        g_noDriverSeen.push_back(a.instanceId);
        std::wstring chip = a.chip ? std::wstring(L", ") + a.chip->name : std::wstring();
        LogUi(mbus::LogKind::Warn, Fmt(TR("USB-Adapter „%s“ (USB %s%s) hat keinen Treiber – Seite „Adapter und Treiber“ installiert ihn über Windows Update.",
                                          "USB adapter “%s” (USB %s%s) has no driver – the page “Adapters and drivers” installs it via Windows Update."),
                                       a.name.c_str(), a.UsbId().c_str(), chip.c_str()));
        SetStatus(0, TR("USB-Adapter ohne Treiber gefunden", "USB adapter without driver found"));
    }
}

// Ein Geraet kam oder ging: Adapter- und Anschlussliste nachziehen, gewaehlten Anschluss wieder oeffnen
void OnDevicesChanged()
{
    if (!g_thread && g_dev && g_dev->IsOpen() && !g_dev->Alive()) {
        g_dev->Close();
        LogUi(mbus::LogKind::Info, g_devName + TR(" wurde getrennt", " was disconnected"));
    }
    if (g_asking) {
        // Erst nach der Antwort: Die Frage gilt fuer den Anschluss, der jetzt oben steht. Der Dauerbetrieb erfaehrt es trotzdem gleich
        g_devicesChanged = true;
        g_com = port::Enumerate();
        UpdateCycleUi();
        return;
    }
    FillAdapters();
    AnnounceMissingDrivers();
    if (g_thread) {
        g_devicesChanged = true;                // nach dem Auftrag nachholen
        return;
    }
    if (!g_drvPending.empty()) {
        const drivers::Adapter* a = FindAdapter(g_drvPending);
        if (a && !a->port.empty() && !a->hasProblem) {
            g_set.port = a->port;
            g_drvPending.clear();
        }
    }
    FillPorts();
    UpdatePortStatus();
    OpenPortEarly();
}

DWORD WINAPI DrvProc(void* p)
{
    DrvJob* j = (DrvJob*)p;
    if (j->power) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);   // fuer ShellExecuteEx
        j->pres = drivers::SetPowerElevated(g_wnd, j->instanceId, j->allow);
    } else if (j->install) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);   // fuer ShellExecuteEx
        j->res = drivers::InstallElevated(g_wnd, j->ids);
    } else {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        j->res = drivers::SearchDriver(j->ids);
    }
    CoUninitialize();
    PostMessageW(g_wnd, WM_APP_DRVDONE, 0, 0);
    return 0;
}

void StartDriverJob(const std::wstring& instanceId, bool install)
{
    const drivers::Adapter* a = FindAdapter(instanceId);
    if (g_drvThread || !a) return;
    auto j = std::make_unique<DrvJob>();
    j->install = install;
    j->instanceId = a->instanceId;
    j->name = a->name;
    j->ids = a->MatchIds();
    if (install) {
        if (g_thread) {
            MsgBox(TR("Bitte erst den laufenden Auftrag beenden.", "Please finish the running job first."), MB_OK | MB_ICONINFORMATION);
            return;
        }
        // Anschluss freigeben, damit Windows den Treiber tauschen kann
        if (g_dev && g_dev->IsOpen()) {
            g_dev->Close();
            LogUi(mbus::LogKind::Info, g_devName + TR(" für die Treiberinstallation freigegeben", " released for the driver installation"));
            UpdatePortStatus();
        }
        LogUi(mbus::LogKind::Info, Fmt(TR("Installiere den Treiber für „%s“ über Windows Update (Windows fragt nach Administratorrechten) …",
                                          "Installing the driver for “%s” via Windows Update (Windows asks for administrator rights) …"),
                                       j->name.c_str()));
        SetStatus(0, TR("Installiere Treiber …", "Installing driver …"));
    } else {
        LogUi(mbus::LogKind::Info, Fmt(TR("Suche bei Windows Update nach einem Treiber für „%s“ …", "Looking for a driver for “%s” on Windows Update …"),
                                       j->name.c_str()));
        SetStatus(0, TR("Suche bei Windows Update (dauert etwas) …", "Searching Windows Update (takes a moment) …"));
    }
    g_drvJob = std::move(j);
    g_drvThread = CreateThread(nullptr, 0, DrvProc, g_drvJob.get(), 0, nullptr);
    if (!g_drvThread) g_drvJob.reset();
    UpdateDriverButtons();
}

// Energiesparen des Adapters dauerhaft aus- oder wieder einschalten (mit Rueckfrage und Administratorrechten)
void StartPowerJob()
{
    int i = SelectedAdapter();
    if (g_drvThread || i < 0 || g_adapters[i].power == drivers::Adapter::Power::Unknown) return;
    const drivers::Adapter a = g_adapters[i];   // Kopie: Die Liste kann neu eingelesen werden, solange die Rueckfrage offen ist
    const bool allow = a.power == drivers::Adapter::Power::Off;
    std::wstring q = allow
        ? Fmt(TR("Energiesparen für „%s“ wieder erlauben?\n\nWindows schaltet den Adapter dann nach kurzer Ruhe wieder ab; beim Relay Micro-Master fällt "
                 "dabei die Busspannung weg. Solange MBusConfBox läuft, hält es den Anschluss trotzdem offen.\n\nWindows fragt nach Administratorrechten.",
                 "Allow power saving for “%s” again?\n\nWindows then switches the adapter off again after a short idle time; the Relay Micro-Master "
                 "loses the bus voltage. While MBusConfBox runs, it keeps the port open anyway.\n\nWindows asks for administrator rights."),
              a.name.c_str())
        : Fmt(TR("Windows schaltet „%s“ nach kurzer Ruhe ab, um Strom zu sparen. Beim Relay Micro-Master fällt dann die Busspannung weg, "
                 "und die Zähler sind erst nach einigen Sekunden wieder erreichbar.\n\n"
                 "Energiesparen für diesen Adapter dauerhaft ausschalten? Das gilt auch, wenn MBusConfBox nicht läuft, und entspricht dem Haken "
                 "„Computer kann das Gerät ausschalten, um Energie zu sparen“ im Geräte-Manager. Der Adapter nimmt dann dauernd Strom aus dem "
                 "USB-Anschluss (am Notebook etwas mehr Akkuverbrauch). Hier lässt es sich jederzeit zurücknehmen.\n\nWindows fragt nach Administratorrechten.",
                 "Windows switches “%s” off after a short idle time to save power. The Relay Micro-Master then loses the bus voltage, "
                 "and the meters can only be reached again after a few seconds.\n\n"
                 "Turn off power saving for this adapter permanently? This also applies when MBusConfBox is not running and matches the box "
                 "“Allow the computer to turn off this device to save power” in Device Manager. The adapter then draws power from the USB port "
                 "all the time (a little more battery use on a laptop). You can undo it here at any time.\n\nWindows asks for administrator rights."),
              a.name.c_str());
    if (MsgBox(q, MB_YESNO | MB_ICONQUESTION) != IDYES || g_drvThread) return;
    auto j = std::make_unique<DrvJob>();
    j->power = true;
    j->allow = allow;
    j->instanceId = a.instanceId;
    j->name = a.name;
    LogUi(mbus::LogKind::Info, Fmt(allow ? TR("Erlaube Energiesparen für „%s“ (Windows fragt nach Administratorrechten) …",
                                              "Allowing power saving for “%s” (Windows asks for administrator rights) …")
                                         : TR("Schalte das Energiesparen für „%s“ aus (Windows fragt nach Administratorrechten) …",
                                              "Turning off power saving for “%s” (Windows asks for administrator rights) …"),
                                   a.name.c_str()));
    g_drvJob = std::move(j);
    g_drvThread = CreateThread(nullptr, 0, DrvProc, g_drvJob.get(), 0, nullptr);
    if (!g_drvThread) g_drvJob.reset();
    UpdateDriverButtons();
}

void OnPowerDone(const DrvJob& j)
{
    const drivers::PowerResult& r = j.pres;
    std::wstring note;
    mbus::LogKind kind = mbus::LogKind::Info;
    switch (r.code) {
    case drivers::PowerResult::Ok:
        note = j.allow ? TR("Energiesparen wieder erlaubt.", "Power saving allowed again.")
                       : TR("Energiesparen ausgeschaltet – Windows schaltet den Adapter nicht mehr ab.", "Power saving turned off – Windows no longer switches the adapter off.");
        break;
    case drivers::PowerResult::Cancelled:
        kind = mbus::LogKind::Warn;
        note = TR("Abgebrochen – ohne Administratorrechte lässt sich der Schalter nicht ändern.", "Cancelled – the switch cannot be changed without administrator rights.");
        break;
    case drivers::PowerResult::NotSupported:
        kind = mbus::LogKind::Warn;
        note = TR("Der Treiber dieses Adapters bietet den Schalter nicht an.", "The driver of this adapter offers no switch for it.");
        break;
    default:
        kind = mbus::LogKind::Error;
        note = Fmt(TR("Ändern fehlgeschlagen (Fehler 0x%08lX).", "Change failed (error 0x%08lX)."), (unsigned long)r.hr);
        break;
    }
    LogUi(kind, j.name + L": " + note);
    SetStatus(0, note);
    g_drvNote[j.instanceId] = Fmt(TR("Energiesparen (%s): %s", "Power saving (%s): %s"), Stamp().c_str(), note.c_str());
    FillAdapters();
}

void OnDriverDone()
{
    if (!g_drvThread) return;
    WaitForSingleObject(g_drvThread, INFINITE);
    CloseHandle(g_drvThread);
    g_drvThread = nullptr;
    std::unique_ptr<DrvJob> j = std::move(g_drvJob);
    if (!j) return;
    if (j->power) {
        OnPowerDone(*j);
        return;
    }
    const drivers::WuResult& r = j->res;
    const drivers::Adapter* a = FindAdapter(j->instanceId);
    bool missing = a && a->NeedsDriver();
    bool vendor = a && a->chip && a->chip->vendorUrl;
    std::wstring note;
    mbus::LogKind kind = mbus::LogKind::Info;
    bool offerInstall = false, refresh = false;

    if (!j->install) {
        if (r.code == drivers::WuResult::Ok) {
            note = Fmt(TR("Windows Update bietet an: %s", "Windows Update offers: %s"), r.title.c_str());
            offerInstall = true;
        } else if (r.code == drivers::WuResult::NotFound) {
            note = missing ? TR("Windows Update bietet für dieses Gerät keinen Treiber an.", "Windows Update offers no driver for this device.")
                           : TR("Windows Update bietet keinen neueren Treiber an – der installierte ist aktuell.",
                                "Windows Update offers no newer driver – the installed one is up to date.");
            if (missing) {
                kind = mbus::LogKind::Warn;
                if (vendor) note += TR(" Den Treiber gibt es auch beim Hersteller (Knopf „Herstellerseite“).", " The manufacturer also offers the driver (button “Manufacturer page”).");
            }
        } else {
            kind = mbus::LogKind::Error;
            note = Fmt(TR("Suche bei Windows Update fehlgeschlagen (Fehler 0x%08lX). Ist der PC mit dem Internet verbunden?",
                          "Windows Update search failed (error 0x%08lX). Is the PC connected to the internet?"),
                       (unsigned long)r.hr);
        }
    } else {
        refresh = true;
        switch (r.code) {
        case drivers::WuResult::Ok:
            note = r.reboot ? TR("Treiber installiert. Windows möchte neu starten, bevor er arbeitet.", "Driver installed. Windows wants to restart before it works.")
                            : TR("Treiber installiert.", "Driver installed.");
            g_drvPending = j->instanceId;
            break;
        case drivers::WuResult::Cancelled:
            kind = mbus::LogKind::Warn;
            note = TR("Installation abgebrochen – ohne Administratorrechte lässt sich kein Treiber installieren.",
                      "Installation cancelled – a driver cannot be installed without administrator rights.");
            break;
        case drivers::WuResult::Eula:
            kind = mbus::LogKind::Warn;
            note = TR("Dieser Treiber verlangt eine Lizenzbestätigung. Bitte über Einstellungen → Windows Update → Erweiterte Optionen → Optionale Updates installieren.",
                      "This driver requires accepting a license. Please install it via Settings → Windows Update → Advanced options → Optional updates.");
            break;
        case drivers::WuResult::NotFound:
            kind = mbus::LogKind::Warn;
            note = TR("Windows Update bietet den Treiber nicht mehr an.", "Windows Update no longer offers the driver.");
            break;
        default:
            kind = mbus::LogKind::Error;
            note = Fmt(TR("Installation fehlgeschlagen (Fehler 0x%08lX).", "Installation failed (error 0x%08lX)."), (unsigned long)r.hr);
            break;
        }
    }
    LogUi(kind, note);
    SetStatus(0, note);
    g_drvNote[j->instanceId] = Fmt(L"Windows Update (%s): %s", Stamp().c_str(), note.c_str());
    if (refresh)
        OnDevicesChanged();
    else
        ShowAdapterDetails();

    if (offerInstall && !g_closing &&
        MsgBox(Fmt(TR("Windows Update bietet für „%s“ diesen Treiber an:\n\n%s\n\nJetzt installieren? Windows fragt dafür nach Administratorrechten. "
                      "Der Anschluss wird dazu freigegeben und danach wieder geöffnet.",
                      "Windows Update offers this driver for “%s”:\n\n%s\n\nInstall it now? Windows asks for administrator rights. "
                      "The port is released for this and opened again afterwards."),
                   j->name.c_str(), r.title.c_str()),
               MB_YESNO | MB_ICONQUESTION) == IDYES)
        StartDriverJob(j->instanceId, true);
}

// Doppelklick: Anschluss des Adapters oben waehlen
void UseAdapterPort()
{
    int i = SelectedAdapter();
    if (i < 0 || g_adapters[i].port.empty() || g_thread) return;
    g_released.clear();
    g_set.port = g_adapters[i].port;
    FillPorts();
    UpdatePortStatus();
    OpenPortEarly();
}

// Schreiben an 254 oder 255 (alle Zaehler): nachfragen
bool ConfirmAll(uint8_t a)
{
    return MsgBox(a == mbus::ADDR_TEST
                      ? TR("Auf Adresse 254 reagieren alle angeschlossenen Zähler. Sie ist für den Fall gedacht, dass genau ein Zähler am Bus hängt.\n\n"
                           "MBusConfBox fragt vorher dort nach. Antworten mehrere, sendet es nicht; ist es nicht sicher zu erkennen, fragt es noch einmal.\n\n"
                           "Fortfahren?",
                           "All connected meters react to address 254. It is meant for the case that exactly one meter is on the bus.\n\n"
                           "MBusConfBox asks there first. If several answer, it does not send; if this cannot be told for certain, it asks you again.\n\n"
                           "Continue?")
                      : TR("Adresse 255 ist ein Rundruf: Alle Zähler führen den Befehl aus, keiner bestätigt ihn. Ob er angekommen ist, zeigt erst "
                           "das Auslesen.\n\nTrotzdem senden?",
                           "Address 255 is a broadcast: all meters execute the command, none acknowledges it. Whether it arrived is only shown by "
                           "reading the meters.\n\nSend anyway?"),
                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

// Adresse fuer einen Schreibbefehl: Platzhalter ablehnen, bei 254 und 255 (alle Zaehler) nachfragen. Ob an der Adresse genau
// ein Zaehler antwortet, prueft danach der Auftrag (Master::AddressForWrite). expect: Kennung, die dort antworten muss.
bool CollectWriteTarget(mbus::Target& t, const mbus::SecondaryAddress* expect = nullptr)
{
    if (!CollectTarget(t, false)) return false;
    if (expect) t.sec = *expect;
    if (const std::wstring no = mbus::NotWritable(t, g_de); !no.empty()) {
        MsgBox(no, MB_OK | MB_ICONWARNING);
        SetFocus(u.addr);
        return false;
    }
    return t.secondary || t.primary <= 250 || ConfirmAll(t.primary);
}

// Auftrag, der einen Zaehler aendert. Scheitert er nur an einem Zweifel, den der Benutzer ausraeumen kann (mbus::Doubt), fragt WM_APP_DONE
// nach und startet ihn mit accept noch einmal
struct WriteJob {
    std::wstring title;
    std::function<Result(mbus::Master&, int accept)> work;
    std::function<void()> onOk;
    bool readAfter = false;
};

void RunWrite(const WriteJob& w, int accept = mbus::DOUBT_NONE)
{
    JobOpt o;
    o.write = true;
    o.readAfter = w.readAfter;
    o.onOk = w.onOk;
    o.again = [w, accept](int doubt) { RunWrite(w, accept | doubt); };
    StartJob(w.title, [work = w.work, accept](mbus::Master& m) { return work(m, accept); }, std::move(o));
}

// Schreibauftrag an die eingestellte Adresse, nur wenn dort genau ein Zaehler (bei expect: genau dieser) antwortet oder der
// Benutzer zugestimmt hat (Rundruf, Zweifel)
void StartWrite(const std::wstring& title, std::function<Result(mbus::Master&, uint8_t)> fn, std::function<void()> onOk = nullptr,
                bool readAfter = true, const mbus::SecondaryAddress* expect = nullptr)
{
    mbus::Target t;
    if (!CollectWriteTarget(t, expect)) return;
    const bool all = !t.secondary && t.primary == mbus::ADDR_BROADCAST;
    RunWrite({ title, [t, fn](mbus::Master& m, int accept) {
        mbus::Target x;
        const Result r = m.AddressForWrite(t, &x, -1, accept);
        return r == Result::Ok ? fn(m, m.Addr(x)) : r;
    }, std::move(onOk), readAfter && !all });
}

void StartScan()
{
    bool sec = Checked(u.scSec);
    unsigned long long from = 0, to = 0;
    std::wstring mask;
    mbus::SecondaryAddress filter;
    if (!sec) {
        if (!ParseUInt(GetText(u.scFrom), from, 250) || !ParseUInt(GetText(u.scTo), to, 250) || from > to) {
            MsgBox(TR("Bereich: zwei Primäradressen von 0 bis 250, die erste nicht größer als die zweite.",
                      "Range: two primary addresses from 0 to 250, the first not larger than the second."),
                   MB_OK | MB_ICONWARNING);
            return;
        }
    } else {
        for (wchar_t c : GetText(u.scMask))
            if (c != L' ') mask += (wchar_t)towupper(c);
        uint8_t tmp[4];
        if (mask.size() != 8 || !mbus::ParseBcdId(mask, tmp, true)) {
            MsgBox(TR("Das Suchmuster hat 8 Stellen: Ziffern oder F als Platzhalter, z. B. FFFFFFFF oder 1234FFFF.",
                      "The search pattern has 8 places: digits or F as wildcard, e.g. FFFFFFFF or 1234FFFF."),
                   MB_OK | MB_ICONWARNING);
            return;
        }
        std::wstring man = Trim(GetText(u.scMan));
        if (!man.empty() && !mbus::ManufacturerCode(man, filter.man)) {
            MsgBox(TR("Hersteller: drei Buchstaben oder leer für alle.", "Manufacturer: three letters or empty for all."), MB_OK | MB_ICONWARNING);
            return;
        }
    }
    bool readInfo = Checked(u.scRead);
    if (!StartJob(TR("Bus durchsuchen", "Scan bus"), [=](mbus::Master& m) {
            if (sec) return mbus::ScanSecondary(m, mask, filter, PostFound, PostProgress);
            return mbus::ScanPrimary(m, (int)from, (int)to, readInfo, PostFound, PostProgress);
        }))
        return;                                  // die bisherigen Treffer bleiben
    g_found.clear();                             // die neuen kommen als Nachrichten, also erst nach dieser Zeile
    ListView_DeleteAllItems(u.scList);
}

int BaudIndex(int baud)
{
    for (int i = 0; i < (int)_countof(kBauds); ++i)
        if (kBauds[i] == baud) return i;
    return 3;
}

// Baudrate des Zaehlers an der Adresse oben suchen und oben einstellen
// Ueber ein transparentes Gateway laesst sich die Baudrate weder suchen noch umstellen (sie ist im Gateway fest eingestellt)
bool RefuseOnTransparentGateway(bool search)
{
    const int pi = ComboSel(u.port);
    port::NetAddress a;
    if (pi < 0 || pi >= (int)g_ports.size() || !port::ParseNetworkName(g_ports[pi].name, a) || a.rfc2217) return false;
    MsgBox(search ? std::wstring(TR("Über ein transparentes Gateway lässt sich die Baudrate nicht suchen: Das Gateway sendet immer mit der Baudrate, "
                        "die in ihm eingestellt ist.\n\nAbhilfe: im Gateway eine andere Baudrate einstellen und erneut lesen, das Gateway "
                        "mit RFC 2217 anlegen (Seite „Netzwerk-Gateways“) oder einen Pegelwandler direkt am PC verwenden.",
                        "The baud rate cannot be searched through a transparent gateway: it always sends at the baud rate set in the "
                        "gateway.\n\nRemedy: set another baud rate in the gateway and read again, add the gateway with RFC 2217 "
                        "(page “Network gateways”) or use a level converter on the PC."))
                  : std::wstring(TR("Über ein transparentes Gateway wird die Baudrate des Zählers nicht umgestellt: Danach wäre er nicht mehr "
                        "erreichbar, weil das Gateway weiter mit der alten Baudrate sendet.\n\nAbhilfe: das Gateway mit RFC 2217 "
                        "anlegen (Seite „Netzwerk-Gateways“) oder einen Pegelwandler direkt am PC verwenden.",
                        "The meter's baud rate is not changed through a transparent gateway: the meter would then be unreachable "
                        "because the gateway keeps sending at the old baud rate.\n\nRemedy: add the gateway with RFC 2217 (page "
                        "“Network gateways”) or use a level converter on the PC.")),
           MB_OK | MB_ICONINFORMATION);
    return true;
}

void StartBaudSearch()
{
    if (RefuseOnTransparentGateway(true)) return;
    mbus::Target t;
    if (!CollectTarget(t, true)) return;
    auto found = std::make_shared<int>(0);
    auto clean = std::make_shared<bool>(true);
    const std::wstring addr = t.Text();
    JobOpt o;
    o.progress = ProgBaud;
    o.onOk = [found, clean, addr] {
        SendMessageW(u.baud, CB_SETCURSEL, BaudIndex(*found), 0);
        UpdatePortStatus();
        if (!*clean) {
            SetStatus(0, Fmt(TR("Baudrate suchen: gestörte Antwort mit %d Baud", "Search baud rate: garbled reply at %d baud"), *found));
            MsgBox(Fmt(TR("Mit %d Baud kam von Adresse %s eine gestörte Antwort, mit keiner Baudrate eine fehlerfreie.\n\nDort versteht also mindestens ein "
                          "Gerät %d Baud. Die Baudrate oben steht jetzt auf diesem Wert.\n\nNächster Schritt: „Sekundäradressen“ auf dieser Seite zeigt, "
                          "ob dort mehrere Zähler antworten.",
                          "At %d baud address %s gave a garbled reply, at no baud rate a clean one.\n\nSo at least one device there understands %d baud. The "
                          "baud rate above is now set to this value.\n\nNext step: “Secondary addresses” on this page shows whether several meters answer "
                          "there."),
                       *found, addr.c_str(), *found),
                   MB_OK | MB_ICONWARNING);
            return;
        }
        SetStatus(0, Fmt(TR("Baudrate gefunden: %d Baud", "Baud rate found: %d baud"), *found));
        MsgBox(Fmt(TR("Der Zähler an Adresse %s antwortet mit %d Baud.\n\nDie Baudrate oben steht jetzt auf %d Baud.",
                      "The meter at address %s answers at %d baud.\n\nThe baud rate above is now set to %d baud."),
                   addr.c_str(), *found, *found),
               MB_OK | MB_ICONINFORMATION);
    };
    StartJob(TR("Baudrate suchen", "Search baud rate"), [t, found, clean](mbus::Master& m) {
        const Result r = mbus::FindBaud(m, t, *found, PostProgress, 0, true);      // auch Zaehler, die SND_NKE nicht bestaetigen
        *clean = m.Last().fault == mbus::Fault::None;                              // sonst gab es nur gestoerte Antworten
        return r;
    }, std::move(o));
}

void UseFound()
{
    int i = ListView_GetNextItem(u.scList, -1, LVNI_SELECTED);
    if (i < 0 || i >= (int)g_found.size()) {
        MsgBox(TR("Bitte zuerst einen Treffer in der Liste wählen.", "Please select a result in the list first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    const mbus::Found& f = g_found[i];
    const std::wstring a = mbus::FoundAddress(f);
    if (a.empty()) {                             // mehrdeutig: kein Ziel, an das man schreiben oder dessen Werte man zuordnen koennte
        std::wstring s = f.viaSecondary ? Fmt(TR("Der Treffer %s steht nicht für genau einen Zähler: %s.", "The result %s does not stand for exactly one meter: %s."),
                                              mbus::BcdId(f.sec.id).c_str(), f.note.c_str())
                                        : Fmt(TR("Die Primäradresse %u steht nicht für genau einen Zähler: %s.", "The primary address %u does not stand for exactly one meter: %s."),
                                              f.primary, f.note.c_str());
        s += f.viaSecondary ? TR("\n\nEr lässt sich deshalb nicht als Adresse übernehmen.", "\n\nIt can therefore not be taken over as an address.")
                            : TR("\n\nEr lässt sich deshalb nicht als Adresse übernehmen. Die Suche über „Sekundäradressen“ zeigt jeden Zähler einzeln mit "
                                 "seiner Kennnummer.",
                                 "\n\nIt can therefore not be taken over as an address. The search via “Secondary addresses” shows each meter "
                                 "separately with its ID.");
        MsgBox(s, MB_OK | MB_ICONWARNING);
        return;
    }
    SetWindowTextW(u.addr, a.c_str());
    SetStatus(0, TR("Adresse übernommen: ", "Address taken over: ") + a);
}

// ----------------------------------------------------------------------- Aktionen der Seiten

void WritePrimary()
{
    unsigned long long a;
    if (!ParseUInt(GetText(u.idPrim), a, 250)) {
        MsgBox(TR("Neue Primäradresse: 0 bis 250.", "New primary address: 0 to 250."), MB_OK | MB_ICONWARNING);
        return;
    }
    mbus::Target t;
    std::wstring err;
    // Rundruf: bleibt oben stehen, denn ob ein Zaehler die neue Adresse hat, ist nicht bestaetigt
    bool primTarget = mbus::ParseTarget(GetText(u.addr), t, err, g_de) && !t.secondary && t.primary != mbus::ADDR_BROADCAST;
    uint8_t na = (uint8_t)a;
    StartWrite(Fmt(TR("Primäradresse %u schreiben", "Write primary address %u"), na),
               [na](mbus::Master& m, uint8_t addr) { return m.SndUd(addr, mbus::CI_DATA_SEND, mbus::CmdSetPrimary(na)); },
               [na, primTarget] {
                   if (primTarget) SetWindowTextW(u.addr, std::to_wstring(na).c_str());
               });
}

void WriteSecondary()
{
    mbus::SecondaryAddress s;
    if (!mbus::ParseBcdId(Trim(GetText(u.idId)), s.id, false) || Trim(GetText(u.idId)).size() != 8) {
        MsgBox(TR("Neue Kennnummer: genau 8 Ziffern.", "New ID: exactly 8 digits."), MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring man = Trim(GetText(u.idMan)), ver = Trim(GetText(u.idVer));
    if (!man.empty() && !mbus::ManufacturerCode(man, s.man)) {
        MsgBox(TR("Hersteller: drei Buchstaben oder leer lassen.", "Manufacturer: three letters or leave empty."), MB_OK | MB_ICONWARNING);
        return;
    }
    if (!ver.empty()) {
        Bytes v;
        if (!mbus::ParseHex(ver, v) || v.size() != 1) {
            MsgBox(TR("Version: ein Byte in Hex (00 bis FE) oder leer lassen.", "Version: one hex byte (00 to FE) or leave empty."), MB_OK | MB_ICONWARNING);
            return;
        }
        s.version = v[0];
    }
    int mi = ComboSel(u.idMed);
    s.medium = (mi > 0 && mi < (int)g_medCodes.size()) ? g_medCodes[mi] : 0xFF;
    bool onlyId = s.man == 0xFFFF && s.version == 0xFF && s.medium == 0xFF;
    Bytes data = onlyId ? mbus::CmdSetId(s.id) : mbus::CmdSetSecondary(s);
    mbus::Target t;
    std::wstring err;
    bool secTarget = mbus::ParseTarget(GetText(u.addr), t, err, g_de) && t.secondary;
    std::wstring newAddr = mbus::BcdId(s.id);
    StartWrite(onlyId ? TR("Kennnummer schreiben", "Write ID") : TR("Sekundäradresse schreiben", "Write secondary address"),
               [data](mbus::Master& m, uint8_t addr) { return m.SndUd(addr, mbus::CI_DATA_SEND, data); },
               [secTarget, newAddr] {
                   if (secTarget) SetWindowTextW(u.addr, newAddr.c_str());
               });
}

void WriteBaud()
{
    int bi = ComboSel(u.idBaud);
    if (bi < 0) return;
    int nb = kBauds[bi];
    if (RefuseOnTransparentGateway(false)) return;
    mbus::Target t;
    if (!CollectWriteTarget(t)) return;
    RunWrite({ Fmt(TR("Baudrate %d einstellen", "Set baud rate %d"), nb), [t, nb](mbus::Master& m, int accept) { return m.ChangeBaud(t, nb, accept); }, [bi] {
        SendMessageW(u.baud, CB_SETCURSEL, bi, 0);
        UpdatePortStatus();
    } });
}

std::wstring ProtectWarning()
{
    return TR("Schreibschutz setzen (0F 55)?\n\nDanach nimmt das Gerät keine Einstellungen mehr an. Aufheben lässt sich der Schutz nur mit "
              "der Unprotect-Taste im verplombten Gehäuse (Plombe öffnen).",
              "Set write protection (0F 55)?\n\nAfterwards the device no longer accepts settings. The protection can only be removed with "
              "the Unprotect button inside the sealed housing (break the seal).");
}

void RelayCommand(int which)
{
    // 0 einfrieren, 1 langes Telegramm, 2 kurzes Telegramm, 3 Schreibschutz
    if (which == 3 && MsgBox(ProtectWarning(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    const wchar_t* titles[] = { TR("Werte einfrieren", "Freeze values"), TR("Langes Telegramm", "Long telegram"),
                                TR("Kurzes Telegramm", "Short telegram"), TR("Schreibschutz", "Write protection") };
    StartWrite(titles[which], [which](mbus::Master& m, uint8_t a) {
        if (which == 0) return m.SndUd(a, 0x54, {});
        if (which == 3) return m.SndUd(a, mbus::CI_DATA_SEND, { 0x0F, 0x55 });
        Result r = m.SndUd(a, mbus::CI_DATA_SEND, { 0x01, 0x7F, 0x00 });
        if (r != Result::Ok) return r;
        return m.SndUd(a, mbus::CI_APP_RESET, { (uint8_t)(which == 1 ? 0x30 : 0x20) });
    }, nullptr, which != 3);
}

void AppReset()
{
    int i = ComboSel(u.cmResetSub);
    if (i < 0) i = 0;
    Bytes data;
    if (kReset[i].code >= 0) data.push_back((uint8_t)kReset[i].code);
    StartWrite(L"Application Reset", [data](mbus::Master& m, uint8_t a) { return m.SndUd(a, mbus::CI_APP_RESET, data); }, nullptr, false);
}

void SendNke()
{
    mbus::Target t;
    if (!CollectTarget(t, false)) return;
    StartJob(L"SND_NKE", [t](mbus::Master& m) {
        if (!t.secondary) return m.SndNke(t.primary);
        Result r = m.Address(t);
        return r == Result::Ok ? m.SndNke(mbus::ADDR_NETWORK) : r;
    });
}

void Deselect()
{
    StartJob(TR("Auswahl aufheben", "Deselect"), [](mbus::Master& m) { return m.SndNke(mbus::ADDR_NETWORK, 0); });
}

void WriteRecord()
{
    Bytes data;
    std::wstring err;
    if (!BuildRecord(data, err)) {
        MsgBox(err, MB_OK | MB_ICONWARNING);
        return;
    }
    if (MsgBox(TR("Diesen Datensatz an den Zähler schreiben?\n\n", "Write this record to the meter?\n\n") + mbus::HexString(data),
               MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    StartWrite(TR("Datensatz schreiben", "Write record"), [data](mbus::Master& m, uint8_t a) { return m.SndUd(a, mbus::CI_DATA_SEND, data); });
}

void SendRaw()
{
    const bool full = Checked(u.rwFull), reply = Checked(u.rwReply);
    Bytes tx;
    mbus::Target t;
    std::vector<mbus::Frame> changes;                    // unveraenderte Bytes: Telegramme darin, die einen Zaehler aendern koennen
    bool all = false;                                    // Rundruf: Auf eine Antwort zu warten hiesse, ihn zu wiederholen
    if (full) {
        if (!mbus::ParseHex(GetText(u.rwHex), tx) || tx.empty()) {
            MsgBox(TR("Bitte das Telegramm als Hexbytes eingeben, z. B. 10 5B 01 5C 16.", "Please enter the telegram as hex bytes, e.g. 10 5B 01 5C 16."),
                   MB_OK | MB_ICONWARNING);
            return;
        }
        for (const mbus::Frame& f : mbus::FramesIn(tx)) {
            all = f.a == mbus::ADDR_BROADCAST;
            if (mbus::CanChange(f)) changes.push_back(f);
        }
        const auto many = std::find_if(changes.begin(), changes.end(), [](const mbus::Frame& f) { return f.a >= mbus::ADDR_TEST; });
        if (many != changes.end() && !ConfirmAll(many->a)) return;
    }
    Bytes c, ci, data;
    bool write = !changes.empty();                       // dieselben Rueckfragen wie sonst beim Schreiben
    if (!full) {
        if (!mbus::ParseHex(GetText(u.rwC), c) || c.size() != 1 || !mbus::ParseHex(GetText(u.rwCi), ci) || ci.size() > 1 ||
            !mbus::ParseHex(GetText(u.rwData), data)) {
            MsgBox(TR("C-Feld: ein Hexbyte; CI-Feld: ein Hexbyte oder leer (dann Kurztelegramm); Daten: Hexbytes.",
                      "C field: one hex byte; CI field: one hex byte or empty (short frame); data: hex bytes."),
                   MB_OK | MB_ICONWARNING);
            return;
        }
        if (ci.empty() && !data.empty()) {
            MsgBox(TR("Daten gehen nur zusammen mit einem CI-Feld.", "Data needs a CI field."), MB_OK | MB_ICONWARNING);
            return;
        }
        if (data.size() > mbus::MAX_DATA) {
            MsgBox(Fmt(TR("Das sind %u Datenbytes. In ein Telegramm passen höchstens %u.", "These are %u data bytes. A frame holds at most %u."),
                       (unsigned)data.size(), (unsigned)mbus::MAX_DATA),
                   MB_OK | MB_ICONWARNING);
            SetFocus(u.rwData);
            return;
        }
        write = !ci.empty() && mbus::CanChange({ mbus::FrameType::Long, c[0], 0, ci[0], {}, {} });
        if (write ? !CollectWriteTarget(t) : !CollectTarget(t, false)) return;
        all = !t.secondary && t.primary == mbus::ADDR_BROADCAST;
    }
    auto work = [=](mbus::Master& m, int accept) {
        Bytes frame = tx;
        if (full) {
            for (const mbus::Frame& f : changes)
                if (const Result r = m.CheckRawTarget(f.a, (f.c & 0x20) != 0, accept); r != Result::Ok) return r;
        } else {
            mbus::Target x = t;
            const Result r = write ? m.AddressForWrite(t, &x, -1, accept) : m.Address(t);
            if (r != Result::Ok) return r;
            // Direkt davor stand SND_NKE oder die Auswahl: Das FCB beginnt mit 1. Mit 0 bestaetigten manche Zaehler den Befehl nur
            const uint8_t cf = write && (c[0] & 0x10) ? (uint8_t)(c[0] | 0x20) : c[0], a = m.Addr(x);
            if (cf != c[0])
                m.Log(mbus::LogKind::Info, Fmt(m.De() ? L"C-Feld %02X statt %02X: Nach SND_NKE oder einer Auswahl beginnt das FCB mit 1"
                                                      : L"C field %02X instead of %02X: after SND_NKE or a selection the FCB starts with 1", cf, c[0]));
            frame = ci.empty() ? mbus::MakeShort(cf, a) : mbus::MakeLong(cf, a, ci[0], data);
        }
        mbus::Frame rx;
        Result r = m.Raw(frame, reply && !all, rx);
        if (r == Result::Ok && rx.type == mbus::FrameType::Ack && !changes.empty())
            m.Log(mbus::LogKind::Info,
                  m.De() ? L"Bestätigt. Zähler, die das FCB auswerten, führen einen Befehl mit demselben FCB wie beim vorigen nicht aus, bestätigen ihn aber "
                           L"(nach SND_NKE oder einer Auswahl beginnt es mit C = 73). Ob er ausgeführt wurde, zeigt das Auslesen."
                         : L"Acknowledged. Meters that evaluate the FCB do not execute a command with the same FCB as the previous one, but still acknowledge it "
                           L"(after SND_NKE or a selection it starts with C = 73). Whether it was executed is shown by reading the meter.");
        if (r == Result::Ok && rx.type == mbus::FrameType::Long && (rx.c & 0xCF) == mbus::C_RSP_UD) {
            auto* ts = new std::vector<mbus::Telegram>(1);
            mbus::DecodeResponse(rx, (*ts)[0], m.De());
            m.Log(mbus::LogKind::Info, m.De() ? L"Antwort entschlüsselt – siehe Seite „Auslesen“" : L"Reply decoded – see page “Read”");
            PostMessageW(g_wnd, WM_APP_READ, 0, (LPARAM)ts);
        }
        return r;
    };
    if (write) RunWrite({ TR("Eigenes Telegramm", "Own telegram"), work });
    else StartJob(TR("Eigenes Telegramm", "Own telegram"), [work](mbus::Master& m) { return work(m, mbus::DOUBT_NONE); });
}

// ----------------------------------------------------------------------- Kopieren, Speichern

std::wstring RecordsTable(wchar_t sep)
{
    auto q = [sep](const std::wstring& s) {
        if (sep == L'\t' || (s.find(sep) == std::wstring::npos && s.find(L'"') == std::wstring::npos)) return s;
        std::wstring r = L"\"";
        for (wchar_t c : s) {
            if (c == L'"') r += L'"';
            r += c;
        }
        return r + L"\"";
    };
    std::wstring out;
    const wchar_t* head[] = { L"Nr", TR("Telegramm", "Telegram"), TR("Größe", "Quantity"), TR("Wert", "Value"), TR("Einheit", "Unit"),
                              TR("Funktion", "Function"), TR("Speicher", "Storage"), TR("Tarif", "Tariff"), TR("Untereinheit", "Subunit"),
                              TR("Zusatz", "Extension"), L"DIF", L"VIF", TR("Daten", "Data") };
    for (int i = 0; i < 13; ++i) out += (i ? std::wstring(1, sep) : L"") + head[i];
    out += L"\r\n";
    int n = 0;
    for (size_t ti = 0; ti < g_tele.size(); ++ti)
        for (const mbus::Record& r : g_tele[ti].records) {
            std::wstring cols[] = { std::to_wstring(++n), std::to_wstring(ti + 1), r.name, r.value, r.unit, mbus::FunctionName(r.function, g_de),
                                    std::to_wstring(r.storage), std::to_wstring(r.tariff), std::to_wstring(r.subunit), r.note,
                                    mbus::HexString(r.dib), mbus::HexString(r.vib), mbus::HexString(r.data) };
            for (int i = 0; i < 13; ++i) out += (i ? std::wstring(1, sep) : L"") + q(cols[i]);
            out += L"\r\n";
        }
    return out;
}

// Text in die Zwischenablage; false = nicht kopiert (Grund im Protokoll)
bool CopyText(const std::wstring& t)
{
    bool open = false;
    for (int i = 0; i < 5 && !open; ++i) {               // ein anderes Programm hat sie manchmal kurz in Gebrauch
        if (i) Sleep(20);
        open = OpenClipboard(g_wnd) != 0;
    }
    DWORD err = open ? 0 : GetLastError();
    if (open) {
        const size_t bytes = (t.size() + 1) * sizeof(wchar_t);
        HGLOBAL g = EmptyClipboard() ? GlobalAlloc(GMEM_MOVEABLE, bytes) : nullptr;
        bool ok = false;
        if (void* mem = g ? GlobalLock(g) : nullptr) {
            memcpy(mem, t.c_str(), bytes);
            GlobalUnlock(g);
            ok = SetClipboardData(CF_UNICODETEXT, g) != nullptr;      // danach gehoert der Speicher Windows
        }
        if (!ok) {
            err = GetLastError();
            if (g) GlobalFree(g);
        }
        CloseClipboard();
        if (ok) return true;
    }
    LogUi(mbus::LogKind::Warn, Fmt(TR("Nicht in die Zwischenablage kopiert (Fehler %lu).", "Not copied to the clipboard (error %lu)."), err));
    return false;
}

void CopyRecords()
{
    if (g_tele.empty()) return;
    SetStatus(0, CopyText(InfoText() + L"\r\n\r\n" + RecordsTable(L'\t'))
                     ? TR("Datensätze in die Zwischenablage kopiert", "Records copied to the clipboard")
                     : TR("Datensätze nicht kopiert – die Zwischenablage nimmt sie gerade nicht an", "Records not copied – the clipboard does not accept them right now"));
}

bool SaveUtf8(const std::wstring& path, const std::wstring& text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string b = "\xEF\xBB\xBF";
    b.resize(3 + (size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), b.data() + 3, n, nullptr, nullptr);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = WriteFile(h, b.data(), (DWORD)b.size(), &w, nullptr) && w == b.size();
    CloseHandle(h);
    return ok;
}

bool AskSavePath(std::wstring& path, const wchar_t* filter, const wchar_t* ext, bool overwritePrompt = true)
{
    wchar_t buf[MAX_PATH];
    wcsncpy_s(buf, path.c_str(), _TRUNCATE);
    OPENFILENAMEW of{ sizeof of };
    of.hwndOwner = g_wnd;
    of.lpstrFilter = filter;
    of.lpstrFile = buf;
    of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = ext;
    of.Flags = (overwritePrompt ? OFN_OVERWRITEPROMPT : 0) | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&of)) return false;
    path = buf;
    return true;
}

void SaveCsv()
{
    if (g_tele.empty()) {
        MsgBox(TR("Es gibt noch keine gelesenen Datensätze.", "There are no records read yet."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring id = g_tele[0].h.present ? g_tele[0].h.idText : L"MBus";
    std::wstring path = Fmt(L"%s_%04d-%02d-%02d_%02d%02d.csv", id.c_str(), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    if (!AskSavePath(path, TR("CSV-Datei (*.csv)\0*.csv\0Alle Dateien\0*.*\0", "CSV file (*.csv)\0*.csv\0All files\0*.*\0"), L"csv")) return;
    if (!SaveUtf8(path, RecordsTable(L';'))) MsgBox(TR("Die Datei ließ sich nicht schreiben.", "The file could not be written."), MB_OK | MB_ICONERROR);
    else SetStatus(0, TR("Gespeichert: ", "Saved: ") + path);
}

void SaveLog()
{
    std::wstring path = L"MBusConfBox-Protokoll.txt";
    if (!AskSavePath(path, TR("Textdatei (*.txt)\0*.txt\0Alle Dateien\0*.*\0", "Text file (*.txt)\0*.txt\0All files\0*.*\0"), L"txt")) return;
    if (!SaveUtf8(path, GetText(u.log))) MsgBox(TR("Die Datei ließ sich nicht schreiben.", "The file could not be written."), MB_OK | MB_ICONERROR);
}

// ----------------------------------------------------------------------- Zaehlerliste

const int kMeterCols = 16;

std::wstring MetersPath()
{
    wchar_t env[1024];
    if (GetEnvironmentVariableW(L"MBCB_METERS", env, _countof(env))) return env;      // nur fuer Tests
    wchar_t p[1024];
    GetModuleFileNameW(nullptr, p, _countof(p));
    PathRemoveFileSpecW(p);
    return std::wstring(p) + L"\\MBusConfBox-meters.csv";
}

// Standard-Verlaufsdatei: neben der Zaehlerliste
std::wstring HistoryPathDefault()
{
    std::wstring p = MetersPath();
    return p.substr(0, p.find_last_of(L"\\/") + 1) + L"MBusConfBox-history.csv";
}

void LoadMeters()
{
    g_meters.clear();
    std::vector<meters::Meter> v;
    std::wstring err;
    if (!meters::Load(MetersPath(), v, err, g_de)) {
        g_metersUnread = !err.empty();
        if (g_metersUnread) LogUi(mbus::LogKind::Error, err);
        return;
    }
    for (meters::Meter& m : v) {
        MeterRow r;
        r.m = std::move(m);
        r.m.key = ++g_meterKey;
        g_meters.push_back(std::move(r));
    }
}

// false: Fehler steht in Statuszeile und Protokoll; g_metersDirty bleibt gesetzt, beim Beenden fragt WM_CLOSE nach
bool SaveMeters()
{
    const std::wstring path = MetersPath();
    std::vector<meters::Meter> v;
    for (const MeterRow& r : g_meters) v.push_back(r.m);
    std::wstring s = TR("Die Zählerliste ließ sich nicht speichern: ", "The meter list could not be saved: ") + path;
    g_metersDirty = true;
    if (g_metersUnread && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        // Beim Start war die Datei nicht lesbar, ihre Zaehler fehlen also in der Liste: nicht ueberschreiben, sondern beiseitelegen
        SYSTEMTIME st;
        GetLocalTime(&st);
        const std::wstring old = path.substr(0, path.find_last_of(L'.')) + Fmt(TR("-alt_%04d-%02d-%02d_%02d%02d%02d.csv", "-old_%04d-%02d-%02d_%02d%02d%02d.csv"),
                                                                              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        if (MoveFileW(path.c_str(), old.c_str()))
            LogUi(mbus::LogKind::Warn, TR("Die beim Start nicht lesbare Zählerliste liegt jetzt in ", "The meter list that could not be read at start is now in ") + old);
        else
            s += TR(" (die Datei war beim Start nicht lesbar und bleibt unverändert)", " (the file could not be read at start and stays unchanged)");
    }
    g_metersUnread = g_metersUnread && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!g_metersUnread && meters::Save(path, v, g_de)) {
        g_metersDirty = false;
        return true;
    }
    LogUi(mbus::LogKind::Error, s);
    SetStatus(0, s);
    return false;
}

int MeterIndex(int key)
{
    for (int i = 0; i < (int)g_meters.size(); ++i)
        if (g_meters[i].m.key == key) return i;
    return -1;
}

std::wstring MeterLabel(const meters::Meter& m) { return m.name.empty() ? m.address : m.name + L" (" + m.address + L")"; }

std::wstring MeterMediumName(const meters::Meter& m)
{
    if (m.medium.empty()) return L"";
    return mbus::MediumName((uint8_t)wcstoul(m.medium.c_str(), nullptr, 16), g_de);
}

std::wstring MeterStatus(const MeterRow& r)
{
    if (r.pending) return TR("wartet …", "waiting …");
    if (!r.read) return L"";
    std::wstring s;
    if (r.result != Result::Ok) s = mbus::ResultText(r.result, g_de);
    else if (r.sum.header) s = mbus::StatusText(r.sum.status, g_de, r.sum.fixed);
    else s = TR("gelesen (ohne Kennnummer)", "read (without ID)");
    if (!r.error.empty()) s += L" – " + r.error;
    if (r.result == Result::Ok && !r.sum.note.empty()) s += L" – " + r.sum.note;
    if (!r.mismatch.empty()) s = TR("Achtung, ", "Caution, ") + r.mismatch + TR(" – Zählerstatus: ", " – meter status: ") + s;
    if (r.sim) s += L" · Simulator";            // auch in CSV und Verlauf: keine Messwerte
    return s;
}

// Medium in Worten: gelesen, sonst wie in der Liste
std::wstring ReadMediumName(const MeterRow& r)
{
    return r.read && r.result == Result::Ok && r.sum.header ? std::wstring(mbus::MediumName(r.sum.medium, g_de, r.sum.fixed)) : MeterMediumName(r.m);
}

std::wstring MeterCell(const MeterRow& r, int col)
{
    const meters::Meter& m = r.m;
    const bool ok = r.read && r.result == Result::Ok, head = ok && r.sum.header;
    switch (col) {
    case 0: return m.name;
    case 1: return m.location;
    case 2: return m.address;
    case 3: return std::to_wstring(m.baud);
    case 4: return m.id.empty() && head ? r.sum.id : m.id;             // Liste; ohne Eintrag das Gelesene (z. B. vom Simulator)
    case 5: return m.man.empty() && head ? r.sum.man : m.man;
    case 6:
        if (!m.medium.empty()) return m.medium + L" – " + MeterMediumName(m);
        return head ? Fmt(L"%02X – ", r.sum.medium) + ReadMediumName(r) : L"";
    case 7: return ok ? r.sum.quantity : L"";
    case 8: return ok ? r.sum.value : L"";
    case 9: return ok ? r.sum.unit : L"";
    case 10: return ok ? r.sum.dueValue : L"";
    case 11: return ok ? r.sum.dueDate : L"";
    case 12: return r.read ? r.when : L"";
    case 13:
        if (!r.ctr.attempts) return L"";
        return Fmt(L"%d %% (%d/%d)", r.ctr.ok * 100 / r.ctr.attempts, r.ctr.ok, r.ctr.attempts);
    case 14:
        if (!r.ctr.replyN) return L"";
        return Fmt(TR("Ø %.0f ms, max %.0f", "avg %.0f ms, max %.0f"), r.ctr.replySum / r.ctr.replyN, r.ctr.replyMax);
    default: return MeterStatus(r);
    }
}

std::vector<int> SelectedMeters()
{
    std::vector<int> v;
    for (int i = ListView_GetNextItem(u.mtList, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(u.mtList, i, LVNI_SELECTED))
        if (i < (int)g_meters.size()) v.push_back(i);
    return v;
}

void SelectMeter(int i)
{
    ListView_SetItemState(u.mtList, -1, 0, LVIS_SELECTED);
    if (i < 0 || i >= (int)g_meters.size()) return;
    ListView_SetItemState(u.mtList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(u.mtList, i, FALSE);
}

void UpdateMeterRow(int i)
{
    if (i < 0 || i >= ListView_GetItemCount(u.mtList)) return;
    for (int c = 0; c < kMeterCols; ++c) {
        const std::wstring s = MeterCell(g_meters[i], c);        // festhalten: ListView_SetItemText ist ein Makro aus zwei Anweisungen, ein
        ListView_SetItemText(u.mtList, i, c, (LPWSTR)s.c_str()); // Zwischenwert waere schon freigegeben, wenn die Liste ihn liest
    }
}

void FillMeters()
{
    if (!u.mtList) return;
    std::vector<int> keys;
    for (int i : SelectedMeters()) keys.push_back(g_meters[i].m.key);
    SendMessageW(u.mtList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.mtList);
    for (int i = 0; i < (int)g_meters.size(); ++i) {
        for (int c = 0; c < kMeterCols; ++c) SetCell(u.mtList, i, c, MeterCell(g_meters[i], c));
        if (std::find(keys.begin(), keys.end(), g_meters[i].m.key) != keys.end())
            ListView_SetItemState(u.mtList, i, LVIS_SELECTED, LVIS_SELECTED);
    }
    SendMessageW(u.mtList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(u.mtList, nullptr, TRUE);
}

// Auswahl in der Liste -> Eingabefelder
void ShowMeterFields()
{
    std::vector<int> sel = SelectedMeters();
    if (sel.empty()) return;
    const meters::Meter& m = g_meters[sel[0]].m;
    SetWindowTextW(u.mtName, m.name.c_str());
    SetWindowTextW(u.mtLoc, m.location.c_str());
    SetWindowTextW(u.mtAddr, m.address.c_str());
    SendMessageW(u.mtBaud, CB_SETCURSEL, BaudIndex(m.baud), 0);
}

bool CollectMeterFields(meters::Meter& m)
{
    m.name = Trim(GetText(u.mtName));
    m.location = Trim(GetText(u.mtLoc));
    m.address = Trim(GetText(u.mtAddr));
    int bi = ComboSel(u.mtBaud);
    m.baud = kBauds[bi < 0 ? 3 : bi];
    std::wstring err;
    if (m.address.empty()) err = TR("Bitte die Adresse des Zählers eintragen: Primäradresse (0–250) oder die 8-stellige Kennnummer.",
                                    "Please enter the meter’s address: primary address (0–250) or the 8-digit ID.");
    else meters::CheckAddress(m.address, err, g_de);
    if (err.empty()) return true;
    MsgBox(err, MB_OK | MB_ICONWARNING);
    SetFocus(u.mtAddr);
    return false;
}

// Steht dieselbe Adresse schon in der Liste? (skip = eigener Eintrag)
int FindMeterByAddress(const std::wstring& addr, int skip)
{
    mbus::Target a;
    std::wstring e;
    if (!mbus::ParseTarget(addr, a, e, g_de)) return -1;
    for (int i = 0; i < (int)g_meters.size(); ++i) {
        mbus::Target b;
        if (i == skip || !mbus::ParseTarget(g_meters[i].m.address, b, e, g_de) || a.secondary != b.secondary) continue;
        if (!a.secondary ? a.primary == b.primary
                         : memcmp(a.sec.id, b.sec.id, 4) == 0 && (a.sec.man == 0xFFFF || b.sec.man == 0xFFFF || a.sec.man == b.sec.man))
            return i;
    }
    return -1;
}

bool ConfirmDuplicate(int other, const std::wstring& addr)
{
    if (other < 0) return true;
    return MsgBox(Fmt(TR("Die Adresse %s steht schon in der Liste („%s“).\n\nTrotzdem eintragen?",
                         "The address %s is already in the list (“%s”).\n\nAdd it anyway?"),
                      addr.c_str(), MeterLabel(g_meters[other].m).c_str()),
                  MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

void AddMeter()
{
    MeterRow r;
    if (!CollectMeterFields(r.m) || !ConfirmDuplicate(FindMeterByAddress(r.m.address, -1), r.m.address)) return;
    r.m.key = ++g_meterKey;
    g_meters.push_back(std::move(r));
    const bool saved = SaveMeters();
    FillMeters();
    SelectMeter((int)g_meters.size() - 1);
    if (saved) SetStatus(0, TR("Zähler eingetragen: ", "Meter added: ") + MeterLabel(g_meters.back().m));
}

void ChangeMeter()
{
    std::vector<int> sel = SelectedMeters();
    if (sel.size() != 1) {
        MsgBox(TR("Bitte genau einen Zähler in der Liste wählen.", "Please select exactly one meter in the list."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    meters::Meter m;
    if (!CollectMeterFields(m) || !ConfirmDuplicate(FindMeterByAddress(m.address, sel[0]), m.address)) return;
    if (g_thread) {                              // waehrend der Rueckfrage begonnen: Der Dauerbetrieb liest noch unter der alten Adresse
        MsgBox(TR("Zähler ändern: nicht geändert\n\n", "Change meter: not changed\n\n") + BusyWith() +
                   TR(" Bitte danach noch einmal auf „Ändern“ drücken.", " Please press “Change” again afterwards."),
               MB_OK | MB_ICONWARNING);
        return;
    }
    MeterRow& r = g_meters[sel[0]];
    m.key = r.m.key;
    if (m.address == r.m.address) {
        m.id = r.m.id;
        m.man = r.m.man;
        m.medium = r.m.medium;
    } else {                                     // anderer Zaehler: alte Ablesung gilt nicht mehr
        r.read = r.sim = false;
        r.tele.clear();
        r.sum = {};
        r.error.clear();
        r.mismatch.clear();
    }
    r.m = m;
    const bool saved = SaveMeters();
    FillMeters();
    SelectMeter(sel[0]);
    if (saved) SetStatus(0, TR("Zähler geändert: ", "Meter changed: ") + MeterLabel(r.m));
}

void RemoveMeters()
{
    if (g_thread) return;
    std::vector<int> sel = SelectedMeters();
    if (sel.empty()) {
        MsgBox(TR("Bitte zuerst Zähler in der Liste markieren.", "Please select meters in the list first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring q = sel.size() == 1 ? Fmt(TR("„%s“ aus der Zählerliste entfernen?", "Remove “%s” from the meter list?"), MeterLabel(g_meters[sel[0]].m).c_str())
                                     : Fmt(TR("%u Zähler aus der Liste entfernen?", "Remove %u meters from the list?"), (unsigned)sel.size());
    if (MsgBox(q, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    for (auto it = sel.rbegin(); it != sel.rend(); ++it) g_meters.erase(g_meters.begin() + *it);
    SaveMeters();
    FillMeters();
    SelectMeter(std::min(sel[0], (int)g_meters.size() - 1));
}

void MoveMeter(int dir)
{
    std::vector<int> sel = SelectedMeters();
    if (sel.size() != 1) return;
    const int i = sel[0], j = i + dir;
    if (j < 0 || j >= (int)g_meters.size()) return;
    std::swap(g_meters[i], g_meters[j]);
    SaveMeters();
    FillMeters();
    SelectMeter(j);
}

void MeterFromTop()
{
    SetWindowTextW(u.mtAddr, Trim(GetText(u.addr)).c_str());
    SendMessageW(u.mtBaud, CB_SETCURSEL, std::max(0, ComboSel(u.baud)), 0);
    SetFocus(u.mtName);
}

// Doppelklick: Adresse und Baudrate nach oben, gelesene Datensaetze auf der Seite "Auslesen"
void UseMeter()
{
    std::vector<int> sel = SelectedMeters();
    if (sel.empty()) return;
    const MeterRow& r = g_meters[sel[0]];
    SetWindowTextW(u.addr, r.m.address.c_str());
    SendMessageW(u.baud, CB_SETCURSEL, BaudIndex(r.m.baud), 0);
    UpdatePortStatus();
    if (r.read && r.result == Result::Ok && !r.tele.empty()) {
        g_tele = r.tele;
        FillRecords();
        ShowPage(PgRead);
        SetStatus(0, Fmt(TR("Datensätze von %s, gelesen %s", "Records of %s, read %s"), MeterLabel(r.m).c_str(), r.when.c_str()));
    } else {
        SetStatus(0, Fmt(TR("Adresse übernommen: %s, %d Baud", "Address taken over: %s, %d baud"), r.m.address.c_str(), r.m.baud));
    }
}

// Treffer der Bus-Suche uebernehmen: markierte, ohne Markierung alle
void FoundToMeters()
{
    if (g_found.empty()) {
        MsgBox(TR("Noch keine Treffer – zuerst die Suche starten.", "No results yet – start the scan first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::vector<int> idx;
    for (int i = ListView_GetNextItem(u.scList, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(u.scList, i, LVNI_SELECTED))
        if (i < (int)g_found.size()) idx.push_back(i);
    if (idx.empty())
        for (int i = 0; i < (int)g_found.size(); ++i) idx.push_back(i);
    const int bi = ComboSel(u.baud), baud = kBauds[bi < 0 ? 3 : bi];
    int added = 0, skipped = 0;
    for (int i : idx) {
        const mbus::Found& f = g_found[i];
        MeterRow r;
        r.m.address = mbus::FoundAddress(f);              // leer, wenn der Treffer nicht eindeutig ist: wird uebersprungen
        r.m.baud = baud;
        if (f.haveSec || f.viaSecondary) {
            r.m.id = mbus::BcdId(f.sec.id);
            if (f.sec.man != 0xFFFF) r.m.man = mbus::ManufacturerString(f.sec.man);
            if (f.sec.medium != 0xFF) r.m.medium = Fmt(L"%02X", f.sec.medium);
        }
        std::wstring err;
        bool skip = !meters::CheckAddress(r.m.address, err, g_de) || FindMeterByAddress(r.m.address, -1) >= 0;
        if (!skip && !r.m.id.empty())
            for (const MeterRow& x : g_meters)
                if (x.m.id == r.m.id && (x.m.man.empty() || r.m.man.empty() || x.m.man == r.m.man)) skip = true;
        if (skip) {
            ++skipped;
            continue;
        }
        r.m.name = r.m.medium.empty() ? std::wstring(TR("Zähler", "Meter")) : MeterMediumName(r.m);
        r.m.key = ++g_meterKey;
        g_meters.push_back(std::move(r));
        ++added;
    }
    const bool saved = !added || SaveMeters();
    FillMeters();
    std::wstring s = Fmt(TR("%d Zähler in die Zählerliste übernommen", "%d meter(s) added to the meter list"), added);
    if (skipped) s += Fmt(TR(", %d schon vorhanden oder ohne eindeutige Adresse", ", %d already listed or without a unique address"), skipped);
    LogUi(mbus::LogKind::Info, s);
    if (added) {
        ShowPage(PgMeters);
        SelectMeter((int)g_meters.size() - 1);
    }
    if (saved) SetStatus(0, s);
}

std::wstring NowText()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    return g_de ? Fmt(L"%02d.%02d.%04d %02d:%02d:%02d", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute, t.wSecond)
                : Fmt(L"%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}

bool StartReadMeterList(const std::vector<int>& idx, const std::wstring& title, JobOpt o);

// Gelesene Kennung und Baudrate in den Eintrag uebernehmen; true = etwas hat sich geaendert
bool TakeReadIdentity(MeterRow& r)
{
    const meters::Meter old = r.m;
    if (r.readBaud) r.m.baud = r.readBaud;
    if (r.sum.header) {
        r.m.id = r.sum.id;
        if (!r.sum.man.empty()) r.m.man = r.sum.man;
        r.m.medium = Fmt(L"%02X", r.sum.medium);
    }
    r.mismatch.clear();
    return r.m.baud != old.baud || r.m.id != old.id || r.m.man != old.man || r.m.medium != old.medium;
}

// Nach einer Ablesung von Hand: Kennungen, die nicht zur Liste passen, nur auf Wunsch uebernehmen
void AskOtherIdentity()
{
    std::vector<std::pair<int, std::wstring>> asked;         // Zaehler und die Abweichung, nach der gefragt wird
    std::wstring list;
    for (int key : std::exchange(g_mtOther, {}))
        if (const int i = MeterIndex(key); i >= 0 && !g_meters[i].mismatch.empty()) {
            asked.emplace_back(key, g_meters[i].mismatch);
            if (asked.size() <= 8) list += L"\n• " + MeterLabel(g_meters[i].m) + L": " + g_meters[i].mismatch;
        }
    if (asked.empty() || g_closing) return;
    if (asked.size() > 8) list += Fmt(TR("\n• und %u weitere", "\n• and %u more"), (unsigned)asked.size() - 8);
    if (MsgBox(TR("Unter diesen Adressen hat ein anderer Zähler geantwortet, als in der Liste steht:\n",
                  "At these addresses another meter answered than the one in the list:\n") + list +
                   TR("\n\nSind die Zähler getauscht worden? „Ja“ trägt die gelesenen Kennungen in die Zählerliste ein, „Nein“ lässt die Liste unverändert.",
                      "\n\nWere the meters replaced? “Yes” enters the identifications just read into the meter list, “No” leaves the list unchanged."),
               MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    int n = 0;
    for (const auto& [key, mismatch] : asked)                // solange die Frage offen war, kann der Dauerbetrieb neu gelesen haben
        if (const int i = MeterIndex(key); i >= 0 && !g_meters[i].sim && g_meters[i].mismatch == mismatch) {
            TakeReadIdentity(g_meters[i]);
            UpdateMeterRow(i);
            ++n;
        }
    if (SaveMeters()) SetStatus(0, Fmt(TR("%d Zähler der Liste mit der gelesenen Kennung eingetragen", "%d meter(s) of the list updated with the identification read"), n));
}

void StartReadMeters(bool selectedOnly)
{
    if (g_thread) return;
    if (g_meters.empty()) {
        MsgBox(TR("Die Zählerliste ist leer. Zähler unter „Bus durchsuchen“ mit „In Zählerliste übernehmen“ oder hier oben mit „Eintragen“ hinzufügen.",
                  "The meter list is empty. Add meters on “Scan bus” with “Add to meter list” or here with “Add”."),
               MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::vector<int> idx;
    if (selectedOnly) idx = SelectedMeters();
    else
        for (int i = 0; i < (int)g_meters.size(); ++i) idx.push_back(i);
    if (idx.empty()) {
        MsgBox(TR("Bitte zuerst Zähler in der Liste markieren.", "Please select meters in the list first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    JobOpt o;
    o.onDone = [](Result) { AskOtherIdentity(); };
    StartReadMeterList(idx, TR("Zählerliste auslesen", "Read meter list"), std::move(o));
}

// Die Zaehler idx (Positionen in g_meters) nacheinander lesen. o: im Dauerbetrieb quiet, mit festem Anschluss
bool StartReadMeterList(const std::vector<int>& idx, const std::wstring& title, JobOpt o)
{
    if (g_thread || idx.empty()) return false;
    std::vector<meters::Meter> todo;
    for (int i : idx) todo.push_back(g_meters[i].m);
    const bool nke = Checked(u.nke), all = Checked(u.allTele), autoBaud = Checked(u.mtAutoBaud);
    g_mtOk = g_mtFail = 0;
    g_mtOther.clear();
    g_mtWhy.clear();
    g_mtNone = false;
    o.progress = ProgMeters;
    o.onOk = [] {
        std::wstring s = Fmt(TR("Ablesung fertig: %d gelesen", "Reading finished: %d read"), g_mtOk);
        if (g_mtFail) s += Fmt(TR(", %d ohne Antwort oder mit Fehler", ", %d without reply or with errors"), g_mtFail);
        SetStatus(0, s);
        LogUi(g_mtFail ? mbus::LogKind::Warn : mbus::LogKind::Info, s);
    };
    if (!StartJob(title, [todo, nke, all, autoBaud](mbus::Master& m) {
        const int n = (int)todo.size();
        for (int i = 0; i < n; ++i) {
            if (m.Cancelled()) return Result::Cancelled;
            const meters::Meter& mt = todo[i];
            PostProgress(i, n, MeterLabel(mt));
            m.Log(mbus::LogKind::Info, Fmt(TR("Zähler %d von %d: %s, %d Baud", "Meter %d of %d: %s, %d baud"), i + 1, n, MeterLabel(mt).c_str(), mt.baud));
            auto d = std::make_unique<MeterDone>();
            d->key = mt.key;
            d->baud = mt.baud;
            d->sim = m.Simulated();
            m.ResetCounters(mt.baud);               // nur Telegramme mit der Baudrate der Liste zaehlen (nicht die Baudrate-Suche)
            d->result = meters::ReadMeter(m, mt, nke, all, autoBaud, d->tele, d->newBaud, d->error);
            d->ctr = m.GetCounters();
            d->when = NowText();
            const Result r = d->result;
            PostMessageW(g_wnd, WM_APP_METER, 0, (LPARAM)d.release());
            if (r == Result::Cancelled || r == Result::PortError) return r;
        }
        return Result::Ok;
    }, std::move(o)))
        return false;
    for (int i : idx) {
        g_meters[i].pending = true;
        UpdateMeterRow(i);
    }
    return true;
}

void OnMeterDone(MeterDone& d, bool log = true)
{
    (d.result == Result::Ok ? g_mtOk : g_mtFail)++;
    if (g_cyc.running) g_cyc.done.push_back(d.key);
    const int i = MeterIndex(d.key);
    if (i < 0) return;
    MeterRow& r = g_meters[i];
    const bool good = d.result == Result::Ok;
    r.pending = false;
    r.read = true;
    r.sim = d.sim;
    r.result = d.result;
    r.error = d.error;
    r.when = d.when;
    r.tele = std::move(d.tele);
    r.sum = meters::Summarize(r.tele);
    r.readBaud = !good ? 0 : d.newBaud ? d.newBaud : d.baud;
    r.mismatch = good ? meters::IdentityMismatch(r.m, r.sum, g_de) : std::wstring();
    r.ctr.attempts += d.ctr.attempts;
    r.ctr.ok += d.ctr.ok;
    r.ctr.replyN += d.ctr.replyN;
    r.ctr.replySum += d.ctr.replySum;
    r.ctr.replyMax = std::max(r.ctr.replyMax, d.ctr.replyMax);
    if (good) {
        // Ein anderer Zaehler als eingetragen oder der Simulator: Die Liste bleibt, wie sie ist (die Kennung uebernimmt AskOtherIdentity)
        const bool keep = r.sim || !r.mismatch.empty();
        if (r.readBaud != r.m.baud)
            LogUi(mbus::LogKind::Warn, Fmt(keep ? TR("%s antwortet mit %d statt %d Baud – Zählerliste unverändert", "%s answers at %d instead of %d baud – meter list unchanged")
                                                : TR("%s antwortet mit %d statt %d Baud – in der Zählerliste geändert", "%s answers at %d instead of %d baud – changed in the meter list"),
                                           MeterLabel(r.m).c_str(), r.readBaud, r.m.baud));
        if (!r.mismatch.empty()) {
            LogUi(mbus::LogKind::Warn, MeterLabel(r.m) + L": " + r.mismatch);
            if (!r.sim) g_mtOther.push_back(d.key);
        }
        if (!keep && TakeReadIdentity(r)) SaveMeters();
    }
    UpdateMeterRow(i);
    if (!log) return;
    if (good)
        LogUi(mbus::LogKind::Info, MeterLabel(r.m) + L": " + (r.sum.quantity.empty() ? std::wstring(TR("kein Zählerstand erkannt", "no meter reading found"))
                                                              : r.sum.value.empty()  ? r.sum.quantity + TR(", Stichtagswert ", ", due-date value ") + r.sum.dueValue + L" " + r.sum.unit
                                                                                     : r.sum.quantity + L" " + r.sum.value + L" " + r.sum.unit));
    else
        LogUi(mbus::LogKind::Warn, MeterLabel(r.m) + L": " + MeterStatus(r));
}

// Zaehler, die wegen des Anschlusses nicht gefragt werden konnten: Zeit und Grund gehoeren in Liste und Verlauf,
// sonst stuende dort weiter die vorige Ablesung als Erfolg
void FailMeters(const std::vector<int>& keys, const std::wstring& why)
{
    if (keys.empty()) return;
    g_mtNone = g_mtOk + g_mtFail == 0;
    g_mtWhy = why;
    const std::wstring when = NowText();
    for (int key : keys) {
        MeterDone d;
        d.key = key;
        d.result = Result::PortError;
        d.error = why;
        d.when = when;
        OnMeterDone(d, false);
    }
    LogUi(mbus::LogKind::Warn, Fmt(TR("%d Zähler nicht gelesen: %s", "%d meter(s) not read: %s"), (int)keys.size(), why.c_str()));
}

// Auftrag an der Schnittstelle gescheitert: Was noch wartet, wird nicht mehr gelesen
void FailPendingMeters(const std::wstring& openError)
{
    std::vector<int> keys;
    for (const MeterRow& r : g_meters)
        if (r.pending) keys.push_back(r.m.key);
    FailMeters(keys, openError.empty() ? std::wstring(TR("nicht mehr gefragt, der Anschluss ist ausgefallen", "no longer asked, the port failed")) : FirstLine(openError));
}

void ClearMeterPending()
{
    for (int i = 0; i < (int)g_meters.size(); ++i)
        if (g_meters[i].pending) {
            g_meters[i].pending = false;
            UpdateMeterRow(i);
        }
}

// Eine CSV-Zeile (mit Zeilenende)
std::wstring CsvLine(wchar_t sep, std::initializer_list<std::wstring> cols)
{
    std::wstring s;
    bool first = true;
    for (const std::wstring& c : cols) {
        if (!first) s += sep;
        s += meters::CsvQuote(c, sep);
        first = false;
    }
    return s + L"\r\n";
}

#define TRL(de, d, e) ((de) ? L##d : L##e)

// Kopfzeile der Ablesung (ohne Zeilenende): eine Zeile je Zaehler bzw. je Wert (allRec)
std::wstring MetersHeader(wchar_t sep, bool allRec, bool de)
{
    std::wstring s;
    if (!allRec)
        s = CsvLine(sep, { L"Name", TRL(de, "Ort", "Location"), TRL(de, "Adresse", "Address"), TRL(de, "Baudrate", "Baud rate"), TRL(de, "Kennnummer", "ID"),
                           TRL(de, "Hersteller", "Manufacturer"), L"Medium", TRL(de, "Größe", "Quantity"), TRL(de, "Zählerstand", "Reading"),
                           TRL(de, "Einheit", "Unit"), TRL(de, "Stichtagswert", "Due-date value"), TRL(de, "Stichtag", "Due date"),
                           TRL(de, "Zählerzeit", "Meter time"), TRL(de, "Gelesen", "Read at"), L"Status" });
    else
        s = CsvLine(sep, { L"Name", TRL(de, "Ort", "Location"), TRL(de, "Adresse", "Address"), TRL(de, "Kennnummer", "ID"), TRL(de, "Gelesen", "Read at"),
                           L"Status", L"Nr", TRL(de, "Telegramm", "Telegram"), TRL(de, "Größe", "Quantity"), TRL(de, "Wert", "Value"),
                           TRL(de, "Einheit", "Unit"), TRL(de, "Funktion", "Function"), TRL(de, "Speicher", "Storage"), TRL(de, "Tarif", "Tariff"),
                           TRL(de, "Untereinheit", "Subunit"), TRL(de, "Zusatz", "Extension") });
    s.resize(s.size() - 2);
    return s;
}

// Zeilen eines Zaehlers; bei allRec eine je Datensatz
std::wstring MeterRows(wchar_t sep, const MeterRow& r, bool allRec, int* count = nullptr)
{
    const meters::Meter& m = r.m;
    const bool ok = r.read && r.result == Result::Ok, head = ok && r.sum.header;
    // Die Werte gehoeren zu dem Zaehler, der geantwortet hat: dessen Kennung in die Zeile, nicht die der Liste
    const std::wstring id = head ? r.sum.id : m.id, man = head && !r.sum.man.empty() ? r.sum.man : m.man;
    std::wstring out;
    int n = 0;
    if (!allRec) {
        out = CsvLine(sep, { m.name, m.location, m.address, std::to_wstring(ok ? r.readBaud : m.baud), id, man, ReadMediumName(r), ok ? r.sum.quantity : L"",
                             ok ? r.sum.value : L"", ok ? r.sum.unit : L"", ok ? r.sum.dueValue : L"", ok ? r.sum.dueDate : L"",
                             ok ? r.sum.meterTime : L"", r.read ? r.when : L"", MeterStatus(r) });
        n = 1;
    } else {
        const std::wstring when = r.read ? r.when : L"", status = MeterStatus(r);
        if (ok)
            for (size_t ti = 0; ti < r.tele.size(); ++ti)
                for (const mbus::Record& rec : r.tele[ti].records)
                    out += CsvLine(sep, { m.name, m.location, m.address, id, when, status, std::to_wstring(++n), std::to_wstring(ti + 1), rec.name,
                                          rec.value, rec.unit, mbus::FunctionName(rec.function, g_de), std::to_wstring(rec.storage),
                                          std::to_wstring(rec.tariff), std::to_wstring(rec.subunit), rec.note });
        if (!n) {
            out += CsvLine(sep, { m.name, m.location, m.address, id, when, status, L"", L"", L"", L"", L"", L"", L"", L"", L"", L"" });   // 16 Spalten wie der Kopf
            n = 1;
        }
    }
    if (count) *count += n;
    return out;
}

// Ablesung der ganzen Liste als Tabelle
std::wstring MetersTable(wchar_t sep, bool allRec)
{
    std::wstring out = MetersHeader(sep, allRec, g_de) + L"\r\n";
    for (const MeterRow& r : g_meters) out += MeterRows(sep, r, allRec);
    return out;
}

void SaveMetersCsv()
{
    if (g_meters.empty()) {
        MsgBox(TR("Die Zählerliste ist leer.", "The meter list is empty."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    bool anyRead = std::any_of(g_meters.begin(), g_meters.end(), [](const MeterRow& r) { return r.read; });
    if (!anyRead && MsgBox(TR("Es gibt noch keine Ablesung. Nur die Liste ohne Zählerstände speichern?",
                              "There is no reading yet. Save just the list without meter readings?"),
                           MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring path = Fmt(TR("Ablesung_%04d-%02d-%02d_%02d%02d.csv", "Reading_%04d-%02d-%02d_%02d%02d.csv"), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    if (!AskSavePath(path, TR("CSV-Datei (*.csv)\0*.csv\0Alle Dateien\0*.*\0", "CSV file (*.csv)\0*.csv\0All files\0*.*\0"), L"csv")) return;
    const std::wstring text = MetersTable(L';', Checked(u.mtAllRec));
    if (!SaveUtf8(path, text)) MsgBox(TR("Die Datei ließ sich nicht schreiben.", "The file could not be written."), MB_OK | MB_ICONERROR);
    else SetStatus(0, TR("Gespeichert: ", "Saved: ") + path);
}

// ----------------------------------------------------------------------- Dauerbetrieb (zyklisch auslesen)

const uint64_t kSecond = 10000000ull;            // FILETIME-Einheiten

// "1 Ablesung" / "3 Ablesungen"
std::wstring Count(int n, const wchar_t* one, const wchar_t* many) { return Fmt(L"%d %s", n, n == 1 ? one : many); }
std::wstring Readings(int n) { return Count(n, TR("Ablesung", "reading"), TR("Ablesungen", "readings")); }
std::wstring Rows(int n) { return Count(n, TR("Zeile", "row"), TR("Zeilen", "rows")); }

std::wstring IntervalText(int m)
{
    if (m < 60) return m == 1 ? std::wstring(TR("1 Minute", "1 minute")) : Fmt(TR("%d Minuten", "%d minutes"), m);
    return m == 60 ? std::wstring(TR("1 Stunde", "1 hour")) : Fmt(TR("%d Stunden", "%d hours"), m / 60);
}

int CycleMinutesSel()
{
    int i = ComboSel(u.mtCycMin);
    return i >= 0 && i < (int)_countof(kCycleMin) ? kCycleMin[i] : 15;
}

// Verlaufsdatei aus dem Feld; ein Name ohne Ordner liegt neben der EXE
std::wstring HistoryPath()
{
    std::wstring p = Trim(GetText(u.mtHist));
    if (p.empty()) return HistoryPathDefault();
    if (PathIsRelativeW(p.c_str())) {
        std::wstring d = HistoryPathDefault();
        p = d.substr(0, d.find_last_of(L"\\/") + 1) + p;
    }
    return p;
}

// Pfad in Ordner (mit Schraegstrich), Name und Endung (mit Punkt) zerlegen
void SplitPath(const std::wstring& path, std::wstring& dir, std::wstring& name, std::wstring& ext)
{
    const size_t s = path.find_last_of(L"\\/") + 1;            // npos + 1 = 0
    const size_t dot = path.find_last_of(L'.');
    const size_t e = dot == std::wstring::npos || dot <= s ? path.size() : dot;
    dir = path.substr(0, s);
    name = path.substr(s, e - s);
    ext = path.substr(e);
}

const wchar_t kSimHistory[] = L"-Simulator";

bool IsSimHistory(const std::wstring& path)
{
    std::wstring dir, name, ext;
    SplitPath(path, dir, name, ext);
    const size_t n = wcslen(kSimHistory);
    return name.size() >= n && _wcsicmp(name.c_str() + name.size() - n, kSimHistory) == 0;
}

// Verlaufsdatei zum Anschluss: Beispielwerte des Simulators kommen in eine eigene Datei, nie in eine Messreihe
std::wstring HistoryPathFor(const std::wstring& portName)
{
    const std::wstring p = HistoryPath();
    if (!port::IsSimulator(portName) || IsSimHistory(p)) return p;
    std::wstring dir, name, ext;
    SplitPath(p, dir, name, ext);
    return dir + name + kSimHistory + ext;
}

// Was am festen Anschluss des Dauerbetriebs nicht stimmt (leer = nichts), nach dem letzten Einlesen der Anschluesse
std::wstring CyclePortProblem()
{
    if (port::IsSimulator(g_cyc.port) || port::IsNetwork(g_cyc.port)) return {};
    const int i = FindPort(g_com, g_cyc.port);
    if (i < 0) return g_cyc.port + TR(" ist nicht angeschlossen", " is not connected");
    const port::PortInfo& now = g_com[i];
    const bool ids = !now.id.empty() && !g_cyc.portId.empty();
    if (ids ? _wcsicmp(now.id.c_str(), g_cyc.portId.c_str()) == 0 : now.label == g_cyc.portLabel) return {};
    return Fmt(TR("an %s steckt jetzt ein anderes Gerät als beim Start", "%s is now a different device than at the start"), g_cyc.port.c_str());
}

std::vector<std::wstring> HistoryHeaders(bool allRec)
{
    return { MetersHeader(L';', allRec, g_de), MetersHeader(L';', allRec, !g_de) };
}

// Was eine faellige Ablesung des Dauerbetriebs gerade aufhaelt (nullptr = nichts)
const wchar_t* CycleWaitReason()
{
    if (g_thread) return TR("der laufende Auftrag", "the current job");
    if (g_gwTesting) return TR("die Gateway-Prüfung", "the gateway test");
    if (DriverInstallRunning()) return TR("die Treiberinstallation", "the driver installation");
    return nullptr;
}

void UpdateCycleUi()
{
    if (!u.mtCycStart) return;
    SetWindowTextW(u.mtCycStart, g_cyc.on ? TR("Zyklisch beenden", "Stop cyclic reading") : TR("Zyklisch auslesen", "Read cyclically"));
    // nach "Zyklisch beenden" erst wieder starten, wenn die letzte Ablesung eingetragen ist (StartCycle setzt g_cyc zurueck)
    EnableWindow(u.mtCycStart, g_cyc.on || !g_cyc.running);
    EnableWindow(u.mtCycMin, !g_cyc.on);
    EnableWindow(u.mtCycSel, !g_cyc.on);
    EnableWindow(u.mtHist, !g_cyc.on);
    EnableWindow(u.mtHistBrowse, !g_cyc.on && !g_thread && !g_job);
    EnableWindow(u.mtAllRec, !g_cyc.on);            // das Format der Verlaufsdatei bleibt waehrend des Dauerbetriebs gleich
    std::wstring s;
    const std::wstring lost = g_cyc.lost ? Fmt(TR(", %d ausgefallen", ", %d missed"), g_cyc.lost) : std::wstring();
    if (g_cyc.on) {
        const std::wstring bad = CyclePortProblem();
        if (g_cyc.running)
            s = TR("Liest gerade …", "Reading …");
        else if (!bad.empty() && g_cyc.next > meters::LocalNow())
            s = bad + Fmt(TR(" – nächste Ablesung %s", " – next reading %s"), meters::SlotText(g_cyc.next, g_de).c_str());
        else if (g_cyc.next > meters::LocalNow())
            s = Fmt(TR("Nächste Ablesung %s", "Next reading %s"), meters::SlotText(g_cyc.next, g_de).c_str());
        else if (const wchar_t* why = CycleWaitReason())   // faellig, aber etwas anderes laeuft noch (next 0 = erste Ablesung)
            s = Fmt(g_cyc.next ? TR("Nächste Ablesung, sobald %s fertig ist", "Next reading as soon as %s has finished")
                               : TR("Erste Ablesung, sobald %s fertig ist", "First reading as soon as %s has finished"),
                    why);
        else
            s = TR("Ablesung startet …", "Reading starts …");
        if (g_cyc.pendingRows)
            s += Fmt(TR(" · %s noch nicht gespeichert: Die Datei %s", " · %s not saved yet: the file %s"), Rows(g_cyc.pendingRows).c_str(), g_cyc.fileWhy.c_str());
        s += L" · " + (port::IsSimulator(g_cyc.port) ? std::wstring(L"Simulator") : g_cyc.port) + L" · " + Readings(g_cyc.runs) + lost + L", " + Rows(g_cyc.rows);
    } else if (g_cyc.running) {
        s = TR("Beendet – die letzte Ablesung wird noch eingetragen …", "Stopped – the last reading is still being added …");
    } else if (g_cyc.runs || g_cyc.lost) {
        s = TR("Beendet – ", "Stopped – ") + Readings(g_cyc.runs) + lost + L", " + Rows(g_cyc.rows);
        if (g_cyc.pendingRows) s += Fmt(TR(" · %s warten", " · %s waiting"), Rows(g_cyc.pendingRows).c_str());
    } else {
        s = TR("Aus. Jede Ablesung kommt ans Ende der Verlaufsdatei (zur vollen Minute, Viertelstunde, Stunde …).",
               "Off. Each reading is appended to the history file (on the full minute, quarter hour, hour …).");
    }
    if (s != g_cyc.info) {
        SetWindowTextW(u.mtCycInfo, s.c_str());
        g_cyc.info = s;
    }
}

void HistoryPendingDone();

// Wartende Zeilen an die Verlaufsdatei haengen; false = Datei gesperrt oder Fehler (Zeilen bleiben vorgemerkt)
bool WriteHistoryPending()
{
    if (g_cyc.pending.empty()) return true;
    DWORD err = 0;
    const meters::Append r = meters::AppendCsv(g_cyc.path, HistoryHeaders(g_cyc.allRec), g_cyc.pending, &err);
    if (r == meters::Append::Ok) {
        g_cyc.rows += g_cyc.pendingRows;
        HistoryPendingDone();
        if (!g_cyc.fileWhy.empty())
            LogUi(mbus::LogKind::Info, TR("Verlaufsdatei wieder beschreibbar – Zeilen nachgetragen.", "History file writable again – rows added."));
        g_cyc.fileWhy.clear();
        return true;
    }
    const std::wstring why = r == meters::Append::HeaderMismatch ? std::wstring(TR("hat inzwischen andere Spalten", "now has different columns"))
                             : err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION
                                 ? std::wstring(TR("ist gerade in einem anderen Programm geöffnet, z. B. in Excel", "is open in another program right now, e.g. in Excel"))
                             : err == ERROR_PATH_NOT_FOUND || err == ERROR_NOT_READY
                                 ? std::wstring(TR("ist nicht erreichbar, der Ordner oder das Laufwerk fehlt", "cannot be reached, the folder or drive is missing"))
                             : err == ERROR_DISK_FULL || err == ERROR_HANDLE_DISK_FULL
                                 ? std::wstring(TR("nimmt nichts mehr auf, das Laufwerk ist voll", "takes no more data, the drive is full"))
                                 : Fmt(TR("lässt sich nicht schreiben (Windows-Fehler %lu)", "cannot be written (Windows error %lu)"), err);
    if (why != g_cyc.fileWhy)
        LogUi(mbus::LogKind::Warn, Fmt(TR("Die Verlaufsdatei %s %s. Die Zeilen werden nachgetragen, sobald es geht.",
                                          "The history file %s %s. The rows are added as soon as possible."),
                                       g_cyc.path.c_str(), why.c_str()));
    g_cyc.fileWhy = why;
    return false;
}

// Wartende Zeilen in eine eigene Datei: neben der Verlaufsdatei, sonst (Laufwerk weg, voll oder schreibgeschuetzt) neben dem
// Programm oder im Ordner fuer temporaere Dateien. path = Datei bzw. Vorschlag fuer den Dateidialog
bool SaveHistoryAside(std::wstring& path, const std::wstring& text)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring dir, name, ext, prog, x;
    SplitPath(g_cyc.path, dir, name, ext);
    SplitPath(MetersPath(), prog, x, x);
    const std::wstring file = name + Fmt(TR("-Nachtrag_%04d-%02d-%02d_%02d%02d%02d.csv", "-addendum_%04d-%02d-%02d_%02d%02d%02d.csv"), st.wYear, st.wMonth, st.wDay,
                                         st.wHour, st.wMinute, st.wSecond);
    wchar_t tmp[MAX_PATH + 1] = {};
    if (!GetTempPathW(_countof(tmp), tmp)) tmp[0] = 0;
    for (const std::wstring& d : { dir, prog, std::wstring(tmp) }) {
        if (d.empty()) continue;
        path = d + file;
        if (meters::WriteUtf8File(path, text)) return true;
    }
    path = file;
    return false;
}

void HistoryPendingDone()
{
    g_cyc.pending.clear();
    g_cyc.pendingRows = 0;
}

// Beim Beenden: wartende Zeilen unterbringen, in der Verlaufsdatei oder in einer eigenen. Aus der Warteschlange kommen sie erst,
// wenn sie gespeichert sind oder der Benutzer sie ausdruecklich verwirft. false = noch offen (nur ohne ask)
bool FinishHistoryPending(bool ask)
{
    while (!g_cyc.pending.empty() && !WriteHistoryPending()) {
        if (ask && MsgBox(Fmt(TR("%s noch nicht in der Verlaufsdatei:\n%s\n\nDie Datei %s.\n\n„Ja“ versucht es noch einmal. „Nein“ legt die Zeilen in "
                                 "einer eigenen Datei ab.",
                                 "%s not yet in the history file:\n%s\n\nThe file %s.\n\n“Yes” tries again. “No” stores the rows in a separate file."),
                              (Rows(g_cyc.pendingRows) + (g_cyc.pendingRows == 1 ? TR(" steht", " is") : TR(" stehen", " are"))).c_str(), g_cyc.path.c_str(),
                              g_cyc.fileWhy.c_str()),
                          MB_YESNO | MB_ICONWARNING) == IDYES)
            continue;
        const std::wstring text = MetersHeader(L';', g_cyc.allRec, g_de) + L"\r\n" + g_cyc.pending, rows = Rows(g_cyc.pendingRows);
        std::wstring path;
        bool saved = SaveHistoryAside(path, text);
        if (!saved) {
            LogUi(mbus::LogKind::Error, Fmt(TR("%s der Verlaufsdatei ließen sich weder dort noch neben dem Programm oder im Ordner für temporäre Dateien speichern.",
                                               "%s of the history file could not be saved there, next to the program or in the folder for temporary files."), rows.c_str()));
            if (!ask) return false;
            MsgBox(Fmt(TR("%s der Verlaufsdatei ließen sich nirgends speichern.\n\nBitte im nächsten Fenster einen Ordner auf einem anderen Laufwerk wählen.",
                          "%s of the history file could not be saved anywhere.\n\nPlease choose a folder on another drive in the next window."), rows.c_str()),
                   MB_OK | MB_ICONERROR);
            if (AskSavePath(path, TR("CSV-Datei (*.csv)\0*.csv\0Alle Dateien\0*.*\0", "CSV file (*.csv)\0*.csv\0All files\0*.*\0"), L"csv")) {
                saved = meters::WriteUtf8File(path, text);
            } else if (MsgBox(Fmt(TR("%s verwerfen?\n\nDie Messwerte sind dann verloren. „Nein“ versucht es noch einmal.",
                                     "Discard %s?\n\nThe readings are then lost. “No” tries again."), rows.c_str()),
                              MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                LogUi(mbus::LogKind::Error, Fmt(TR("%s der Verlaufsdatei auf Wunsch verworfen.", "%s of the history file discarded on request."), rows.c_str()));
                HistoryPendingDone();
            }
            if (!saved) continue;
        }
        const std::wstring s = Fmt(TR("%s der Verlaufsdatei in %s abgelegt.", "%s of the history file stored in %s."), rows.c_str(), path.c_str());
        LogUi(mbus::LogKind::Warn, s);
        SetStatus(0, s);
        HistoryPendingDone();
        if (ask) MsgBox(s, MB_OK | MB_ICONINFORMATION);              // der Ort kann ein anderer sein als der der Verlaufsdatei
    }
    return g_cyc.pending.empty();
}

// Gelesene Zaehler des Durchlaufs als Zeilen fuer den Verlauf vormerken; Rueckgabe: davon erfolgreich gelesen
int QueueHistoryRows()
{
    int ok = 0;
    for (int key : g_cyc.done)
        if (const int i = MeterIndex(key); i >= 0) {
            g_cyc.pending += MeterRows(L';', g_meters[i], g_cyc.allRec, &g_cyc.pendingRows);
            if (g_meters[i].result == Result::Ok) ++ok;
        }
    g_cyc.done.clear();
    return ok;
}

void StopCycle(bool ask)
{
    if (!g_cyc.on) return;
    g_cyc.on = false;
    KillTimer(g_wnd, TIMER_CYCLE);
    SetThreadExecutionState(ES_CONTINUOUS);         // Energiesparmodus wieder erlauben
    LogUi(mbus::LogKind::Info, Fmt(TR("Dauerbetrieb beendet: %s, %s in %s%s", "Continuous reading stopped: %s, %s in %s%s"),
                                   (Readings(g_cyc.runs) + (g_cyc.lost ? Fmt(TR(", %d ausgefallen", ", %d missed"), g_cyc.lost) : L"")).c_str(),
                                   Rows(g_cyc.rows).c_str(), g_cyc.path.c_str(),
                                   g_cyc.running ? TR(" (die laufende Ablesung wird noch eingetragen)", " (the current reading is still added)") : L""));
    UpdateCycleUi();
    UpdatePortStatus();
    if (!g_cyc.running) {                            // sonst nach dem laufenden Durchlauf
        FinishHistoryPending(ask);
        UpdateCycleUi();
    }
}

// Naechster Termin im Raster ab Mitternacht; die erste Ablesung laeuft sofort, die zweite nicht gleich danach
void PlanNextReading(bool afterFirst)
{
    const uint64_t step = (uint64_t)g_cyc.minutes * 60 * kSecond, now = meters::LocalNow();
    uint64_t next = meters::NextSlot(g_cyc.started, g_cyc.minutes);
    if (afterFirst && next - g_cyc.started < step / 2) next += step;
    if (next <= now) next = meters::NextSlot(now, g_cyc.minutes);
    g_cyc.next = next;
}

void CycleFinished(Result r)
{
    g_cyc.running = false;
    const bool lost = g_mtNone;                      // kein einziger Zaehler gefragt: Anschluss fehlt oder laesst sich nicht oeffnen
    const bool again = std::exchange(g_cyc.catchUp, false);
    ++(lost ? g_cyc.lost : g_cyc.runs);
    const int all = (int)g_cyc.done.size(), ok = QueueHistoryRows();
    WriteHistoryPending();
    if (!g_cyc.on) {                                 // waehrend der Ablesung beendet
        FinishHistoryPending(true);
        UpdateCycleUi();
        return;
    }
    PlanNextReading(g_cyc.runs + g_cyc.lost == 1);
    g_cyc.brokeAt = 0;
    if (r == Result::PortError && !again) {          // Anschluss verschwunden: einmal nachholen, sobald er wieder da ist
        g_com = port::Enumerate();
        g_cyc.missed = !CyclePortProblem().empty();
        if (!g_cyc.missed) g_cyc.brokeAt = GetTickCount64() * 10000;    // Windows meldet das Abziehen mitunter erst danach (CycleTick)
    }
    std::wstring s = lost ? Fmt(TR("Dauerbetrieb: Ablesung ausgefallen, %s", "Continuous: reading missed, %s"), g_mtWhy.c_str())
                          : Fmt(r == Result::PortError ? TR("Dauerbetrieb: Ablesung %d unterbrochen (Fehler am Anschluss), %d gelesen",
                                                            "Continuous: reading %d interrupted (port error), %d read")
                                                       : TR("Dauerbetrieb: Ablesung %d fertig, %d gelesen", "Continuous: reading %d finished, %d read"),
                                g_cyc.runs, ok);
    if (!lost && all > ok) s += Fmt(TR(", %d ohne Antwort oder mit Fehler", ", %d without reply or with errors"), all - ok);
    if (r == Result::Cancelled) s += TR(" (abgebrochen)", " (cancelled)");
    s += Fmt(TR(" – nächste %s", " – next %s"), meters::SlotText(g_cyc.next, g_de).c_str());
    SetStatus(0, s);
    UpdateCycleUi();
}

// Eine Ablesung ist faellig: starten oder, wenn der Anschluss fehlt, mit Zeit und Grund in den Verlauf eintragen. Auf einen
// anderen Anschluss weicht der Dauerbetrieb nie aus.
void CycleDue(uint64_t now)
{
    std::vector<int> idx, keys;
    for (int i = 0; i < (int)g_meters.size(); ++i)
        if (g_cyc.keys.empty() || std::find(g_cyc.keys.begin(), g_cyc.keys.end(), g_meters[i].m.key) != g_cyc.keys.end()) {
            idx.push_back(i);
            keys.push_back(g_meters[i].m.key);
        }
    if (idx.empty()) {
        LogUi(mbus::LogKind::Warn, TR("Keine Zähler mehr für den Dauerbetrieb in der Liste.", "No meters left in the list for continuous reading."));
        StopCycle(true);
        return;
    }
    g_com = port::Enumerate();                       // auch wenn Windows das Abziehen noch nicht gemeldet hat
    std::wstring bad = CyclePortProblem();
    g_cyc.started = now;
    g_cyc.done.clear();
    if (!bad.empty() && g_cyc.catchUp) {             // beim Nachholen schon wieder weg: Dieser Termin steht schon als ausgefallen im Verlauf
        g_cyc.catchUp = false;
        PlanNextReading(false);
        LogUi(mbus::LogKind::Warn, Fmt(TR("Dauerbetrieb: %s – weiter mit der nächsten Ablesung %s", "Continuous: %s – continuing with the next reading %s"), bad.c_str(),
                                       meters::SlotText(g_cyc.next, g_de).c_str()));
        return;
    }
    g_cyc.running = true;
    if (bad.empty()) {
        JobOpt o;
        o.quiet = true;
        o.port = g_cyc.port;
        o.onDone = [](Result r) { CycleFinished(r); };
        if (StartReadMeterList(idx, Fmt(TR("Dauerbetrieb, Ablesung %d", "Continuous, reading %d"), g_cyc.runs + 1), std::move(o))) return;
        bad = TR("die Ablesung ließ sich nicht starten", "the reading could not be started");
    }
    g_mtOk = g_mtFail = 0;
    g_mtOther.clear();
    FailMeters(keys, bad);
    CycleFinished(Result::PortError);
}

// Uhr zurueckgestellt (Ende der Sommerzeit, Zeitabgleich): den Termin mitnehmen, sonst faellt so lange jede Ablesung aus
void CheckClock(uint64_t now, uint64_t up)
{
    const uint64_t expect = g_cyc.clock + (up - g_cyc.up);
    if (g_cyc.clock && now + 2 * kSecond < expect) {
        const uint64_t back = expect - now;
        g_cyc.started -= std::min(g_cyc.started, back);
        if (g_cyc.next)
            g_cyc.next = g_cyc.catchUp && !g_cyc.running ? now + 3 * kSecond : meters::SlotAfterClockBack(g_cyc.next, back, g_cyc.minutes);
        std::wstring s = Fmt(TR("Dauerbetrieb: Die Uhr wurde um %u min %02u s zurückgestellt", "Continuous: the clock was set back by %u min %02u s"),
                             (unsigned)(back / kSecond / 60), (unsigned)(back / kSecond % 60));
        if (!g_cyc.running && g_cyc.next) s += TR(" – nächste Ablesung ", " – next reading ") + meters::SlotText(g_cyc.next, g_de);
        LogUi(mbus::LogKind::Info, s);
    }
    g_cyc.clock = now;
    g_cyc.up = up;
}

void CycleTick()
{
    static bool inTick = false;                      // Meldungsfenster laufen mit eigener Nachrichtenschleife
    if (!g_cyc.on || inTick) return;
    inTick = true;
    const uint64_t now = meters::LocalNow(), up = GetTickCount64() * 10000;
    CheckClock(now, up);
    if (!g_cyc.pending.empty() && !g_cyc.running && up >= g_cyc.retryAt && !WriteHistoryPending()) g_cyc.retryAt = up + 30 * kSecond;
    if (g_cyc.brokeAt && !g_cyc.running) {
        if (!CyclePortProblem().empty()) g_cyc.missed = true;
        if (g_cyc.missed || up - g_cyc.brokeAt > 10 * kSecond) g_cyc.brokeAt = 0;
    }
    if (g_cyc.missed && !g_cyc.running && CyclePortProblem().empty()) {
        g_cyc.missed = false;
        if (g_cyc.next > now + 3 * kSecond) {        // kurz warten: Der Adapter hat sich eben erst angemeldet
            g_cyc.next = now + 3 * kSecond;
            g_cyc.catchUp = true;
        }
        LogUi(mbus::LogKind::Info, Fmt(TR("Dauerbetrieb: %s ist wieder da – die ausgefallene Ablesung wird nachgeholt.",
                                          "Continuous: %s is back – the missed reading is made up for."), g_cyc.port.c_str()));
    }
    UpdateCycleUi();
    if (!g_cyc.running && !CycleWaitReason() && now >= g_cyc.next) {   // laeuft noch etwas anderes, beim naechsten Takt wieder versuchen
        CycleDue(now);
        UpdateCycleUi();
    }
    inTick = false;
}

void StartCycle()
{
    if (g_cyc.on) return;
    if (g_cyc.running) {                             // nach "Zyklisch beenden": CycleFinished traegt die Zeilen noch in den alten Verlauf ein
        MsgBox(TR("Die letzte Ablesung des Dauerbetriebs wird noch eingetragen – bitte einen Moment warten.",
                  "The last cyclic reading is still being added to the history file – please wait a moment."),
               MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (g_meters.empty()) {
        MsgBox(TR("Die Zählerliste ist leer.", "The meter list is empty."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    // Der Dauerbetrieb bleibt an dem Anschluss, der jetzt oben gewaehlt ist
    const std::wstring portName = TopPortName();
    g_com = port::Enumerate();
    if (portName.empty() || PortMissing(portName)) {
        MsgBox(portName.empty() ? std::wstring(TR("Bitte zuerst oben einen Anschluss wählen.", "Please choose a port above first."))
                                : Fmt(TR("%s ist nicht angeschlossen.\n\nBitte den Adapter anstecken oder oben einen anderen Anschluss wählen.",
                                         "%s is not connected.\n\nPlease plug in the adapter or choose another port above."), portName.c_str()),
               MB_OK | MB_ICONWARNING);
        return;
    }
    if (g_radio && !port::IsSimulator(portName) && _wcsicmp(g_radio->port.c_str(), portName.c_str()) == 0) {
        MsgBox(Fmt(TR("%s ist gerade vom Funkempfang belegt (Seite „Funkzähler“).", "%s is in use by radio reception (page “Radio meters”)."), portName.c_str()),
               MB_OK | MB_ICONWARNING);
        return;
    }
    std::vector<int> keys;
    if (Checked(u.mtCycSel)) {
        for (int i : SelectedMeters()) keys.push_back(g_meters[i].m.key);
        if (keys.empty()) {
            MsgBox(TR("Bitte zuerst die Zähler für den Dauerbetrieb in der Liste markieren.", "Please select the meters for continuous reading in the list first."),
                   MB_OK | MB_ICONINFORMATION);
            return;
        }
    }
    const bool allRec = Checked(u.mtAllRec);
    const std::wstring path = HistoryPathFor(portName);
    if (!port::IsSimulator(portName) && IsSimHistory(path)) {
        MsgBox(Fmt(TR("Diese Datei ist für Beispielwerte des Simulators gedacht:\n%s\n\nBitte für Messwerte eine andere Verlaufsdatei wählen.",
                      "This file is meant for sample values from the simulator:\n%s\n\nPlease choose another history file for real readings."), path.c_str()),
               MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring first;
    bool exists = false;
    if (!meters::ReadFirstLine(path, first, exists)) {
        MsgBox(Fmt(TR("Die Verlaufsdatei lässt sich nicht lesen:\n%s", "The history file cannot be read:\n%s"), path.c_str()), MB_OK | MB_ICONERROR);
        return;
    }
    const auto same = HistoryHeaders(allRec), other = HistoryHeaders(!allRec);
    if (exists && std::find(same.begin(), same.end(), first) == same.end()) {
        if (std::find(other.begin(), other.end(), first) != other.end())
            MsgBox(Fmt(allRec ? TR("Die Verlaufsdatei enthält eine Zeile je Zähler:\n%s\n\nBitte „Alle Datensätze“ ausschalten oder eine andere Datei wählen.",
                                   "The history file holds one row per meter:\n%s\n\nPlease turn off “All records” or choose another file.")
                              : TR("Die Verlaufsdatei enthält eine Zeile je Wert:\n%s\n\nBitte „Alle Datensätze“ einschalten oder eine andere Datei wählen.",
                                   "The history file holds one row per value:\n%s\n\nPlease turn on “All records” or choose another file."),
                       path.c_str()),
                   MB_OK | MB_ICONINFORMATION);
        else
            MsgBox(Fmt(TR("Die Datei hat andere Spalten und ist wohl keine Verlaufsdatei von MBusConfBox:\n%s\n\nBitte eine andere Datei wählen.",
                          "The file has different columns and is probably not a MBusConfBox history file:\n%s\n\nPlease choose another file."),
                       path.c_str()),
                   MB_OK | MB_ICONWARNING);
        return;
    }
    {
        std::wstring dir = path.substr(0, path.find_last_of(L"\\/"));
        DWORD a = GetFileAttributesW(dir.c_str());
        if (dir.empty() || a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
            MsgBox(Fmt(TR("Den Ordner für die Verlaufsdatei gibt es nicht:\n%s", "The folder for the history file does not exist:\n%s"), dir.c_str()),
                   MB_OK | MB_ICONERROR);
            return;
        }
    }
    if (!FinishHistoryPending(true)) return;         // Zeilen des vorigen Dauerbetriebs, die noch nicht gespeichert sind
    g_cyc = Cycle{};
    g_cyc.on = true;
    g_cyc.port = portName;
    if (const int i = FindPort(g_com, portName); i >= 0) {
        g_cyc.portLabel = g_com[i].label;
        g_cyc.portId = g_com[i].id;
    }
    g_cyc.allRec = allRec;
    g_cyc.minutes = CycleMinutesSel();
    g_cyc.path = path;
    g_cyc.keys = std::move(keys);
    g_cyc.since = meters::LocalNow();
    g_cyc.next = 0;                                  // erste Ablesung sofort
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);   // PC nicht schlafen legen, solange der Dauerbetrieb laeuft
    SetTimer(g_wnd, TIMER_CYCLE, 1000, nullptr);
    LogUi(mbus::LogKind::Info, Fmt(TR("Dauerbetrieb gestartet: %s alle %s über %s, Verlauf in %s", "Continuous reading started: %s every %s via %s, history in %s"),
                                   g_cyc.keys.empty() ? Count((int)g_meters.size(), TR("Zähler", "meter"), TR("Zähler", "meters")).c_str()
                                                      : Count((int)g_cyc.keys.size(), TR("markierter Zähler", "selected meter"),
                                                              TR("markierte Zähler", "selected meters")).c_str(),
                                   IntervalText(g_cyc.minutes).c_str(), g_cyc.portLabel.empty() ? portName.c_str() : g_cyc.portLabel.c_str(), path.c_str()));
    UpdatePortStatus();
    CycleTick();
}

void BrowseHistory()
{
    std::wstring path = HistoryPath();
    if (!AskSavePath(path, TR("CSV-Datei (*.csv)\0*.csv\0Alle Dateien\0*.*\0", "CSV file (*.csv)\0*.csv\0All files\0*.*\0"), L"csv", false)) return;
    SetWindowTextW(u.mtHist, path.c_str());
}

void OpenHistory()
{
    const std::wstring path = g_cyc.on || g_cyc.running ? g_cyc.path : HistoryPathFor(TopPortName());
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MsgBox(Fmt(TR("Die Verlaufsdatei gibt es noch nicht:\n%s\n\nSie entsteht bei der ersten zyklischen Ablesung.",
                      "The history file does not exist yet:\n%s\n\nIt is created by the first cyclic reading."),
                   path.c_str()),
               MB_OK | MB_ICONINFORMATION);
        return;
    }
    ShellExecuteW(g_wnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ----------------------------------------------------------------------- Menue, Hilfe

HMENU BuildMenu()
{
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, IDM_READ, TR("Zähler &lesen\tF5", "&Read meter\tF5"));
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_COPY, TR("Datensätze &kopieren", "&Copy records"));
    AppendMenuW(file, MF_STRING, IDM_CSV, TR("Datensätze als &CSV speichern …\tStrg+S", "Save records as &CSV …\tCtrl+S"));
    AppendMenuW(file, MF_STRING, IDM_SAVELOG, TR("&Protokoll speichern …", "Save &log …"));
    AppendMenuW(file, MF_STRING, IDM_CLEARLOG, TR("Protokoll &leeren", "C&lear log"));
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_RELEASE, TR("Anschluss &freigeben (für andere Programme)", "Release &port (for other programs)"));
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_EXIT, TR("&Beenden", "E&xit"));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, TR("&Datei", "&File"));

    HMENU set = CreatePopupMenu();
    AppendMenuW(set, MF_STRING | (g_set.autoRead ? MF_CHECKED : 0), IDM_AUTOREAD, TR("Nach dem Schreiben neu &lesen", "&Read again after writing"));
    AppendMenuW(set, MF_SEPARATOR, 0, nullptr);
    HMENU lang = CreatePopupMenu();
    AppendMenuW(lang, MF_STRING, IDM_LANG0, TR("&Automatisch (Windows)", "&Automatic (Windows)"));
    AppendMenuW(lang, MF_STRING, IDM_LANG0 + 1, L"&Deutsch");
    AppendMenuW(lang, MF_STRING, IDM_LANG0 + 2, L"&English");
    int li = _wcsicmp(g_set.lang.c_str(), L"de") == 0 ? 1 : _wcsicmp(g_set.lang.c_str(), L"en") == 0 ? 2 : 0;
    CheckMenuRadioItem(lang, IDM_LANG0, IDM_LANG0 + 2, IDM_LANG0 + li, MF_BYCOMMAND);
    AppendMenuW(set, MF_POPUP, (UINT_PTR)lang, TR("&Sprache", "&Language"));
    HMENU th = CreatePopupMenu();
    AppendMenuW(th, MF_STRING, IDM_THEME0, TR("Wie &Windows", "Like &Windows"));
    AppendMenuW(th, MF_STRING, IDM_THEME0 + 1, TR("&Hell", "&Light"));
    AppendMenuW(th, MF_STRING | (DarkModeSupported() ? 0 : MF_GRAYED), IDM_THEME0 + 2, TR("&Dunkel", "&Dark"));   // erst ab Windows 10 (1809)
    CheckMenuRadioItem(th, IDM_THEME0, IDM_THEME0 + 2, IDM_THEME0 + (int)g_set.theme, MF_BYCOMMAND);
    AppendMenuW(set, MF_POPUP, (UINT_PTR)th, TR("&Darstellung", "&Appearance"));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)set, TR("&Einstellungen", "&Settings"));

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, IDM_HELP, TR("&Kurzanleitung", "&Quick guide"));
    AppendMenuW(help, MF_STRING, IDM_ABOUT, TR("&Info …", "&About …"));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, TR("&Hilfe", "&Help"));
    return bar;
}

void RebuildMenu()
{
    HMENU old = GetMenu(g_wnd);
    SetMenu(g_wnd, BuildMenu());
    if (old) DestroyMenu(old);
    if (g_thread) EnableMenuItem(GetMenu(g_wnd), IDM_READ, MF_GRAYED);
    DrawMenuBar(g_wnd);
}

void Help()
{
    MsgBox(TR("So geht’s:\n\n"
              "1. Pegelwandler (M-Bus-Master) oder Optokopf anschließen und oben den COM-Anschluss wählen. "
              "Zum Ausprobieren ohne Gerät gibt es den Anschluss „SIM – Simulator“.\n"
              "2. Baudrate wählen (meist 2400) und die Adresse eintragen: 0–250 Primäradresse, 254 wenn genau ein Zähler "
              "angeschlossen ist, oder die 8-stellige Kennnummer als Sekundäradresse.\n"
              "3. „Lesen“ (F5) holt alle Datensätze. Unbekannte Adressen und Baudraten findet „Bus durchsuchen“.\n"
              "4. Die „Zählerliste“ sammelt die Zähler eines Gebäudes (aus der Bus-Suche übernehmen oder eintragen). "
              "„Alle auslesen“ liest sie nacheinander, „Als CSV speichern“ legt die Ablesung für Excel ab. "
              "„Zyklisch auslesen“ wiederholt das in festen Abständen am selben Anschluss und schreibt alles in eine Verlaufsdatei.\n"
              "5. Unter „Adresse und Kennung“ lassen sich Primäradresse, Kennnummer, Medium und Baudrate ändern; "
              "„Datensatz schreiben“ setzt z. B. Zählerstände von Impulsadaptern. Vor dem Schreiben fragt MBusConfBox unter der Adresse nach; "
              "antworten mehrere Zähler, schreibt es nicht. Ist das nicht sicher zu erkennen, fragt es Sie.\n"
              "6. Taucht der USB-Pegelwandler nicht als COM-Anschluss auf, fehlt meist der Treiber: Die Seite „Adapter und Treiber“ "
              "installiert ihn über Windows Update. Dort lässt sich auch das Energiesparen des Adapters abschalten, damit die Busspannung "
              "eingeschaltet bleibt.\n"
              "7. Findet die Zentrale einen Zähler nicht oder ist die Leitung gestört, hilft die Seite „Fehlersuche“: ein Assistent, "
              "der Schritt für Schritt die Ursache sucht, ein Leitungstest, ein Verbindungstest mit Antwortzeiten und die Baudraten am Bus.\n"
              "8. Pegelwandler mit Netzwerkanschluss trägt man unter „Netzwerk-Gateways“ ein; danach stehen sie oben unter „Anschluss“. "
              "Bei transparenten Gateways stellt man Baudrate und Parität (8E1) im Gateway ein, mit RFC 2217 stellt MBusConfBox sie selbst ein.\n"
              "9. „Impulsadapter (Relay)“ liest und stellt PadPuls M1, M2 und M4 ein: Impulswert, Zählerstand, Tarif, Pulsabtastung, "
              "Uhrzeit und Stichtag.\n"
              "10. „Funkzähler (wM-Bus)“ empfängt Funkzähler über einen USB-Stick (iM871A, AMB8465 oder CUL). Verschlüsselte Zähler brauchen "
              "ihren AES-Schlüssel; MBusConfBox speichert ihn im Klartext in MBusConfBox-wmbus.csv neben dem Programm.\n\n"
              "Alle gesendeten und empfangenen Telegramme stehen unten im Protokoll.",
              "How it works:\n\n"
              "1. Connect a level converter (M-Bus master) or an optical head and choose the COM port above. "
              "To try it without a device, use the port “SIM – simulator”.\n"
              "2. Choose the baud rate (usually 2400) and enter the address: 0–250 primary address, 254 if exactly one meter "
              "is connected, or the 8-digit ID as secondary address.\n"
              "3. “Read” (F5) fetches all records. “Scan bus” finds unknown addresses and baud rates.\n"
              "4. The “Meter list” collects the meters of a building (taken over from the bus scan or entered by hand). "
              "“Read all” reads them one after the other, “Save as CSV” stores the readings for Excel. "
              "“Read cyclically” repeats this at fixed intervals via the same port and writes everything to a history file.\n"
              "5. “Address and ID” changes the primary address, ID, medium and baud rate; "
              "“Write record” sets e.g. counter values of pulse adapters. Before writing, MBusConfBox asks at that address; "
              "if several meters answer, it does not write. If this cannot be told for certain, it asks you.\n"
              "6. If the USB level converter does not show up as a COM port, its driver is usually missing: the page “Adapters and drivers” "
              "installs it via Windows Update. There you can also turn off the adapter’s power saving so that the bus voltage "
              "stays on.\n"
              "7. If the central unit does not find a meter or the line is disturbed, the page “Troubleshooting” helps: an assistant that "
              "looks for the cause step by step, a line test, a connection test with reply times and the baud rates on the bus.\n"
              "8. Level converters with a network port are entered under “Network gateways”; they then appear above under “Port”. "
              "With transparent gateways you set baud rate and parity (8E1) in the gateway, with RFC 2217 MBusConfBox sets them itself.\n"
              "9. “Pulse adapters (Relay)” reads and configures PadPuls M1, M2 and M4: pulse value, counter, tariff, pulse sampling, "
              "time and due date.\n"
              "10. “Radio meters (wM-Bus)” receives radio meters via a USB stick (iM871A, AMB8465 or CUL). Encrypted meters need "
              "their AES key; MBusConfBox stores it in plain text in MBusConfBox-wmbus.csv next to the program.\n\n"
              "All sent and received telegrams are listed in the log at the bottom."),
           MB_OK | MB_ICONINFORMATION);
}

void About()
{
    MsgBox(Fmt(TR("%s %s (Build %d)\n\nM-Bus-Zähler nach EN 13757 auslesen und einstellen: Datensätze im Klartext, Bus-Suche über "
                  "Primär- und Sekundäradressen und Baudrate, Zählerliste mit Stichtagsablesung als CSV, zyklisches Auslesen mit Verlaufsdatei, "
                  "Adresse, Kennnummer, Medium und Baudrate ändern, eigene Telegramme, Fehlersuche (Assistent, Leitungstest, "
                  "Verbindungsqualität, Baudraten am Bus, Diagnosebericht), Netzwerk-Gateways (TCP und RFC 2217), Relay-Impulsadapter "
                  "PadPuls M1/M2/M4 und Funkzähler (wM-Bus mit AES-Entschlüsselung).\n\n"
                  "Eigene Entwicklung (Clean-Room); Abläufe und Zeitverhalten nach einer Analyse von MBConf.\n\n"
                  "Portabel: Einstellungen (MBusConfBox.ini), Zählerliste (MBusConfBox-meters.csv), Verlauf (MBusConfBox-history.csv) "
                  "und die AES-Schlüssel der Funkzähler (MBusConfBox-wmbus.csv, Klartext) liegen neben dem Programm. "
                  "Keine Aktualisierungsprüfung; ins "
                  "Internet geht nur die Treibersuche über Windows Update, und nur auf Knopfdruck.\n\n\u00A9 2026 justbox, MIT-Lizenz",
                  "%s %s (build %d)\n\nRead and configure M-Bus meters according to EN 13757: records in plain text, bus scan via "
                  "primary and secondary addresses and baud rate, meter list with due-date reading as CSV, cyclic reading with a history "
                  "file, change address, ID, medium and baud rate, own telegrams, troubleshooting (assistant, line test, "
                  "connection quality, baud rates on the bus, diagnosis report), network gateways (TCP and RFC 2217), Relay pulse adapters "
                  "PadPuls M1/M2/M4 and radio meters (wM-Bus with AES decryption).\n\n"
                  "Own development (clean room); procedures and timing based on an analysis of MBConf.\n\n"
                  "Portable: settings (MBusConfBox.ini), meter list (MBusConfBox-meters.csv), history (MBusConfBox-history.csv) "
                  "and the AES keys of radio meters (MBusConfBox-wmbus.csv, plain text) are stored next to the program. "
                  "No update check; only the "
                  "driver search via Windows Update goes online, and only when you click it.\n\n\u00A9 2026 justbox, MIT license"),
               APP_NAME, APP_VERSION, APP_BUILD),
           MB_OK | MB_ICONINFORMATION);
}

// ----------------------------------------------------------------------- Fehlersuche

void UpdateDiagSim()
{
    if (!u.dgSim) return;
    int pi = ComboSel(u.port);
    const bool sim = pi >= 0 && pi < (int)g_ports.size() && port::IsSimulator(g_ports[pi].name);
    const int show = sim && g_page == PgDiag ? SW_SHOWNA : SW_HIDE;
    ShowWindow(u.dgSimLbl, show);
    ShowWindow(u.dgSim, show);
    if (!sim && port::SimulatorFault() != port::SimFault::None) {
        port::SetSimulatorFault(port::SimFault::None);
        SendMessageW(u.dgSim, CB_SETCURSEL, 0, 0);
    }
}

int SelectedFinding()
{
    int i = ListView_GetNextItem(u.dgList, -1, LVNI_SELECTED);
    return i >= 0 && i < (int)g_findings.size() ? i : -1;
}

// Zeilenenden fuer Edit-Felder und Textdateien
std::wstring Crlf(const std::wstring& s)
{
    std::wstring o;
    o.reserve(s.size() + 64);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\n' && (i == 0 || s[i - 1] != L'\r')) o += L'\r';
        o += s[i];
    }
    return o;
}

std::wstring FindingText(const diag::Finding& f, const wchar_t* nl)
{
    std::wstring d = f.detail;
    for (size_t p = 0; (p = d.find(L'\n', p)) != std::wstring::npos; p += wcslen(nl)) d.replace(p, 1, nl);
    return d;
}

void ShowFinding()
{
    const int i = SelectedFinding();
    if (i < 0) {
        SetWindowTextW(u.dgDetail, TR("Eine Zeile wählen, um die Erklärung zu sehen.", "Select a row to see the explanation."));
        SetWindowTextW(u.dgFix, TR("Abhilfe", "Remedy"));
        EnableWindow(u.dgFix, FALSE);
        return;
    }
    const diag::Finding& f = g_findings[i];
    std::wstring s = f.result.empty() ? f.check : f.check + L": " + f.result;
    if (!f.detail.empty()) s += L"\r\n\r\n" + FindingText(f, L"\r\n");
    SetWindowTextW(u.dgDetail, s.c_str());
    const std::wstring fx = diag::FixText(f, g_de);
    SetWindowTextW(u.dgFix, fx.empty() ? TR("Abhilfe", "Remedy") : fx.c_str());
    EnableWindow(u.dgFix, !fx.empty() && !g_thread);
}

void AddFindingRow(int i)
{
    const diag::Finding& f = g_findings[i];
    SetCell(u.dgList, i, 0, diag::LevelText(f.level, g_de));
    SetCell(u.dgList, i, 1, f.check);
    SetCell(u.dgList, i, 2, f.result);
}

void FillFindings()
{
    if (!u.dgList) return;
    const int sel = SelectedFinding();
    SendMessageW(u.dgList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.dgList);
    for (int i = 0; i < (int)g_findings.size(); ++i) AddFindingRow(i);
    if (sel >= 0) ListView_SetItemState(u.dgList, sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(u.dgList, WM_SETREDRAW, TRUE, 0);
    ShowFinding();
}

void SelectFinding(int i)
{
    if (i < 0 || i >= (int)g_findings.size()) return;
    ListView_SetItemState(u.dgList, -1, 0, LVIS_SELECTED);
    ListView_SetItemState(u.dgList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(u.dgList, i, FALSE);
    ShowFinding();
}

mbus::LogKind FindingLogKind(const diag::Finding& f)
{
    return f.level == diag::Level::Error || f.level == diag::Level::Warn ? mbus::LogKind::Warn : mbus::LogKind::Info;
}

std::wstring FindingLogText(const diag::Finding& f)
{
    std::wstring s = Fmt(L"[%s] %s", diag::LevelText(f.level, g_de), f.check.c_str());
    if (!f.result.empty()) s += L": " + f.result;
    return s;
}

void AddFinding(const diag::Finding& f, bool log = true)
{
    g_findings.push_back(f);
    const int i = (int)g_findings.size() - 1;
    AddFindingRow(i);
    SelectFinding(i);
    if (log) LogUi(FindingLogKind(f), FindingLogText(f));
}

// aus dem Pruef-Thread: ins Protokoll mit der Zeit der Pruefung, dann in die Liste
void PostFinding(const diag::Finding& f)
{
    PostLog(FindingLogKind(f), FindingLogText(f));
    auto* p = new diag::Finding(f);
    p->port = g_job->port;                      // aendert sich nicht, solange der Auftrag laeuft
    PostMessageW(g_wnd, WM_APP_FINDING, 0, (LPARAM)p);
}

// Ende einer Pruefung: die wichtigste Zeile mit Abhilfe zeigen, sonst die letzte
void DiagFinished(Result r)
{
    if (r == Result::Cancelled) {
        diag::Finding f;
        f.check = TR("Prüfung", "Check");
        f.result = TR("abgebrochen", "cancelled");
        AddFinding(f);
    }
    int best = -1, errors = 0, warns = 0;
    for (size_t i = g_runStart; i < g_findings.size(); ++i) {
        const diag::Finding& f = g_findings[i];
        errors += f.level == diag::Level::Error;
        warns += f.level == diag::Level::Warn;
        if (f.fix != diag::Fix::None && (best < 0 || (int)f.level > (int)g_findings[best].level)) best = (int)i;
    }
    if (best < 0) best = (int)g_findings.size() - 1;
    SelectFinding(best);
    if (r == Result::Ok || r == Result::Cancelled) {
        std::wstring s = errors || warns ? Fmt(TR("Fehlersuche: %d Fehler, %d Hinweise – Erklärung unten auf der Seite",
                                                  "Troubleshooting: %d errors, %d warnings – explanation at the bottom of the page"),
                                               errors, warns)
                                         : std::wstring(TR("Fehlersuche: nichts Auffälliges gefunden", "Troubleshooting: nothing conspicuous found"));
        SetStatus(0, s);
    }
}

// Startzeile in der Liste und Pruefung starten
void StartDiag(const std::wstring& title, const std::wstring& what, std::function<Result(mbus::Master&)> work, JobOpt o = {})
{
    o.diag = true;
    o.progress = ProgDiag;
    o.onDone = [](Result r) { DiagFinished(r); };
    if (!BusyWith().empty()) {                  // waehrend einer Rueckfrage kam ein anderer Auftrag dazwischen: StartJob meldet es
        StartJob(title, std::move(work), std::move(o));
        return;
    }
    ShowPage(PgDiag);
    g_runStart = g_findings.size();
    diag::Finding f;                            // Startzeile vor dem Auftrag, damit das Protokoll in der richtigen Reihenfolge steht
    f.check = title;
    f.result = what + L" – " + NowText();
    AddFinding(f);
    if (StartJob(title, std::move(work), std::move(o))) return;
    g_findings.pop_back();                      // nicht gestartet, z. B. weil kein Anschluss gewaehlt ist
    ListView_DeleteItem(u.dgList, (int)g_findings.size());
    ShowFinding();
}

std::wstring PortText()
{
    int pi = ComboSel(u.port);
    if (pi < 0 || pi >= (int)g_ports.size()) return L"?";
    return port::IsSimulator(g_ports[pi].name) ? std::wstring(TR("Simulator", "simulator")) : g_ports[pi].name;
}

int TopBaud()
{
    int bi = ComboSel(u.baud);
    return kBauds[bi < 0 ? 3 : bi];
}

void DiagAssistant()
{
    mbus::Target t;
    if (!CollectTarget(t, true)) return;
    const int baud = TopBaud();
    StartDiag(TR("Zähler wird nicht gefunden", "Meter is not found"), Fmt(TR("Adresse %s, %d Baud", "address %s, %d baud"), t.Text().c_str(), baud),
              [t, baud](mbus::Master& m) { return diag::Assistant(m, t, baud, PostFinding, PostProgress); });
}

void DiagLine()
{
    const int sec = kLineSec[std::max(0, ComboSel(u.dgDur))];
    std::wstring dur = GetText(u.dgDur);
    StartDiag(TR("Leitung prüfen", "Check line"), TR("lauschen für ", "listening for ") + dur, [sec](mbus::Master& m) {
        diag::LineStats st;
        Result r = diag::LineTest(m, (DWORD)sec * 1000, st, PostProgress);
        if (r == Result::Ok || r == Result::Cancelled) PostFinding(diag::LineFinding(st, m.De()));
        return r;
    });
}

void DiagBauds()
{
    const int ask = TopBaud();
    StartDiag(TR("Baudraten am Bus", "Baud rates on the bus"), TR("300 bis 38400 Baud", "300 to 38400 baud"), [ask](mbus::Master& m) {
        std::vector<diag::BaudSeen> seen;
        Result r = diag::BaudPresence(m, seen, PostProgress);
        if (r == Result::Ok) PostFinding(diag::PresenceFinding(seen, ask, m.De()));
        return r;
    });
}

void DiagQuality()
{
    mbus::Target t;
    if (!CollectTarget(t, true)) return;
    const int n = kQualCount[std::max(0, ComboSel(u.dgCount))];
    const bool compare = Checked(u.dgCompare);
    const int baud = TopBaud();
    if (compare &&
        MsgBox(Fmt(TR("Für den Vergleich stellt MBusConfBox den Zähler an Adresse %s nacheinander auf 300, 2400 und 9600 Baud um, fragt jeweils %d-mal "
                      "und stellt ihn danach wieder auf %d Baud.\n\nWährend des Tests darf keine Zentrale am Bus fragen. Kann ein Zähler eine "
                      "Baudrate nicht, wird sie übersprungen.\n\nStarten?",
                      "For the comparison MBusConfBox switches the meter at address %s to 300, 2400 and 9600 baud in turn, asks %d times at each "
                      "and then switches it back to %d baud.\n\nNo central unit may ask on the bus during the test. Baud rates a meter "
                      "cannot do are skipped.\n\nStart?"),
                   t.Text().c_str(), n, baud),
               MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    JobOpt o;
    o.write = compare;
    StartDiag(TR("Verbindung testen", "Test connection"),
              Fmt(TR("Adresse %s, %d Baud, %d Abfragen%s", "address %s, %d baud, %d requests%s"), t.Text().c_str(), baud, n,
                  compare ? TR(", mit Baudraten-Vergleich", ", with baud rate comparison") : L""),
              [t, n, compare](mbus::Master& m) {
                  if (compare) return diag::QualityCompare(m, t, n, PostFinding, PostProgress);
                  diag::Quality q;
                  Result r = diag::QualityTest(m, t, n, q, PostProgress);
                  if (r == Result::Ok || (r == Result::Cancelled && q.tries)) PostFinding(diag::QualityFinding(t, q, m.De()));
                  return r;
              }, std::move(o));
}

void SetTopBaud(int baud)
{
    SendMessageW(u.baud, CB_SETCURSEL, BaudIndex(baud), 0);
    UpdatePortStatus();
}

// Ergebnis einer Abhilfe als eigene Zeile: Erfolg oder der Grund, warum es nicht ging
void PostOutcome(const mbus::Master& m, Result r, const std::wstring& check, const std::wstring& ok)
{
    if (r == Result::Cancelled) return;                     // meldet DiagFinished
    diag::Finding f;
    f.level = r == Result::Ok ? diag::Level::Ok : diag::Level::Error;
    f.check = check;
    f.result = r == Result::Ok ? ok : std::wstring(mbus::ResultText(r, m.De()));
    if (r != Result::Ok) f.detail = m.Why();
    PostFinding(f);
}

// Eigene Schnittstelle fuer eine Abhilfe auf die Baudrate der Messung stellen
Result AtBaud(mbus::Master& m, int baud)
{
    if (m.SetBaud(baud)) return Result::Ok;
    if (!m.PortAlive()) return Result::PortError;
    return m.Refuse(Fmt(TR("Der Anschluss lässt sich nicht auf %d Baud stellen (Grund im Protokoll).", "The port cannot be set to %d baud (reason in the log)."), baud));
}

// Zaehler auf eine andere Baudrate umstellen. accept: bestaetigte Zweifel (mbus::Doubt)
void FixMeterBaud(const diag::Finding& f, int accept = mbus::DOUBT_NONE)
{
    JobOpt o;
    o.write = true;
    o.onOk = [b = f.baud] { SetTopBaud(b); };
    o.again = [f, accept](int doubt) { FixMeterBaud(f, accept | doubt); };
    StartDiag(TR("Baudrate umstellen", "Change baud rate"), Fmt(TR("Adresse %s: %d → %d Baud", "address %s: %d → %d baud"), f.target.Text().c_str(), f.from, f.baud),
              [f, accept](mbus::Master& m) {
                  Result r = AtBaud(m, f.from);
                  if (r == Result::Ok) r = m.ChangeBaud(f.target, f.baud, accept);
                  PostOutcome(m, r, TR("Baudrate umstellen", "Change baud rate"),
                              Fmt(TR("Der Zähler an Adresse %s antwortet jetzt mit %d Baud", "the meter at address %s now answers at %d baud"), f.target.Text().c_str(), f.baud));
                  return r;
              }, std::move(o));
}

// Dem gefundenen Zaehler eine Primaeradresse geben
void FixPrimaryAddr(const diag::Finding& f, int accept = mbus::DOUBT_NONE)
{
    JobOpt o;
    o.write = true;
    o.onOk = [v = f.value] { SetWindowTextW(u.addr, std::to_wstring(v).c_str()); };
    o.again = [f, accept](int doubt) { FixPrimaryAddr(f, accept | doubt); };
    StartDiag(TR("Primäradresse vergeben", "Assign primary address"), Fmt(TR("Adresse %d → %d", "address %d → %d"), f.from, f.value), [f, accept](mbus::Master& m) {
        // nur, wenn dort noch genau der gefundene Zaehler antwortet (f.target enthaelt seine Kennung)
        mbus::Target x;
        Result r = AtBaud(m, f.baud);
        if (r == Result::Ok) r = m.AddressForWrite(f.target, &x, -1, accept);
        if (r == Result::Ok) r = m.SndUd(m.Addr(x), mbus::CI_DATA_SEND, mbus::CmdSetPrimary((uint8_t)f.value));
        if (r == Result::Ok) {
            // Bestaetigt ist nur der Empfang: Antwortet er auch unter der neuen Adresse?
            mbus::Frame rx;
            r = m.SndNke((uint8_t)f.value);
            if (r == Result::NoReply) r = m.ReqUd2((uint8_t)f.value, rx);
            if (r != Result::Ok) {
                diag::Finding g;
                g.level = diag::Level::Error;
                g.check = TR("Primäradresse vergeben", "Assign primary address");
                g.result = Fmt(TR("vom Zähler bestätigt, Nachfrage unter Adresse %d: %s", "acknowledged by the meter, query at address %d: %s"), f.value,
                               mbus::ResultText(r, m.De()));
                g.detail = TR("Ob der Zähler die neue Adresse übernommen hat, ist damit offen.\n\nNächster Schritt: „Bus durchsuchen“ nach Primäradressen zeigt, "
                              "unter welcher Adresse er jetzt antwortet.",
                              "Whether the meter has adopted the new address is therefore open.\n\nNext step: “Scan bus” for primary addresses shows at which "
                              "address it answers now.");
                g.fix = diag::Fix::ScanPrimary;
                g.baud = f.baud;
                PostFinding(g);
                return r;
            }
        }
        PostOutcome(m, r, TR("Primäradresse vergeben", "Assign primary address"),
                    Fmt(TR("Der Zähler antwortet jetzt unter Adresse %d", "the meter now answers at address %d"), f.value));
        return r;
    }, std::move(o));
}

// Abhilfe-Knopf: tut, was die gewaehlte Zeile vorschlaegt
void DiagFix()
{
    const int i = SelectedFinding();
    if (i < 0 || g_thread) return;
    const diag::Finding f = g_findings[i];
    if (const std::wstring now = TopPortName(); f.fix != diag::Fix::UseAddress && f.fix != diag::Fix::UseBaud && !f.port.empty() && _wcsicmp(f.port.c_str(), now.c_str()) != 0) {
        // Am anderen Anschluss haengt ein anderer Bus: Dort hat womoeglich ein fremder Zaehler dieselbe Adresse
        MsgBox(Fmt(TR("Dieses Ergebnis stammt von %s, oben ist jetzt %s gewählt.\n\nBitte oben wieder %s wählen oder die Prüfung am jetzigen Anschluss wiederholen.",
                      "This result is from %s, but %s is selected above now.\n\nPlease select %s above again or repeat the check at the current port."),
                   f.port.c_str(), now.empty() ? TR("kein Anschluss", "no port") : now.c_str(), f.port.c_str()),
               MB_OK | MB_ICONWARNING);
        return;
    }
    switch (f.fix) {
    case diag::Fix::UseAddress:
        SetWindowTextW(u.addr, f.text.c_str());
        SetStatus(0, (CopyText(f.text) ? TR("Adresse oben eingetragen und kopiert: ", "Address entered above and copied: ")
                                       : TR("Adresse oben eingetragen, aber nicht kopiert: ", "Address entered above but not copied: ")) + f.text);
        return;
    case diag::Fix::UseBaud:
        SetTopBaud(f.baud);
        SetStatus(0, Fmt(TR("Oben stehen jetzt %d Baud", "The baud rate above is now %d"), f.baud));
        return;
    case diag::Fix::ScanPrimary:
    case diag::Fix::ScanSecondary: {
        const bool sec = f.fix == diag::Fix::ScanSecondary;
        SetTopBaud(f.baud);
        SetCheck(u.scPrim, !sec);
        SetCheck(u.scSec, sec);
        SetCheck(u.scBaud, false);
        if (sec) {
            SetWindowTextW(u.scMask, L"FFFFFFFF");
            SetWindowTextW(u.scMan, L"");
        } else {
            SetWindowTextW(u.scFrom, L"0");
            SetWindowTextW(u.scTo, L"250");
        }
        ShowPage(PgScan);
        StartScan();
        return;
    }
    case diag::Fix::MeterBaud: {
        if (MsgBox(Fmt(TR("Den Zähler an Adresse %s von %d auf %d Baud umstellen?\n\nDanach muss auch die Zentrale mit %d Baud fragen. MBusConfBox stellt oben "
                          "ebenfalls %d Baud ein.",
                          "Switch the meter at address %s from %d to %d baud?\n\nAfterwards the central unit has to ask at %d baud too. MBusConfBox sets %d baud "
                          "above as well."),
                       f.target.Text().c_str(), f.from, f.baud, f.baud, f.baud),
                   MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        FixMeterBaud(f);
        return;
    }
    case diag::Fix::PrimaryAddr: {
        if (MsgBox(Fmt(TR("Dem Zähler mit Primäradresse %d die Adresse %d geben?\n\nDas ist nur richtig, wenn der Zähler mit Adresse %d der gesuchte "
                          "ist und kein anderes Gerät am Bus schon Adresse %d hat.",
                          "Give the meter with primary address %d the address %d?\n\nThis is only right if the meter with address %d is the one "
                          "you are looking for and no other device on the bus already has address %d."),
                       f.from, f.value, f.from, f.value),
                   MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        FixPrimaryAddr(f);
        return;
    }
    case diag::Fix::CompareAnyway: {
        if (MsgBox(f.detail + TR("\n\nTrotzdem vergleichen?", "\n\nCompare anyway?"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        JobOpt o;
        o.write = true;
        StartDiag(TR("Verbindung testen", "Test connection"),
                  Fmt(TR("Adresse %s, %d Baud, %d Abfragen, mit Baudraten-Vergleich", "address %s, %d baud, %d requests, with baud rate comparison"), f.target.Text().c_str(),
                      f.baud, f.value),
                  [f](mbus::Master& m) {
                      const Result r = AtBaud(m, f.baud);
                      return r == Result::Ok ? diag::QualityCompare(m, f.target, f.value, PostFinding, PostProgress, f.accept) : r;
                  }, std::move(o));
        return;
    }
    default:
        return;
    }
}

const drivers::Adapter* AdapterOfPort(const std::wstring& portName)
{
    for (const auto& a : g_adapters)
        if (!a.port.empty() && _wcsicmp(a.port.c_str(), portName.c_str()) == 0) return &a;
    return nullptr;
}

void SaveDiagReport()
{
    if (g_findings.empty()) {
        MsgBox(TR("Es gibt noch keine Ergebnisse. Erst eine Prüfung starten.", "There are no results yet. Start a check first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring path = Fmt(TR("MBusConfBox-Diagnose_%04d-%02d-%02d_%02d%02d.txt", "MBusConfBox-diagnosis_%04d-%02d-%02d_%02d%02d.txt"), st.wYear, st.wMonth,
                            st.wDay, st.wHour, st.wMinute);
    if (!AskSavePath(path, TR("Textdatei (*.txt)\0*.txt\0Alle Dateien\0*.*\0", "Text file (*.txt)\0*.txt\0All files\0*.*\0"), L"txt")) return;
    const wchar_t* nl = L"\r\n";
    std::wstring r = Fmt(TR("%s %s (Build %d) – Diagnosebericht\r\n", "%s %s (build %d) – diagnosis report\r\n"), APP_NAME, APP_VERSION, APP_BUILD);
    r += TR("Erstellt: ", "Created: ") + NowText() + nl + nl;
    const int pi = ComboSel(u.port);
    const std::wstring portName = pi >= 0 && pi < (int)g_ports.size() ? g_ports[pi].name : L"";
    r += TR("Anschluss: ", "Port: ") + PortText();
    if (const drivers::Adapter* a = AdapterOfPort(portName))
        r += L" – " + a->name + L", " + AdapterChip(*a) + L", " + TR("Treiber ", "driver ") + AdapterDriver(*a) + L", " +
             TR("Energiesparen ", "power saving ") + AdapterPower(*a);
    r += nl;
    r += Fmt(TR("Einstellungen: %d Baud, Adresse %s, Wiederholungen %d, Zusatzwartezeit %d ms%s%s",
                "Settings: %d baud, address %s, retries %d, extra wait %d ms%s%s"),
             TopBaud(), Trim(GetText(u.addr)).c_str(), std::max(0, ComboSel(u.retries)), kExtra[std::max(0, ComboSel(u.extra))],
             Checked(u.opto) ? TR(", Optokopf", ", optical head") : L"", Checked(u.mdk) ? TR(", MDK-Kopf", ", MDK head") : L"");
    r += nl;
    if (port::IsSimulator(portName) && port::SimulatorFault() != port::SimFault::None)
        r += TR("Simulator-Fehlerbild: ", "Simulator fault: ") + GetText(u.dgSim) + nl;
    r += nl;
    r += TR("Ergebnisse\r\n==========\r\n", "Results\r\n=======\r\n");
    for (const diag::Finding& f : g_findings) {
        r += nl;
        r += Fmt(L"[%s] ", diag::LevelText(f.level, g_de)) + f.check;
        if (!f.result.empty()) r += L": " + f.result;
        r += nl;
        if (!f.detail.empty()) {
            std::wstring d = L"    " + FindingText(f, L"\r\n    ");
            for (size_t q; (q = d.find(L"\r\n    \r\n")) != std::wstring::npos;) d.replace(q, 8, L"\r\n\r\n");
            r += d + nl;
        }
        const std::wstring fx = diag::FixText(f, g_de);
        if (!fx.empty()) r += TR("    Abhilfe: ", "    Remedy: ") + fx + nl;
    }
    r += nl;
    r += Crlf(diag::MeasureHints(g_de));
    r += nl;
    // Protokoll: die letzten 600 Zeilen
    std::wstring log = GetText(u.log);
    size_t from = log.size();
    for (int n = 0; n < 600 && from > 0;) {
        from = log.rfind(L'\n', from - 1);
        if (from == std::wstring::npos) {
            from = 0;
            break;
        }
        ++n;
    }
    if (from > 0) ++from;
    r += nl;
    r += TR("Protokoll\r\n=========\r\n", "Log\r\n===\r\n");
    r += log.substr(from);
    if (!SaveUtf8(path, r)) MsgBox(TR("Die Datei ließ sich nicht schreiben.", "The file could not be written."), MB_OK | MB_ICONERROR);
    else SetStatus(0, TR("Bericht gespeichert: ", "Report saved: ") + path);
}

void ClearFindings()
{
    g_findings.clear();
    g_runStart = 0;
    ListView_DeleteAllItems(u.dgList);
    ShowFinding();
}

// ----------------------------------------------------------------------- Anordnung

// ----------------------------------------------------------------------- Netzwerk-Gateways

void LoadGateways()
{
    g_gws.clear();
    const std::wstring ini = IniPath();
    const int n = std::clamp((int)GetPrivateProfileIntW(L"Gateways", L"Count", 0, ini.c_str()), 0, 200);
    for (int i = 1; i <= n; ++i) {
        wchar_t b[1024];
        GetPrivateProfileStringW(L"Gateways", (L"Address" + std::to_wstring(i)).c_str(), L"", b, _countof(b), ini.c_str());
        Gateway g;
        if (!port::ParseNetworkName(b, g.a)) continue;
        GetPrivateProfileStringW(L"Gateways", (L"Name" + std::to_wstring(i)).c_str(), L"", b, _countof(b), ini.c_str());
        g.name = Trim(b);
        g_gws.push_back(std::move(g));
    }
}

void SaveGateways()
{
    const std::wstring ini = IniPath();
    WritePrivateProfileStringW(L"Gateways", nullptr, nullptr, ini.c_str());          // Abschnitt neu schreiben
    WritePrivateProfileStringW(L"Gateways", L"Count", std::to_wstring(g_gws.size()).c_str(), ini.c_str());
    for (size_t i = 0; i < g_gws.size(); ++i) {
        const std::wstring n = std::to_wstring(i + 1);
        WritePrivateProfileStringW(L"Gateways", (L"Name" + n).c_str(), g_gws[i].name.c_str(), ini.c_str());
        WritePrivateProfileStringW(L"Gateways", (L"Address" + n).c_str(), port::NetworkName(g_gws[i].a).c_str(), ini.c_str());
    }
}

// Liste neu fuellen (ohne Auswahl: die Felder darunter behalten, was gerade eingetippt ist)
void FillGateways()
{
    if (!u.gwList) return;
    SendMessageW(u.gwList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.gwList);
    for (int i = 0; i < (int)g_gws.size(); ++i) {
        const Gateway& g = g_gws[i];
        SetCell(u.gwList, i, 0, g.name.empty() ? g.a.host : g.name);
        SetCell(u.gwList, i, 1, g.a.host);
        SetCell(u.gwList, i, 2, std::to_wstring(g.a.port));
        SetCell(u.gwList, i, 3, g.a.rfc2217 ? std::wstring(L"RFC 2217") : std::wstring(TR("transparent", "transparent")));
        SetCell(u.gwList, i, 4, FirstLine(g.result));
    }
    SendMessageW(u.gwList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(u.gwList, nullptr, TRUE);
}

int SelectedGateway()
{
    const int i = ListView_GetNextItem(u.gwList, -1, LVNI_SELECTED);
    return i >= 0 && i < (int)g_gws.size() ? i : -1;
}

void SelectGatewayRow(int i)
{
    ListView_SetItemState(u.gwList, -1, 0, LVIS_SELECTED);
    if (i < 0) return;
    ListView_SetItemState(u.gwList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(u.gwList, i, FALSE);
}

void ShowGatewayFields()
{
    const int i = SelectedGateway();
    if (i < 0) return;
    const Gateway& g = g_gws[i];
    SetWindowTextW(u.gwName, g.name.c_str());
    SetWindowTextW(u.gwHost, g.a.host.c_str());
    SetWindowTextW(u.gwPort, std::to_wstring(g.a.port).c_str());
    SendMessageW(u.gwMode, CB_SETCURSEL, g.a.rfc2217 ? 1 : 0, 0);
    SetWindowTextW(u.gwResult, Crlf(g.result).c_str());
}

bool CollectGatewayFields(Gateway& g)
{
    g = Gateway{};
    g.name = Trim(GetText(u.gwName));
    std::wstring host = Trim(GetText(u.gwHost));
    if (host.size() > 2 && host.front() == L'[' && host.back() == L']') host = host.substr(1, host.size() - 2);
    unsigned long long p = 0;
    if (!ParseUInt(GetText(u.gwPort), p, 65535) || p == 0) {
        MsgBox(TR("TCP-Port des Gateways: 1 bis 65535. Er steht in den Einstellungen des Gateways (oft 10001, 4001 oder 23).",
                  "TCP port of the gateway: 1 to 65535. It is listed in the gateway's settings (often 10001, 4001 or 23)."),
               MB_OK | MB_ICONWARNING);
        SetFocus(u.gwPort);
        return false;
    }
    port::NetAddress a;
    a.host = host;
    a.port = (int)p;
    a.rfc2217 = ComboSel(u.gwMode) == 1;
    if (host.empty() || !port::ParseNetworkName(port::NetworkName(a), g.a)) {
        MsgBox(TR("Adresse: IP-Adresse oder Rechnername des Gateways, z. B. 192.168.1.50.", "Address: IP address or host name of the gateway, e.g. 192.168.1.50."),
               MB_OK | MB_ICONWARNING);
        SetFocus(u.gwHost);
        return false;
    }
    return true;
}

int FindGateway(const std::wstring& name, int skip = -1)
{
    for (int i = 0; i < (int)g_gws.size(); ++i)
        if (i != skip && _wcsicmp(port::NetworkName(g_gws[i].a).c_str(), name.c_str()) == 0) return i;
    return -1;
}

// Gateway geaendert oder entfernt (oder wird getestet): eine noch offene Verbindung trennen
void DropGatewayPort(const std::wstring& name)
{
    if (g_thread || !g_dev || _wcsicmp(g_devName.c_str(), name.c_str()) != 0) return;
    g_dev->Close();
    g_dev.reset();
    g_devName.clear();
}

void GatewaysChanged()
{
    SaveGateways();
    FillPorts();
    if (int pi = ComboSel(u.port); pi >= 0 && pi < (int)g_ports.size()) g_set.port = g_ports[pi].name;
    UpdatePortStatus();
    UpdateDiagSim();
}

void AddGateway()
{
    Gateway g;
    if (!CollectGatewayFields(g)) return;
    if (FindGateway(port::NetworkName(g.a)) >= 0) {
        MsgBox(TR("Dieses Gateway steht schon in der Liste.", "This gateway is already in the list."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    g_gws.push_back(g);
    FillGateways();
    SelectGatewayRow((int)g_gws.size() - 1);
    GatewaysChanged();
    SetStatus(0, TR("Gateway hinzugefügt – oben unter „Anschluss“ wählbar", "Gateway added – selectable above under “Port”"));
    LogUi(mbus::LogKind::Info, TR("Gateway hinzugefügt: ", "Gateway added: ") + GatewayLabel(g));
}

// Ueber das Gateway laeuft der Dauerbetrieb: nicht aendern oder entfernen
bool GatewayInUse(const std::wstring& name)
{
    if (!g_cyc.on || _wcsicmp(g_cyc.port.c_str(), name.c_str()) != 0) return false;
    MsgBox(TR("Über dieses Gateway läuft gerade das zyklische Auslesen. Bitte zuerst auf der Seite „Zählerliste“ auf „Zyklisch beenden“ drücken.",
              "Cyclic reading is running via this gateway. Please press “Stop cyclic reading” on the page “Meter list” first."),
           MB_OK | MB_ICONINFORMATION);
    return true;
}

void ChangeGateway()
{
    const int i = SelectedGateway();
    if (i < 0) {
        MsgBox(TR("Bitte zuerst ein Gateway in der Liste markieren.", "Please select a gateway in the list first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    Gateway g;
    if (!CollectGatewayFields(g)) return;
    const std::wstring oldName = port::NetworkName(g_gws[i].a), name = port::NetworkName(g.a);
    if (FindGateway(name, i) >= 0) {
        MsgBox(TR("Ein anderes Gateway der Liste hat schon diese Adresse.", "Another gateway in the list already has this address."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (_wcsicmp(oldName.c_str(), name.c_str()) == 0) g.result = g_gws[i].result;
    else if (GatewayInUse(oldName)) return;
    DropGatewayPort(oldName);
    if (_wcsicmp(g_set.port.c_str(), oldName.c_str()) == 0) g_set.port = name;      // oben gewaehlt: bleibt gewaehlt
    g_gws[i] = g;
    FillGateways();
    SelectGatewayRow(i);
    GatewaysChanged();
    SetStatus(0, TR("Gateway geändert", "Gateway changed"));
}

void RemoveGateway()
{
    const int i = SelectedGateway();
    if (i < 0 || g_thread || GatewayInUse(port::NetworkName(g_gws[i].a))) return;
    if (MsgBox(Fmt(TR("Gateway „%s“ aus der Liste entfernen?", "Remove gateway “%s” from the list?"), GatewayLabel(g_gws[i]).c_str()),
               MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    DropGatewayPort(port::NetworkName(g_gws[i].a));
    g_gws.erase(g_gws.begin() + i);
    FillGateways();
    GatewaysChanged();
    SetStatus(0, TR("Gateway entfernt", "Gateway removed"));
}

void UseGateway()
{
    const int i = SelectedGateway();
    if (i < 0 || g_thread) return;
    const std::wstring name = port::NetworkName(g_gws[i].a);
    for (int k = 0; k < (int)g_ports.size(); ++k)
        if (_wcsicmp(g_ports[k].name.c_str(), name.c_str()) == 0) {
            SendMessageW(u.port, CB_SETCURSEL, k, 0);
            g_set.port = name;
            UpdatePortStatus();
            UpdateDiagSim();
            SetStatus(0, TR("Oben gewählt: ", "Selected above: ") + GatewayLabel(g_gws[i]));
            return;
        }
}

struct GwTest {
    std::wstring name, text;
    int baud = 2400;
    bool de = true;
    port::NetTest result = port::NetTest::Failed;
};

DWORD WINAPI GwTestProc(void* p)
{
    GwTest* t = (GwTest*)p;
    t->result = port::TestNetwork(t->name, t->baud, t->text, t->de);
    if (!PostMessageW(g_wnd, WM_APP_GWTEST, 0, (LPARAM)t)) delete t;
    return 0;
}

// Verbindung zum Gateway in den Feldern pruefen (auch vor dem Hinzufuegen)
void TestGateway()
{
    if (g_gwTesting || g_thread) return;
    Gateway g;
    if (!CollectGatewayFields(g)) return;
    const std::wstring name = port::NetworkName(g.a);
    DropGatewayPort(name);                              // viele Gateways nehmen nur eine Verbindung gleichzeitig an
    auto* t = new GwTest;
    t->name = name;
    t->baud = TopBaud();
    t->de = g_de;
    HANDLE th = CreateThread(nullptr, 0, GwTestProc, t, 0, nullptr);
    if (!th) {
        delete t;
        return;
    }
    CloseHandle(th);
    g_gwTesting = true;
    EnableWindow(u.gwTest, FALSE);
    SetWindowTextW(u.gwResult, (TR("Verbinde mit ", "Connecting to ") + name + L" …").c_str());
    SetStatus(0, TR("Gateway prüfen …", "Testing gateway …"));
    LogUi(mbus::LogKind::Info, TR("Gateway prüfen: ", "Testing gateway: ") + name);
}

void OnGatewayTested(const GwTest& t)
{
    g_gwTesting = false;
    if (!g_thread) EnableWindow(u.gwTest, TRUE);
    SetWindowTextW(u.gwResult, Crlf(t.text).c_str());
    const bool ok = t.result == port::NetTest::Ok, half = t.result == port::NetTest::Unconfirmed;
    LogUi(ok ? mbus::LogKind::Info : half ? mbus::LogKind::Warn : mbus::LogKind::Error, t.name + L": " + t.text);
    SetStatus(0, ok ? TR("Gateway erreichbar", "Gateway reachable")
                    : half ? TR("Gateway erreichbar, Baudrate nicht bestätigt", "Gateway reachable, baud rate not confirmed")
                           : TR("Gateway nicht erreichbar", "Gateway not reachable"));
    const int i = FindGateway(t.name);
    if (i >= 0) {
        g_gws[i].result = t.text;
        const std::wstring c = FirstLine(t.text);
        ListView_SetItemText(u.gwList, i, 4, (LPWSTR)c.c_str());
    }
}

// ----------------------------------------------------------------------- Impulsadapter (Relay PadPuls)

std::wstring NowStamp()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Fmt(L"%02d.%02d.%04d %02d:%02d", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute);
}

std::wstring DefaultDueText()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Fmt(L"31.12.%04d", t.wYear);
}

int RelayUnitIndex(uint8_t vif)
{
    const auto& us = relay::Units();
    for (int i = 0; i < (int)us.size(); ++i)
        if (us[i].vif == vif) return i;
    return -1;
}

int RelayMedIndex(uint8_t med)
{
    for (int i = 0; i < (int)g_rlMed.size(); ++i)
        if (g_rlMed[i] == med) return i;
    return -1;
}

uint8_t RelayVif()
{
    const int i = ComboSel(u.rlUnit);
    const auto& us = relay::Units();
    return i >= 0 && i < (int)us.size() ? us[i].vif : 0x13;
}

void UpdateRelayPreview()
{
    if (!u.rlPulseTxt) return;
    const uint8_t vif = RelayVif();
    unsigned long long num = 0, den = 0, cnt = 0;
    std::wstring pt;
    if (ParseUInt(GetText(u.rlNum), num, 999) && ParseUInt(GetText(u.rlDen), den, 999) && den > 0)
        pt = relay::PulseText((int)num, (int)den, vif, g_de);
    SetWindowTextW(u.rlPulseTxt, pt.c_str());
    std::wstring ct;
    if (ParseUInt(GetText(u.rlCount), cnt, ~0ULL)) ct = TR("Stand: ", "Reading: ") + relay::CounterText(cnt, vif, g_de);
    SetWindowTextW(u.rlCountTxt, ct.c_str());
}

void UpdateRelayButtons(bool busy)
{
    if (!u.rlWrite) return;
    const bool idle = !busy;
    const relay::Model m = g_rlHave ? g_rl.model : relay::Model::Unknown;
    const bool m24 = m == relay::Model::M2 || m == relay::Model::M4, notM1 = m != relay::Model::M1;
    EnableWindow(u.rlRead, idle);
    const bool prot = g_rlHave && g_rl.WriteProtected();                // nimmt keine Einstellungen mehr an
    EnableWindow(u.rlWrite, idle && g_rlHave && !prot);
    for (HWND h : { u.rlFreeze, u.rlShort, u.rlLong }) EnableWindow(h, idle && m24);
    EnableWindow(u.rlErase, idle && m24 && !prot);
    EnableWindow(u.rlProt, idle && g_rlHave && !g_rl.WriteProtected());
    EnableWindow(u.rlTarA, notM1);
    EnableWindow(u.rlTarB, m == relay::Model::M4 || m == relay::Model::Unknown);
    EnableWindow(u.rlSample, notM1);
    EnableWindow(u.rlTime, notM1);
    const bool t = notM1 && Checked(u.rlTime);
    EnableWindow(u.rlNow, t);
    EnableWindow(u.rlPcClock, idle && t);
    EnableWindow(u.rlDue, t);
}

void ShowRelayState()
{
    if (!u.rlDev) return;
    if (!g_rlHave) {
        SetWindowTextW(u.rlDev, g_rlWhy.empty() ? TR("Noch nicht gelesen", "Not read yet") : g_rlWhy.c_str());
        SetWindowTextW(u.rlInfo, !g_rlHint.empty() ? g_rlHint.c_str()
                                 : TR("Oben Anschluss und Adresse des Impulsadapters wählen und „Lesen“ drücken. Schreiben geht erst danach: Hersteller, "
                                      "Version und Eingang übernimmt MBusConfBox aus der Antwort des Geräts.",
                                      "Choose the port and address of the pulse adapter above and press “Read”. Writing is possible only afterwards: "
                                      "MBusConfBox takes the manufacturer, version and input from the device's reply."));
        return;
    }
    const relay::State& s = g_rl;
    std::wstring dev = Fmt(TR("%s · Version %02X · Kennnummer %s", "%s · version %02X · ID %s"), relay::ModelName(s.model).c_str(), s.version,
                           mbus::BcdId(s.id).c_str());
    if (relay::Ports(s.model) > 1) dev += Fmt(TR(" · Eingang %d von %d", " · input %d of %d"), s.port + 1, relay::Ports(s.model));
    SetWindowTextW(u.rlDev, dev.c_str());
    std::wstring t;
    if (s.EepromError()) t += TR("EEPROM-Fehler – das Gerät muss neu eingestellt werden.  ", "EEPROM error – the device must be configured again.  ");
    t += s.WriteProtected() ? TR("Schreibschutz gesetzt – das Gerät nimmt keine Einstellungen an.", "Write protection set – the device accepts no settings.")
                            : TR("Kein Schreibschutz.", "No write protection.");
    if (s.model != relay::Model::M1) {
        t += L"  ·  ";
        if (s.longMode) {
            t += TR("Langes Telegramm", "Long telegram");
            if (!s.fabNo.empty()) t += Fmt(TR(" · Fabriknummer %s", " · serial number %s"), s.fabNo.c_str());
            if (s.monthly) t += Fmt(TR(" · %d Monatswerte", " · %d monthly values"), s.monthly);
            if (!s.software.empty()) t += Fmt(TR(" · Software %s", " · software %s"), s.software.c_str());
            if (s.errFlags > 0) t += Fmt(TR(" · Fehlerbits %02X", " · error bits %02X"), s.errFlags);
        } else {
            t += TR("Kurzes Telegramm (ohne Fabriknummer und Monatswerte)", "Short telegram (without serial number and monthly values)");
        }
        t += L"\n" + Fmt(TR("Uhr im Gerät %s", "Device clock %s"), relay::DateText(s.now, true).c_str());
        if (s.haveDue)
            t += Fmt(TR("  ·  Stichtag %s: %s", "  ·  due date %s: %s"), relay::DateText(s.lastDue, false).c_str(),
                     relay::CounterText(s.dueValue, s.vif, g_de).c_str());
        t += Fmt(TR("  ·  nächster Stichtag %s", "  ·  next due date %s"), relay::DateText(s.nextDue, false).c_str());
    }
    SetWindowTextW(u.rlInfo, t.c_str());
}

// chan: gewaehlter Eingang (0 ...), wenn ihn MBusConfBox vor dem Lesen umgeschaltet hat, sonst -1; why: Grund bei einem Fehler
void OnRelayRead(Result r, const std::vector<mbus::Telegram>& ts, const std::wstring& addr, const std::wstring& portName, int chan, const std::wstring& why)
{
    g_rlHave = false;
    g_rlWhy.clear();
    g_rlHint.clear();
    relay::State s;
    if (r != Result::Ok) {
        g_rlWhy = std::wstring(TR("Lesen fehlgeschlagen: ", "Reading failed: ")) + mbus::ResultText(r, g_de);
        if (!why.empty()) g_rlHint = why;
        else if (addr == L"254" && (r == Result::Invalid || r == Result::Collision))
            g_rlHint = TR("An Adresse 254 antworten alle Geräte am Bus gleichzeitig. 254 nur verwenden, wenn der Impulsadapter allein am "
                          "Pegelwandler hängt – sonst seine Primär- oder Sekundäradresse eintragen (Seite „Bus durchsuchen“).",
                          "All devices on the bus answer at address 254 at once. Use 254 only when the pulse adapter is the only device on "
                          "the level converter – otherwise enter its primary or secondary address (page “Scan bus”).");
    } else if (!relay::Parse(ts, s, g_rlWhy, g_de) || (chan >= 0 && s.port != chan)) {
        if (g_rlWhy.empty())
            g_rlWhy = Fmt(TR("Die Antwort kommt von Eingang %d, gewählt ist Eingang %d", "The reply comes from input %d, selected is input %d"), s.port + 1, chan + 1);
        LogUi(mbus::LogKind::Warn, g_rlWhy);
        SetStatus(0, g_rlWhy);
    } else {
        g_rl = s;
        g_rlHave = true;
        g_rlAddr = addr;
        g_rlPort = portName;
        g_rlWhen = NowText();
        SetWindowTextW(u.rlPrim, std::to_wstring(ts[0].address).c_str());
        SetWindowTextW(u.rlId, mbus::BcdId(s.id).c_str());
        SendMessageW(u.rlMed, CB_SETCURSEL, RelayMedIndex(s.medium), 0);
        SendMessageW(u.rlUnit, CB_SETCURSEL, RelayUnitIndex(s.vif), 0);
        SetWindowTextW(u.rlCount, std::to_wstring(s.counter).c_str());
        if (s.haveInfo) {
            SetWindowTextW(u.rlNum, std::to_wstring(s.numerator).c_str());
            SetWindowTextW(u.rlDen, std::to_wstring(s.denominator).c_str());
        }
        SetCheck(u.rlTarA, s.tariffA);
        SetCheck(u.rlTarB, s.tariffB);
        SetCheck(u.rlSample, s.sampleLong);
        SetWindowTextW(u.rlNow, NowStamp().c_str());
        g_rlNowAuto = true;
        const std::wstring due = s.nextDue.valid ? relay::DateText(s.nextDue, false) : DefaultDueText();
        SetWindowTextW(u.rlDue, due.c_str());
        SetStatus(0, Fmt(TR("Gelesen: %s, Kennnummer %s", "Read: %s, ID %s"), relay::ModelName(s.model).c_str(), mbus::BcdId(s.id).c_str()));
    }
    ShowRelayState();
    UpdateRelayButtons(g_thread != nullptr);
    UpdateRelayPreview();
}

void RelayRead()
{
    if (g_thread) return;
    mbus::Target t;
    if (!CollectTarget(t, true)) return;
    const int chan = ComboSel(u.rlChan) - 1;                         // -1 = automatisch
    const bool select = chan >= 0 && !t.secondary && t.primary == mbus::ADDR_TEST;
    const std::wstring portName = TopPortName(), addr = Trim(GetText(u.addr));
    auto res = std::make_shared<std::vector<mbus::Telegram>>();
    auto why = std::make_shared<std::wstring>();
    JobOpt o;
    o.onDone = [res, addr, portName, why, want = select ? chan : -1](Result r) { OnRelayRead(r, *res, addr, portName, want, *why); };
    StartJob(TR("Impulsadapter lesen", "Read pulse adapter"), [t, chan, select, res, why](mbus::Master& m) {
        Result r = Result::Ok;
        if (select) {
            // Adresse 254: der Kanal-Datensatz 01 7F bestimmt, welcher Eingang antwortet. Er wird geschrieben, also nur, wenn genau ein Geraet antwortet
            r = m.AddressForWrite(t);
            // Das FCB neu beginnen: Direkt nach einer Abfrage koennte das Geraet den Datensatz fuer deren Wiederholung halten
            if (r == Result::Ok && (r = m.SndNke(mbus::ADDR_TEST)) == Result::NoReply) r = Result::Ok;
            if (r == Result::Ok) {
                m.Log(mbus::LogKind::Info, Fmt(m.De() ? L"Eingang %d wählen (01 7F)" : L"Selecting input %d (01 7F)", chan + 1));
                r = m.SndUd(mbus::ADDR_TEST, mbus::CI_DATA_SEND, relay::CmdSelectPort(chan));
            }
        }
        if (r == Result::Ok) r = m.ReadAll(t, !select, true, *res);
        *why = m.Why();
        if (!res->empty()) PostMessageW(g_wnd, WM_APP_READ, 0, (LPARAM) new std::vector<mbus::Telegram>(*res));
        return r;
    }, std::move(o));
}

// Kennung des zuletzt gelesenen Impulsadapters: Vor dem Schreiben muss genau er antworten
mbus::SecondaryAddress RelayIdentity()
{
    mbus::SecondaryAddress s;
    memcpy(s.id, g_rl.id, sizeof s.id);
    s.man = g_rl.man;
    s.version = g_rl.version;
    s.medium = g_rl.medium;
    return s;
}

// Schreiben nur an das Geraet, das zuletzt gelesen wurde
bool RelaySameTarget()
{
    if (g_rlHave && Trim(GetText(u.addr)) == g_rlAddr && _wcsicmp(TopPortName().c_str(), g_rlPort.c_str()) == 0) return true;
    MsgBox(TR("Anschluss oder Adresse oben haben sich seit dem Lesen geändert. Bitte den Impulsadapter zuerst neu lesen.",
              "The port or address above changed since reading. Please read the pulse adapter again first."),
           MB_OK | MB_ICONINFORMATION);
    return false;
}

void RelayWrite()
{
    if (g_thread || !RelaySameTarget()) return;
    relay::Settings w;
    w.model = g_rl.model;
    w.port = g_rl.port;
    w.man = g_rl.man;
    w.version = g_rl.version;
    unsigned long long v = 0;
    if (!ParseUInt(GetText(u.rlPrim), v, 250)) {
        MsgBox(TR("Primäradresse: 0 bis 250.", "Primary address: 0 to 250."), MB_OK | MB_ICONWARNING);
        SetFocus(u.rlPrim);
        return;
    }
    w.primary = (int)v;
    const std::wstring id = Trim(GetText(u.rlId));
    if (id.size() != 8 || !mbus::ParseBcdId(id, w.id, false)) {
        MsgBox(TR("Kennnummer: genau 8 Ziffern.", "ID: exactly 8 digits."), MB_OK | MB_ICONWARNING);
        SetFocus(u.rlId);
        return;
    }
    const int mi = ComboSel(u.rlMed);
    w.medium = mi >= 0 && mi < (int)g_rlMed.size() ? g_rlMed[mi] : g_rl.medium;
    w.vif = RelayVif();
    if (!ParseUInt(GetText(u.rlCount), v, ~0ULL)) {
        MsgBox(TR("Zählerstand: ganze Zahl ab 0.", "Counter reading: whole number from 0."), MB_OK | MB_ICONWARNING);
        SetFocus(u.rlCount);
        return;
    }
    w.counter = v;
    unsigned long long num = 0, den = 0;
    if (!ParseUInt(GetText(u.rlNum), num, 999) || !ParseUInt(GetText(u.rlDen), den, 999)) {
        MsgBox(TR("Impulswert: Zähler und Nenner als ganze Zahlen eingeben.", "Pulse value: enter numerator and denominator as whole numbers."),
               MB_OK | MB_ICONWARNING);
        SetFocus(u.rlNum);
        return;
    }
    w.numerator = (int)num;
    w.denominator = (int)den;
    w.tariffA = Checked(u.rlTarA);
    w.tariffB = Checked(u.rlTarB);
    w.sampleLong = Checked(u.rlSample);
    w.writeTime = w.model != relay::Model::M1 && Checked(u.rlTime);
    if (w.writeTime) {
        if (g_rlNowAuto) {
            SetWindowTextW(u.rlNow, NowStamp().c_str());             // PC-Uhr: jetzt, nicht beim Lesen
            g_rlNowAuto = true;
        }
        if (!relay::ParseDateText(GetText(u.rlNow), w.now, true)) {
            MsgBox(Fmt(TR("Uhrzeit bitte als TT.MM.JJJJ hh:mm eingeben, Jahr %d bis %d.", "Please enter the time as DD.MM.YYYY hh:mm, year %d to %d."), relay::MIN_YEAR,
                       relay::MAX_YEAR),
                   MB_OK | MB_ICONWARNING);
            SetFocus(u.rlNow);
            return;
        }
        if (!relay::ParseDateText(GetText(u.rlDue), w.nextDue, false)) {
            MsgBox(Fmt(TR("Nächsten Stichtag bitte als TT.MM.JJJJ eingeben, Jahr %d bis %d.", "Please enter the next due date as DD.MM.YYYY, year %d to %d."), relay::MIN_YEAR,
                       relay::MAX_YEAR),
                   MB_OK | MB_ICONWARNING);
            SetFocus(u.rlDue);
            return;
        }
    }
    Bytes data;
    std::wstring err;
    if (!relay::BuildWrite(w, data, err, g_de)) {
        MsgBox(err, MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring sum = Fmt(TR("Primäradresse %d · Kennnummer %s · Medium %02X (%s)\n", "Primary address %d · ID %s · medium %02X (%s)\n"), w.primary,
                           id.c_str(), w.medium, mbus::MediumName(w.medium, g_de).c_str());
    sum += TR("Zählerstand ", "Counter reading ") + relay::CounterText(w.counter, w.vif, g_de);
    if (w.counter == g_rl.counter && w.vif == g_rl.vif)
        sum += Fmt(TR(", gelesen %s. Impulse, die der Adapter seitdem gezählt hat, gehen mit dem Schreiben verloren.\n",
                      ", read %s. Pulses the adapter has counted since then are lost when writing.\n"), g_rlWhen.c_str());
    else
        sum += Fmt(TR(" (gelesen %s: %s)\n", " (read %s: %s)\n"), g_rlWhen.c_str(), relay::CounterText(g_rl.counter, g_rl.vif, g_de).c_str());
    sum += relay::PulseText(w.numerator, w.denominator, w.vif, g_de) + L"\n";
    if (w.writeTime)
        sum += Fmt(TR("Uhrzeit %s · nächster Stichtag %s\n", "Time %s · next due date %s\n"), relay::DateText(w.now, true).c_str(),
                   relay::DateText(w.nextDue, false).c_str());
    if (MsgBox(TR("Diese Einstellungen in den Impulsadapter schreiben?\n\n", "Write these settings to the pulse adapter?\n\n") + sum +
                   L"\nSND_UD CI 51: " + mbus::HexString(data),
               MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    // Nachlesen unter der neuen Adresse, wenn oben mit Primaeradresse bzw. Kennnummer adressiert wird
    mbus::Target t;
    std::wstring perr;
    const bool parsed = mbus::ParseTarget(GetText(u.addr), t, perr, g_de);
    const bool primTarget = parsed && !t.secondary && t.primary <= 250, secTarget = parsed && t.secondary;
    const int newPrim = w.primary;
    const mbus::SecondaryAddress expect = RelayIdentity();
    StartWrite(TR("Impulsadapter schreiben", "Write pulse adapter"),
               [data](mbus::Master& m, uint8_t a) { return m.SndUd(a, mbus::CI_DATA_SEND, data); },
               [primTarget, secTarget, newPrim, id] {
                   if (primTarget) SetWindowTextW(u.addr, std::to_wstring(newPrim).c_str());
                   if (secTarget) SetWindowTextW(u.addr, id.c_str());
                   RelayRead();
               },
               false, &expect);
}

// 0 einfrieren, 1 kurzes Telegramm, 2 langes Telegramm, 3 Monatswerte loeschen, 4 Schreibschutz
void RelayCmd(int which)
{
    if (g_thread || !RelaySameTarget()) return;
    if (which == 3 &&
        MsgBox(TR("Alle gespeicherten Monatswerte im Impulsadapter löschen?\n\nDas lässt sich nicht rückgängig machen.",
                  "Erase all stored monthly values in the pulse adapter?\n\nThis cannot be undone."),
               MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    if (which == 4 && MsgBox(ProtectWarning(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    const wchar_t* titles[] = { TR("Werte einfrieren", "Freeze values"), TR("Kurzes Telegramm", "Short telegram"), TR("Langes Telegramm", "Long telegram"),
                                TR("Monatswerte löschen", "Erase monthly values"), TR("Schreibschutz", "Write protection") };
    const mbus::SecondaryAddress expect = RelayIdentity();
    StartWrite(titles[which], [which](mbus::Master& m, uint8_t a) {
        if (which == 0) return m.SndUd(a, 0x54, {});
        if (which == 4) return m.SndUd(a, mbus::CI_DATA_SEND, { 0x0F, 0x55 });
        // wie im Vorbild: erst Eingang 1 waehlen, dann Application Reset mit Subcode
        Result r = m.SndUd(a, mbus::CI_DATA_SEND, relay::CmdSelectPort(0));
        if (r != Result::Ok) return r;
        return m.SndUd(a, mbus::CI_APP_RESET, { (uint8_t)(which == 1 ? 0x20 : which == 2 ? 0x30 : 0x80) });
    }, [] { RelayRead(); }, false, &expect);
}

// ----------------------------------------------------------------------- Funkzaehler (wM-Bus)

std::wstring KeysPath()
{
    wchar_t p[1024];
    GetModuleFileNameW(nullptr, p, _countof(p));
    PathRemoveFileSpecW(p);
    return std::wstring(p) + L"\\MBusConfBox-wmbus.csv";
}

std::wstring ClockText()
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Fmt(L"%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
}

// Telegramm auswerten: erst ohne Schluessel (Kennnummer lesen), dann mit dem gespeicherten oder dem mitgegebenen
void DecodeRadio(RadioMeter& r, const aes::Key* extra = nullptr)
{
    r.info = g_rdec.Decode(r.frame, nullptr, g_de);
    if (!r.info.ok || r.info.crypt != wmbus::Crypt::NoKey) return;
    aes::Key k;
    const wmbus::KeyEntry* ke = wmbus::FindKey(g_keys, r.info.idText, mbus::ManufacturerString(r.info.man));
    if (ke && aes::ParseKey(ke->key, k)) r.info = g_rdec.Decode(r.frame, &k, g_de);
    else if (extra) r.info = g_rdec.Decode(r.frame, extra, g_de);
}

// alle gemerkten Telegramme neu auswerten (der Decoder lernt dabei aus vollstaendigen Telegrammen den Aufbau
// der Kompakttelegramme); Ergebnis ist das letzte Telegramm
void DecodeRadioAll(RadioMeter& r)
{
    for (size_t k = 0; k + 1 < r.recent.size(); ++k) {
        RadioMeter tmp;
        tmp.frame = r.recent[k];
        DecodeRadio(tmp);
    }
    DecodeRadio(r);
}

int FindRadioMeter(const std::wstring& id, const std::wstring& man)
{
    for (int i = 0; i < (int)g_rm.size(); ++i)
        if (g_rm[i].id == id && g_rm[i].man == man) return i;
    return -1;
}

int SelectedRadio()
{
    const int i = ListView_GetNextItem(u.wmList, -1, LVNI_SELECTED);
    return i >= 0 && i < (int)g_rm.size() ? i : -1;
}

std::wstring RadioValue(const RadioMeter& r)
{
    if (!r.info.decoded)
        return r.info.crypt == wmbus::Crypt::NoKey ? std::wstring(TR("verschlüsselt", "encrypted")) : std::wstring(TR("(siehe Hinweis)", "(see note)"));
    const meters::Summary s = meters::Summarize({ r.info.tele });
    if (s.value.empty()) return TR("(kein Zählerstand erkannt)", "(no reading found)");
    return s.value + (s.unit.empty() ? std::wstring() : L" " + s.unit);
}

std::wstring RadioCrypt(const RadioMeter& r)
{
    if (r.info.mode == 0 && r.info.crypt == wmbus::Crypt::None) return TR("keine", "none");
    return wmbus::ModeText(r.info, g_de) + L" – " + wmbus::CryptText(r.info.crypt, g_de);
}

std::wstring RssiText(int dbm)
{
    const wchar_t* q = dbm >= -80 ? TR("gut", "good") : dbm >= -95 ? TR("mittel", "fair") : TR("schwach", "weak");
    return Fmt(L"%d dBm (%s)", dbm, q);
}

std::wstring RadioCell(const RadioMeter& r, int col)
{
    switch (col) {
    case 0: return r.id;
    case 1: return ManText(r.info.man);
    case 2: return mbus::MediumName(r.info.type, g_de);
    case 3: return RadioValue(r);
    case 4: return RadioCrypt(r);
    case 5: return r.haveRssi ? RssiText(r.rssi) : std::wstring();
    case 6: return std::to_wstring(r.count);
    default: return r.when;
    }
}

void SetRadioRow(int i, bool insert)
{
    for (int c = 0; c < 8; ++c) {
        const std::wstring s = RadioCell(g_rm[i], c);
        if (c == 0 && insert) SetCell(u.wmList, i, 0, s);
        else ListView_SetItemText(u.wmList, i, c, (LPWSTR)s.c_str());
    }
}

void SelectRadioRow(int i)
{
    ListView_SetItemState(u.wmList, -1, 0, LVIS_SELECTED);
    if (i < 0) return;
    ListView_SetItemState(u.wmList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(u.wmList, i, FALSE);
}

// Datensaetze des markierten Zaehlers; setKey: auch das Schluesselfeld fuellen (nur beim Markieren, nicht bei jedem Telegramm)
void ShowRadioMeter(bool setKey)
{
    if (!u.wmRecs) return;
    const int i = SelectedRadio();
    SendMessageW(u.wmRecs, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.wmRecs);
    std::wstring key;
    bool simKey = false;
    if (i >= 0) {
        const RadioMeter& r = g_rm[i];
        int row = 0;
        auto add = [&row](const std::wstring& nr, const std::wstring& name, const std::wstring& value, const std::wstring& unit, const std::wstring& fn,
                          const std::wstring& stor, const std::wstring& tar, const std::wstring& note) {
            const std::wstring c[8] = { nr, name, value, unit, fn, stor, tar, note };
            for (int k = 0; k < 8; ++k) SetCell(u.wmRecs, row, k, c[k]);
            ++row;
        };
        const std::wstring none;
        add(none, TR("Telegramm", "Telegram"), Fmt(L"C %02X – %s", r.info.c, wmbus::CFieldText(r.info.c, g_de).c_str()), none, none, none, none,
            Fmt(TR("Zugriffsnummer %u, Status %02X", "access number %u, status %02X"), r.info.access, r.info.status));
        add(none, TR("Aufbau", "Layers"), r.info.layers, none, none, none, none, r.source.empty() ? none : TR("Quelle: ", "Source: ") + r.source);
        add(none, TR("Verschlüsselung", "Encryption"), RadioCrypt(r), none, none, none, none, none);
        if (!r.info.note.empty()) add(none, TR("Hinweis", "Note"), r.info.note, none, none, none, none, none);
        int n = 0;
        if (r.info.decoded)
            for (const mbus::Record& rec : r.info.tele.records)
                add(std::to_wstring(++n), rec.name, rec.value, rec.unit, mbus::FunctionName(rec.function, g_de), std::to_wstring(rec.storage),
                    std::to_wstring(rec.tariff), rec.note);
        add(none, TR("Rohdaten", "Raw data"), mbus::HexString(r.frame), none, none, none, none, Fmt(TR("%u Byte", "%u bytes"), (unsigned)r.frame.size()));
        if (const wmbus::KeyEntry* ke = wmbus::FindKey(g_keys, r.id, r.man)) {
            key = ke->key;
        } else if (_wcsicmp(r.source.c_str(), L"SIM") == 0) {
            for (const auto& sm : wmbus::SimMeters())
                if (r.id == sm.id && sm.key && *sm.key) {
                    key = sm.key;
                    simKey = true;
                }
        }
    }
    SendMessageW(u.wmRecs, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(u.wmRecs, nullptr, TRUE);
    EnableWindow(u.wmKeySave, i >= 0);
    EnableWindow(u.wmKeyDel, i >= 0 && wmbus::FindKey(g_keys, g_rm[i].id, g_rm[i].man) != nullptr);
    if (setKey) {
        SetWindowTextW(u.wmKey, key.c_str());
        if (simKey)
            SetStatus(0, TR("Simulator: Der Schlüssel steht im Feld – „Schlüssel speichern“ entschlüsselt den Zähler",
                            "Simulator: the key is in the field – “Save key” decrypts the meter"));
    }
}

void FillRadioList()
{
    if (!u.wmList) return;
    const int sel = SelectedRadio();
    SendMessageW(u.wmList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(u.wmList);
    for (int i = 0; i < (int)g_rm.size(); ++i) SetRadioRow(i, true);
    if (sel >= 0 && sel < (int)g_rm.size()) ListView_SetItemState(u.wmList, sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(u.wmList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(u.wmList, nullptr, TRUE);
}

// Sprachwechsel: Datensaetze in der neuen Sprache
void RedecodeRadio()
{
    for (RadioMeter& r : g_rm) DecodeRadioAll(r);
    FillRadioList();
    ShowRadioMeter(false);
}

std::wstring RadioIdleText()
{
    return TR("Empfang aus – Funkstick anstecken, Anschluss, Stick und Modus wählen. „SIM“ empfängt Beispielzähler ohne Stick.",
              "Reception off – plug in the radio stick, choose port, stick and mode. “SIM” receives sample meters without a stick.");
}

void UpdateRadioStatus()
{
    if (!g_radio || g_radio->stop) return;
    std::wstring s = TR("Empfang läuft", "Receiving");
    s += Fmt(TR(" · %d Telegramme, %d Zähler", " · %d telegrams, %d meters"), g_radioCount, (int)g_rm.size());
    if (!g_radioInfo.empty()) s += L" · " + g_radioInfo;
    SetWindowTextW(u.wmStatus, s.c_str());
}

// ein Telegramm in die Liste; Ergebnis: Zeile des Zaehlers oder -1 (unlesbar)
int OnRadioTelegram(const wmbus::Received& rx, const std::wstring& when, const std::wstring& source, const aes::Key* extra = nullptr)
{
    RadioMeter tmp;
    tmp.frame = rx.frame;
    DecodeRadio(tmp, extra);
    if (!tmp.info.ok) {
        LogUi(mbus::LogKind::Warn, TR("Funk: unlesbares Telegramm – ", "Radio: unreadable telegram – ") + tmp.info.note + L"  " + mbus::HexString(rx.frame));
        return -1;
    }
    const std::wstring id = tmp.info.idText, man = mbus::ManufacturerString(tmp.info.man);
    int i = FindRadioMeter(id, man);
    const bool isNew = i < 0;
    if (isNew) {
        g_rm.emplace_back();
        i = (int)g_rm.size() - 1;
        g_rm[i].id = id;
        g_rm[i].man = man;
    }
    RadioMeter& r = g_rm[i];
    r.info = std::move(tmp.info);
    r.frame = rx.frame;
    r.recent.push_back(rx.frame);
    if (r.recent.size() > 8) r.recent.erase(r.recent.begin());
    r.haveRssi = rx.haveRssi;
    r.rssi = rx.rssi;
    ++r.count;
    r.when = when;
    r.source = source;
    SetRadioRow(i, isNew);
    if (isNew)
        LogUi(mbus::LogKind::Info, Fmt(TR("Funkzähler %s %s (%s): %s – %s", "Radio meter %s %s (%s): %s – %s"), id.c_str(), man.c_str(),
                                       mbus::MediumName(r.info.type, g_de).c_str(),
                                       (!r.info.decoded && r.info.crypt != wmbus::Crypt::NoKey ? r.info.note : RadioValue(r)).c_str(),
                                       RadioCrypt(r).c_str()));
    if (i == SelectedRadio()) ShowRadioMeter(false);
    return i;
}

void UpdateRadioButtons()
{
    if (!u.wmStart) return;
    const bool on = g_radio != nullptr;
    SetWindowTextW(u.wmStart, on ? TR("Empfang beenden", "Stop receiving") : TR("Empfang starten", "Start receiving"));
    EnableWindow(u.wmStart, !(on && g_radio->stop));
    for (HWND h : { u.wmPort, u.wmStick, u.wmMode }) EnableWindow(h, !on);
}

void PostRadio(int kind, const std::wstring& text, const wmbus::Received* rx)
{
    auto* m = new RadioMsg;
    m->kind = kind;
    m->text = text;
    m->when = ClockText();
    if (rx) m->rx = *rx;
    if (!PostMessageW(g_wnd, WM_APP_RADIO, 0, (LPARAM)m)) delete m;
}

// Empfangs-Thread: Stick einstellen, dann alle 200 ms abfragen, bis stop gesetzt ist
DWORD WINAPI RadioProc(void* p)
{
    RadioJob* j = (RadioJob*)p;
    const bool de = j->de;
    const int baud = wmbus::StickBaud(j->type);
    std::unique_ptr<port::Port> pt = port::IsSimulator(j->port) ? wmbus::CreateRadioSimulator(j->type) : port::CreateSerial(j->port);
    std::wstring err, info;
    if (!pt || !pt->Open(baud, err) || !pt->Configure(baud, port::Parity::None, err)) {
        if (pt) pt->Close();
        PostRadio(2, err.empty() ? std::wstring(de ? L"Der Anschluss lässt sich nicht öffnen." : L"The port cannot be opened.") : err, nullptr);
        return 0;
    }
    pt->SetLines(true, true);
    pt->Purge();
    std::unique_ptr<wmbus::Stick> stick = wmbus::CreateStick(j->type, *pt, de);
    if (!stick->Start(j->mode, info, err)) {
        stick.reset();
        pt->Close();
        PostRadio(2, err, nullptr);
        return 0;
    }
    PostRadio(0, info, nullptr);
    while (!j->stop) {
        std::vector<wmbus::Received> rx;
        if (!stick->Poll(rx, 200)) {
            stick.reset();
            pt->Close();
            PostRadio(2, de ? L"Verbindung zum Funkstick unterbrochen (abgezogen?)" : L"Connection to the radio stick lost (unplugged?)", nullptr);
            return 0;
        }
        for (const wmbus::Received& r : rx) PostRadio(1, L"", &r);
    }
    stick.reset();
    pt->Close();
    PostRadio(3, L"", nullptr);
    return 0;
}

void StartRadio()
{
    if (g_radio) return;
    const int pi = ComboSel(u.wmPort);
    if (pi < 0 || pi >= (int)g_radioPorts.size()) {
        MsgBox(TR("Bitte den Anschluss des Funksticks wählen.", "Please choose the port of the radio stick."), MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring portName = g_radioPorts[pi].name;
    if (!port::IsSimulator(portName)) {
        if (g_cyc.on && _wcsicmp(g_cyc.port.c_str(), portName.c_str()) == 0) {
            MsgBox(Fmt(TR("Über %s läuft gerade das zyklische Auslesen der Zählerliste.", "Cyclic reading of the meter list is running via %s."), portName.c_str()),
                   MB_OK | MB_ICONWARNING);
            return;
        }
        if (_wcsicmp(TopPortName().c_str(), portName.c_str()) == 0 &&
            MsgBox(Fmt(TR("%s ist oben als M-Bus-Anschluss gewählt. Steckt dort wirklich der Funkstick?\n\nAn einem M-Bus-Pegelwandler gingen die "
                          "Befehle für den Stick auf den Bus.",
                          "%s is selected above as the M-Bus port. Is the radio stick really connected there?\n\nOn an M-Bus level converter the "
                          "commands for the stick would go onto the bus."),
                       portName.c_str()),
                   MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        if (g_dev && _wcsicmp(g_devName.c_str(), portName.c_str()) == 0) {
            if (g_thread) {
                MsgBox(Fmt(TR("%s ist gerade für einen M-Bus-Auftrag belegt.", "%s is busy with an M-Bus job right now."), portName.c_str()),
                       MB_OK | MB_ICONWARNING);
                return;
            }
            g_dev->Close();                             // oben noch offen gehalten: freigeben
            UpdatePortStatus();
        }
    }
    auto j = std::make_unique<RadioJob>();
    j->port = portName;
    j->type = (wmbus::StickType)std::clamp(ComboSel(u.wmStick), 0, (int)wmbus::StickType::Count - 1);
    j->mode = (wmbus::LinkMode)std::clamp(ComboSel(u.wmMode), 0, (int)wmbus::LinkMode::Count - 1);
    j->de = g_de;
    g_radio = std::move(j);
    g_radioInfo.clear();
    g_radioCount = 0;
    g_radioThread = CreateThread(nullptr, 0, RadioProc, g_radio.get(), 0, nullptr);
    if (!g_radioThread) {
        g_radio.reset();
        UpdateRadioButtons();
        return;
    }
    g_set.wmPort = portName;
    SetWindowTextW(u.wmStatus, Fmt(TR("Verbinde mit dem Funkstick an %s …", "Connecting to the radio stick on %s …"), portName.c_str()).c_str());
    LogUi(mbus::LogKind::Info, Fmt(TR("Funkempfang starten: %s an %s, %s", "Starting radio reception: %s on %s, %s"), wmbus::StickName(g_radio->type).c_str(),
                                   portName.c_str(), wmbus::LinkModeName(g_radio->mode, g_de).c_str()));
    UpdateRadioButtons();
}

void StopRadio()
{
    if (!g_radio || g_radio->stop) return;
    g_radio->stop = true;
    SetWindowTextW(u.wmStatus, TR("Empfang wird beendet …", "Stopping reception …"));
    UpdateRadioButtons();
}

void OnRadioEnded(const RadioMsg& m)
{
    bool done = true;
    if (g_radioThread) {
        done = WaitForSingleObject(g_radioThread, 5000) == WAIT_OBJECT_0;
        CloseHandle(g_radioThread);
        g_radioThread = nullptr;
    }
    const bool asked = g_radio && g_radio->stop;
    if (done) g_radio.reset();
    else (void)g_radio.release();                       // Thread haengt noch: Auftrag nicht freigeben
    UpdateRadioButtons();
    if (m.kind == 2) {
        const std::wstring s = TR("Funkempfang beendet: ", "Radio reception ended: ") + m.text;
        SetWindowTextW(u.wmStatus, s.c_str());
        LogUi(mbus::LogKind::Error, s);
        SetStatus(0, s);
        if (!asked && !g_closing)
            MsgBox(TR("Der Funkempfang ließ sich nicht starten oder wurde unterbrochen:\n\n", "Radio reception could not be started or was interrupted:\n\n") +
                       m.text,
                   MB_OK | MB_ICONERROR);
    } else {
        const std::wstring s = Fmt(TR("Funkempfang beendet – %d Telegramme, %d Zähler in der Liste", "Radio reception stopped – %d telegrams, %d meters in the list"),
                                   g_radioCount, (int)g_rm.size());
        SetWindowTextW(u.wmStatus, s.c_str());
        LogUi(mbus::LogKind::Info, s);
    }
}

void OnRadioMsg(const RadioMsg& m)
{
    switch (m.kind) {
    case 0:
        if (g_radio) g_radioInfo = m.text + L" · " + wmbus::LinkModeName(g_radio->mode, g_de) + L" · " + g_radio->port;
        LogUi(mbus::LogKind::Info, TR("Funkstick bereit: ", "Radio stick ready: ") + m.text);
        UpdateRadioStatus();
        UpdateRadioButtons();
        return;
    case 1:
        ++g_radioCount;
        OnRadioTelegram(m.rx, m.when, g_radio ? g_radio->port : std::wstring());
        UpdateRadioStatus();
        return;
    default:
        OnRadioEnded(m);
        return;
    }
}

bool KeyMatches(const wmbus::KeyEntry& e, const RadioMeter& r)
{
    return e.id == r.id && (e.man.empty() || _wcsicmp(e.man.c_str(), r.man.c_str()) == 0);
}

void SaveRadioKey()
{
    const int i = SelectedRadio();
    if (i < 0) {
        MsgBox(TR("Bitte zuerst einen Zähler in der Liste markieren.", "Please select a meter in the list first."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    aes::Key k;
    if (!aes::ParseKey(GetText(u.wmKey), k)) {
        MsgBox(TR("Der AES-Schlüssel hat 32 Hexziffern (16 Byte), z. B. 00112233445566778899AABBCCDDEEFF.",
                  "The AES key has 32 hex digits (16 bytes), e.g. 00112233445566778899AABBCCDDEEFF."),
               MB_OK | MB_ICONWARNING);
        SetFocus(u.wmKey);
        return;
    }
    RadioMeter& r = g_rm[i];
    const std::wstring kt = aes::KeyText(k);
    bool found = false;
    for (auto& e : g_keys)
        if (KeyMatches(e, r)) {
            e.key = kt;
            found = true;
        }
    if (!found) g_keys.push_back({ r.id, r.man, kt, mbus::MediumName(r.info.type, g_de) });
    if (!wmbus::SaveKeys(KeysPath(), g_keys)) {
        MsgBox(TR("Die Schlüsseldatei ließ sich nicht schreiben:\n", "The key file could not be written:\n") + KeysPath(), MB_OK | MB_ICONERROR);
        return;
    }
    DecodeRadioAll(r);
    SetRadioRow(i, false);
    ShowRadioMeter(true);
    const std::wstring s = Fmt(TR("Schlüssel für %s gespeichert – %s", "Key for %s saved – %s"), r.id.c_str(), wmbus::CryptText(r.info.crypt, g_de).c_str());
    SetStatus(0, s);
    LogUi(r.info.crypt == wmbus::Crypt::WrongKey ? mbus::LogKind::Warn : mbus::LogKind::Info, s);
}

void RemoveRadioKey()
{
    const int i = SelectedRadio();
    if (i < 0) return;
    RadioMeter& r = g_rm[i];
    const size_t before = g_keys.size();
    g_keys.erase(std::remove_if(g_keys.begin(), g_keys.end(), [&r](const wmbus::KeyEntry& e) { return KeyMatches(e, r); }), g_keys.end());
    if (g_keys.size() == before) {
        SetStatus(0, TR("Für diesen Zähler ist kein Schlüssel gespeichert", "No key is stored for this meter"));
        return;
    }
    if (!wmbus::SaveKeys(KeysPath(), g_keys)) {
        MsgBox(TR("Die Schlüsseldatei ließ sich nicht schreiben:\n", "The key file could not be written:\n") + KeysPath(), MB_OK | MB_ICONERROR);
        return;
    }
    DecodeRadioAll(r);
    SetRadioRow(i, false);
    ShowRadioMeter(true);
    SetStatus(0, Fmt(TR("Schlüssel für %s entfernt", "Key for %s removed"), r.id.c_str()));
}

// Telegramm aus einem anderen Programm auswerten
void DecodePasted()
{
    Bytes b;
    if (!mbus::ParseHex(GetText(u.wmHex), b) || b.size() < 12) {
        MsgBox(TR("Bitte ein Funktelegramm als Hexbytes einfügen – es beginnt mit dem Längenfeld, z. B. 2E 44 2D 2C …",
                  "Please paste a radio telegram as hex bytes – it starts with the length field, e.g. 2E 44 2D 2C …"),
               MB_OK | MB_ICONWARNING);
        SetFocus(u.wmHex);
        return;
    }
    wmbus::Crc kind;
    if (!wmbus::StripCrc(b, kind)) {
        MsgBox(TR("Die Prüfsummen im Telegramm stimmen nicht – ist es vollständig kopiert?", "The checksums in the telegram do not match – was it copied completely?"),
               MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring fieldKey = GetText(u.wmKey);
    aes::Key k;
    const bool haveField = aes::ParseKey(fieldKey, k);
    wmbus::Received rx;
    rx.frame = b;
    const int i = OnRadioTelegram(rx, ClockText(), TR("eingefügt", "pasted"), haveField ? &k : nullptr);
    if (i < 0) {
        MsgBox(TR("Das Telegramm ist nicht lesbar – Einzelheiten stehen im Protokoll.", "The telegram cannot be read – details are in the log."), MB_OK | MB_ICONWARNING);
        return;
    }
    SelectRadioRow(i);
    const bool stored = wmbus::FindKey(g_keys, g_rm[i].id, g_rm[i].man) != nullptr;
    if (haveField && !stored) SetWindowTextW(u.wmKey, fieldKey.c_str());      // Schluessel aus dem Feld: stehen lassen (noch nicht gespeichert)
    std::wstring s = Fmt(TR("Ausgewertet: %s %s – %s", "Decoded: %s %s – %s"), g_rm[i].id.c_str(), g_rm[i].man.c_str(), RadioCrypt(g_rm[i]).c_str());
    if (haveField && !stored && g_rm[i].info.crypt == wmbus::Crypt::Decrypted)
        s += TR(" (Schlüssel aus dem Feld, noch nicht gespeichert)", " (key from the field, not saved yet)");
    SetStatus(0, s);
}

void ClearRadio()
{
    g_rm.clear();
    g_rdec.Forget();
    FillRadioList();
    ShowRadioMeter(true);
    UpdateRadioStatus();
}

void SaveRadioCsv()
{
    if (g_rm.empty()) {
        MsgBox(TR("Die Liste der Funkzähler ist leer.", "The list of radio meters is empty."), MB_OK | MB_ICONINFORMATION);
        return;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring path = Fmt(TR("Funkzaehler_%04d-%02d-%02d_%02d%02d.csv", "Radio-meters_%04d-%02d-%02d_%02d%02d.csv"), st.wYear, st.wMonth, st.wDay, st.wHour,
                            st.wMinute);
    if (!AskSavePath(path, TR("CSV-Datei (*.csv)\0*.csv\0Alle Dateien\0*.*\0", "CSV file (*.csv)\0*.csv\0All files\0*.*\0"), L"csv")) return;
    const wchar_t sep = L';';
    std::wstring text = CsvLine(sep, { TR("Kennnummer", "ID"), TR("Hersteller", "Manufacturer"), L"Medium", TR("Größe", "Quantity"), TR("Zählerstand", "Reading"),
                                       TR("Einheit", "Unit"), TR("Stichtagswert", "Due-date value"), TR("Stichtag", "Due date"), TR("Zählerzeit", "Meter time"),
                                       TR("Verschlüsselung", "Encryption"), TR("Empfang (dBm)", "Signal (dBm)"), TR("Anzahl", "Count"), TR("Zuletzt", "Last") });
    for (const RadioMeter& r : g_rm) {
        meters::Summary s;
        if (r.info.decoded) s = meters::Summarize({ r.info.tele });
        text += CsvLine(sep, { r.id, r.man, mbus::MediumName(r.info.type, g_de), s.quantity, s.value, s.unit, s.dueValue, s.dueDate, s.meterTime,
                               RadioCrypt(r), r.haveRssi ? std::to_wstring(r.rssi) : std::wstring(), std::to_wstring(r.count), r.when });
    }
    if (!SaveUtf8(path, text)) MsgBox(TR("Die Datei ließ sich nicht schreiben.", "The file could not be written."), MB_OK | MB_ICONERROR);
    else SetStatus(0, TR("Gespeichert: ", "Saved: ") + path);
}

void CreateFonts()
{
    for (HFONT* f : { &g_fUi, &g_fBold, &g_fHead, &g_fMono })
        if (*f) DeleteObject(*f);
    auto mk = [](int pt10, int weight, const wchar_t* face) {
        return CreateFontW(-MulDiv(pt10, (int)g_dpi, 720), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    };
    g_fUi = mk(90, FW_NORMAL, L"Segoe UI");
    g_fBold = mk(90, FW_SEMIBOLD, L"Segoe UI");
    g_fHead = mk(105, FW_SEMIBOLD, L"Segoe UI");
    g_fMono = mk(90, FW_NORMAL, L"Consolas");
    HDC dc = GetDC(g_wnd);
    HGDIOBJ o = SelectObject(dc, g_fUi);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, o);
    ReleaseDC(g_wnd, dc);
    g_rowH = tm.tmHeight + S(8);
    if (g_navImg) ImageList_Destroy(g_navImg);
    g_navImg = ImageList_Create(1, S(28), ILC_COLOR32, 1, 0);      // 12 Seiten passen in die Mindesthoehe
}

void Place(HWND h, int x, int y, int w, int hgt) { SetWindowPos(h, nullptr, x, y, std::max(0, w), std::max(0, hgt), SWP_NOZORDER | SWP_NOACTIVATE); }

void Layout()
{
    if (!u.status) return;
    for (const Ctl& c : g_ctl) SendMessageW(c.h, WM_SETFONT, (WPARAM)g_fUi, FALSE);
    for (HWND h : { u.read, u.idHead1, u.idHead2, u.idHead3, u.cmHead1, u.cmHead2, u.rcHead, u.rwHead, u.drHead, u.mtHead, u.dgHead, u.gwHead,
                    u.rlHead })
        SendMessageW(h, WM_SETFONT, (WPARAM)g_fHead, FALSE);
    SendMessageW(u.read, WM_SETFONT, (WPARAM)g_fBold, FALSE);
    SendMessageW(u.mtCycLbl, WM_SETFONT, (WPARAM)g_fBold, FALSE);
    SendMessageW(u.rlDev, WM_SETFONT, (WPARAM)g_fBold, FALSE);
    for (HWND h : { u.log, u.rcPrev }) SendMessageW(h, WM_SETFONT, (WPARAM)g_fMono, FALSE);
    SendMessageW(u.status, WM_SETFONT, (WPARAM)g_fUi, FALSE);
    ListView_SetImageList(u.nav, g_navImg, LVSIL_SMALL);

    RECT rc;
    GetClientRect(g_wnd, &rc);
    SendMessageW(u.status, WM_SIZE, 0, 0);
    RECT sr;
    GetWindowRect(u.status, &sr);
    const int statusH = sr.bottom - sr.top;
    int parts[2] = { std::max(S(200), (int)rc.right - S(380)), -1 };
    SendMessageW(u.status, SB_SETPARTS, 2, (LPARAM)parts);

    const int m = S(10), R = g_rowH, B = R + S(4), cw = rc.right, ch = rc.bottom - statusH;
    // Kopfzeilen
    int x = m, y = m;
    Place(u.lblPort, x, y, S(70), R);
    Place(u.port, x + S(72), y, S(300), S(300));
    Place(u.refresh, x + S(376), y - S(1), S(30), B - S(2));
    x += S(420);
    Place(u.lblBaud, x, y, S(60), R);
    Place(u.baud, x + S(62), y, S(80), S(300));
    x += S(156);
    Place(u.lblAddr, x, y, S(58), R);
    // Das Adressfeld gibt im kleinsten Fenster nach, damit „Abbrechen“ ganz sichtbar bleibt
    const int addrW = std::clamp(cw - m - S(218) - (x + S(60)), S(110), S(190));
    Place(u.addr, x + S(60), y, addrW, R);
    x += S(60) + addrW + S(12);
    Place(u.read, x, y - S(2), S(100), B);
    Place(u.cancel, x + S(106), y - S(2), S(100), B);
    y += R + S(8);
    Place(u.opto, m, y, S(250), R);
    Place(u.mdk, m + S(258), y, S(250), R);
    x = m + S(520);
    Place(u.lblRetries, x, y, S(110), R);
    Place(u.retries, x + S(112), y, S(50), S(300));
    x += S(176);
    Place(u.lblExtra, x, y, S(110), R);
    Place(u.extra, x + S(112), y, S(80), S(300));
    const int top = y + R + S(12);

    // Protokoll unten
    int logH = std::max(S(110), (ch - top) * 28 / 100);
    int logTop = ch - m - logH;
    Place(u.lblLog, m, logTop - S(22), S(300), S(20));
    Place(u.log, m, logTop, cw - 2 * m, logH);

    // Seitenleiste und Seite
    const int navW = S(180), areaBottom = logTop - S(28);
    Place(u.nav, m, top, navW, areaBottom - top);
    ListView_SetColumnWidth(u.nav, 0, navW - S(6));
    const int px = m + navW + S(14), py = top, pw = cw - px - m, ph = areaBottom - top;

    // --- Auslesen
    Place(u.info, px, py, pw, S(54));
    Place(u.nke, px, py + S(58), S(330), R);
    Place(u.allTele, px + S(340), py + S(58), S(330), R);
    Place(u.records, px, py + S(58) + R + S(6), pw, ph - (S(58) + R + S(6)) - B - S(8));
    Place(u.copy, px, py + ph - B, S(120), B);
    Place(u.csv, px + S(128), py + ph - B, S(190), B);

    // --- Suche
    Place(u.scPrim, px, py, S(190), R);
    Place(u.scFrom, px + S(195), py, S(50), R);
    Place(u.scToLbl, px + S(252), py, S(30), R);
    Place(u.scTo, px + S(284), py, S(50), R);
    Place(u.scRead, px + S(350), py, S(340), R);
    Place(u.scSec, px, py + R + S(8), S(190), R);
    Place(u.scMask, px + S(195), py + R + S(8), S(100), R);
    Place(u.scManLbl, px + S(310), py + R + S(8), S(130), R);
    Place(u.scMan, px + S(442), py + R + S(8), S(60), R);
    Place(u.scBaud, px, py + 2 * (R + S(8)), pw, R);
    int sy = py + 3 * (R + S(8)) + S(2);
    Place(u.scStart, px, sy, S(150), B);
    Place(u.scHint, px + S(160), sy, pw - S(160), B);
    Place(u.scList, px, sy + B + S(8), pw, ph - (sy - py) - 2 * B - S(16));
    Place(u.scUse, px, py + ph - B, S(200), B);
    Place(u.scToList, px + S(208), py + ph - B, S(220), B);

    // --- Zaehlerliste
    {
        int yy = py;
        Place(u.mtHead, px, yy, pw, S(22));
        yy += S(26);
        Place(u.mtText, px, yy, pw, S(36));
        yy += S(42);
        Place(u.mtNameLbl, px, yy, S(42), R);
        Place(u.mtName, px + S(44), yy, S(150), R);
        Place(u.mtLocLbl, px + S(204), yy, S(56), R);
        Place(u.mtLoc, px + S(262), yy, S(130), R);
        Place(u.mtAddrLbl, px + S(402), yy, S(56), R);
        Place(u.mtAddr, px + S(460), yy, S(150), R);
        Place(u.mtBaudLbl, px + S(620), yy, S(38), R);
        Place(u.mtBaud, px + S(660), yy, S(80), S(300));
        yy += R + S(8);
        Place(u.mtAdd, px, yy, S(110), B);
        Place(u.mtChange, px + S(118), yy, S(100), B);
        Place(u.mtRemove, px + S(226), yy, S(100), B);
        Place(u.mtUp, px + S(334), yy, S(34), B);
        Place(u.mtDown, px + S(372), yy, S(34), B);
        Place(u.mtFromTop, px + S(414), yy, S(160), B);
        yy += B + S(8);
        // von unten: Zustand des Dauerbetriebs, Verlaufsdatei, Dauerbetrieb, Ablesung, Baudraten-Haken
        const int iy = py + ph - R, hy = iy - S(4) - B, dy = hy - S(6) - B, by = dy - S(14) - B, cy = by - S(6) - R;
        Place(u.mtList, px, yy, pw, std::max(S(60), cy - S(6) - yy));
        Place(u.mtAutoBaud, px, cy, pw, R);
        Place(u.mtReadAll, px, by, S(120), B);
        Place(u.mtReadSel, px + S(128), by, S(150), B);
        Place(u.mtCsv, px + S(300), by, S(170), B);
        Place(u.mtAllRec, px + S(480), by, pw - S(480), B);
        const int lw = S(96), c = px + lw + S(4);
        Place(u.mtCycLbl, px, dy, lw, B);
        Place(u.mtCycStart, c, dy, S(150), B);
        Place(u.mtCycEvery, c + S(158), dy, S(34), B);
        Place(u.mtCycMin, c + S(194), dy + S(2), S(110), S(300));
        Place(u.mtCycSel, c + S(314), dy, pw - (c - px) - S(314), B);
        Place(u.mtCycInfo, c, iy, pw - (c - px), R);
        Place(u.mtHistLbl, px, hy, lw, B);
        const int hw = pw - (c - px) - S(110) - S(90) - S(16);
        Place(u.mtHist, c, hy + S(2), hw, R);
        Place(u.mtHistBrowse, c + hw + S(8), hy, S(110), B);
        Place(u.mtHistOpen, c + hw + S(126), hy, S(90), B);
    }

    // --- Adresse und Kennung
    {
        const int lw = S(260), fx = px + lw + S(6);
        int yy = py;
        Place(u.idHead1, px, yy, pw, S(22));
        yy += S(26);
        Place(u.idPrimLbl, px, yy, lw, R);
        Place(u.idPrim, fx, yy, S(70), R);
        Place(u.idPrimBtn, fx + S(80), yy - S(2), S(130), B);
        yy += R + S(22);
        Place(u.idHead2, px, yy, pw, S(22));
        yy += S(26);
        Place(u.idIdLbl, px, yy, lw, R);
        Place(u.idId, fx, yy, S(110), R);
        yy += R + S(6);
        Place(u.idManLbl, px, yy, lw, R);
        Place(u.idMan, fx, yy, S(70), R);
        yy += R + S(6);
        Place(u.idVerLbl, px, yy, lw, R);
        Place(u.idVer, fx, yy, S(70), R);
        yy += R + S(6);
        Place(u.idMedLbl, px, yy, lw, R);
        Place(u.idMed, fx, yy, S(300), S(400));
        yy += R + S(8);
        Place(u.idSecBtn, fx, yy, S(130), B);
        yy += B + S(22);
        Place(u.idHead3, px, yy, pw, S(22));
        yy += S(26);
        Place(u.idBaudLbl, px, yy, lw, R);
        Place(u.idBaud, fx, yy, S(90), S(300));
        Place(u.idBaudBtn, fx + S(100), yy - S(2), S(130), B);
        yy += R + S(8);
        Place(u.idBaudNote, px, yy, pw, S(40));
    }

    // --- Befehle
    {
        const int bw = S(230), tx = px + bw + S(12);
        int yy = py;
        Place(u.cmHead1, px, yy, pw, S(22));
        yy += S(26);
        Place(u.cmNke, px, yy, bw, B);
        Place(u.cmNkeTxt, tx, yy, pw - bw - S(12), B);
        yy += B + S(8);
        Place(u.cmResetSub, px, yy + S(1), bw, S(400));
        Place(u.cmReset, tx, yy, S(110), B);
        Place(u.cmResetTxt, tx + S(120), yy, pw - bw - S(132), B);
        yy += B + S(8);
        Place(u.cmDesel, px, yy, bw, B);
        Place(u.cmDeselTxt, tx, yy, pw - bw - S(12), B);
        yy += B + S(22);
        Place(u.cmHead2, px, yy, pw, S(22));
        yy += S(26);
        Place(u.cmWarn, px, yy, pw, S(36));
        yy += S(42);
        for (auto [b, t] : { std::pair{ u.cmFreeze, u.cmFreezeTxt }, std::pair{ u.cmLong, u.cmLongTxt }, std::pair{ u.cmShort, u.cmShortTxt },
                             std::pair{ u.cmProt, u.cmProtTxt } }) {
            Place(b, px, yy, bw, B);
            Place(t, tx, yy + S(5), pw - bw - S(12), B + S(16));
            yy += B + S(12);
        }
    }

    // --- Datensatz
    {
        const int lw = S(200), fx = px + lw + S(6);
        int yy = py;
        Place(u.rcHead, px, yy, pw, S(22));
        yy += S(28);
        Place(u.rcDifLbl, px, yy, lw, R);
        Place(u.rcDif, fx, yy, S(260), S(400));
        yy += R + S(8);
        Place(u.rcSTLbl, px, yy, lw, R);
        Place(u.rcStor, fx, yy, S(56), R);
        Place(u.rcTarif, fx + S(64), yy, S(56), R);
        Place(u.rcSub, fx + S(128), yy, S(56), R);
        yy += R + S(8);
        Place(u.rcVifLbl, px, yy, lw, R);
        Place(u.rcVif, fx, yy, S(300), S(500));
        Place(u.rcVifHex, fx + S(310), yy, S(100), R);
        yy += R + S(8);
        Place(u.rcValLbl, px, yy, lw, R);
        Place(u.rcVal, fx, yy, S(180), R);
        yy += R + S(8);
        Place(u.rcPrevLbl, px, yy, lw, R);
        Place(u.rcPrev, fx, yy, pw - lw - S(6), R);
        yy += R + S(10);
        Place(u.rcWrite, fx, yy, S(130), B);
        yy += B + S(14);
        Place(u.rcNote, px, yy, pw, S(60));
    }

    // --- Eigenes Telegramm
    {
        int yy = py;
        Place(u.rwHead, px, yy, pw, S(22));
        yy += S(28);
        Place(u.rwUd, px, yy, pw, R);
        yy += R + S(4);
        int xx = px + S(22);
        Place(u.rwCLbl, xx, yy, S(55), R);
        Place(u.rwC, xx + S(57), yy, S(40), R);
        xx += S(112);
        Place(u.rwCiLbl, xx, yy, S(55), R);
        Place(u.rwCi, xx + S(57), yy, S(40), R);
        xx += S(112);
        Place(u.rwDataLbl, xx, yy, S(85), R);
        Place(u.rwData, xx + S(87), yy, px + pw - (xx + S(87)), R);
        yy += R + S(14);
        Place(u.rwFull, px, yy, pw, R);
        yy += R + S(4);
        Place(u.rwHex, px + S(22), yy, pw - S(22), R);
        yy += R + S(14);
        Place(u.rwReply, px, yy, S(300), R);
        yy += R + S(10);
        Place(u.rwSend, px, yy, S(130), B);
        yy += B + S(14);
        Place(u.rwNote, px, yy, pw, S(110));
    }

    // --- Adapter und Treiber
    {
        int yy = py;
        Place(u.drHead, px, yy, pw, S(22));
        yy += S(28);
        Place(u.drText, px, yy, pw, S(38));
        yy += S(44);
        const int resH = S(66), by = py + ph - B;
        int listH = std::max(S(60), by - S(10) - resH - S(8) - yy);
        Place(u.drList, px, yy, pw, listH);
        Place(u.drResult, px, yy + listH + S(8), pw - S(270), resH);
        Place(u.drPower, px + pw - S(260), yy + listH + S(8), S(260), B);
        Place(u.drInstall, px, by, S(330), B);
        Place(u.drScan, px + S(338), by, S(110), B);
        Place(u.drDevmgmt, px + S(456), by, S(140), B);
        Place(u.drVendor, px + S(604), by, S(140), B);
    }

    // --- Fehlersuche
    {
        int yy = py;
        const int simW = S(300);
        Place(u.dgHead, px, yy, pw - simW - S(90), S(22));
        Place(u.dgSimLbl, px + pw - simW - S(84), yy, S(80), R);
        Place(u.dgSim, px + pw - simW, yy, simW, S(300));
        yy += S(28);
        Place(u.dgText, px, yy, pw, S(36));
        yy += S(42);
        const int bw = S(150), cbx = px + bw + S(6), cbw = S(110), c2 = cbx + cbw + S(16);
        Place(u.dgAssist, px, yy, cbx + cbw - px, B);
        Place(u.dgAssistTxt, c2, yy, px + pw - c2, B);
        yy += B + S(6);
        Place(u.dgLine, px, yy, bw, B);
        Place(u.dgDur, cbx, yy + S(1), cbw, S(300));
        Place(u.dgBauds, c2, yy, S(160), B);
        yy += B + S(6);
        Place(u.dgQual, px, yy, bw, B);
        Place(u.dgCount, cbx, yy + S(1), cbw, S(300));
        Place(u.dgCompare, c2, yy, px + pw - c2, B);
        yy += B + S(10);
        const int by = py + ph - B, detH = std::max(S(60), std::min(S(130), (by - yy) * 2 / 5));
        const int detY = by - S(8) - detH;
        Place(u.dgList, px, yy, pw, std::max(S(50), detY - S(8) - yy));
        ListView_SetColumnWidth(u.dgList, 2, std::max(S(200), pw - S(80) - S(330) - S(24)));
        Place(u.dgDetail, px, detY, pw, detH);
        Place(u.dgFix, px, by, S(330), B);
        Place(u.dgReport, px + S(338), by, S(170), B);
        Place(u.dgClear, px + S(516), by, S(120), B);
    }

    // --- Netzwerk-Gateways
    {
        int yy = py;
        Place(u.gwHead, px, yy, pw, S(22));
        yy += S(26);
        Place(u.gwText, px, yy, pw, S(36));
        yy += S(42);
        Place(u.gwNameLbl, px, yy, S(50), R);
        Place(u.gwName, px + S(52), yy, S(170), R);
        Place(u.gwHostLbl, px + S(234), yy, S(60), R);
        Place(u.gwHost, px + S(296), yy, S(200), R);
        Place(u.gwPortLbl, px + S(508), yy, S(40), R);
        Place(u.gwPort, px + S(550), yy, S(70), R);
        yy += R + S(8);
        Place(u.gwModeLbl, px, yy, S(90), R);
        Place(u.gwMode, px + S(92), yy, S(330), S(200));
        yy += R + S(8);
        Place(u.gwAdd, px, yy, S(110), B);
        Place(u.gwChange, px + S(118), yy, S(100), B);
        Place(u.gwRemove, px + S(226), yy, S(100), B);
        Place(u.gwTest, px + S(342), yy, S(160), B);
        Place(u.gwUse, px + S(510), yy, S(190), B);
        yy += B + S(8);
        const int resH = S(54), ry = py + ph - resH;
        Place(u.gwList, px, yy, pw, std::max(S(50), ry - S(8) - yy));
        ListView_SetColumnWidth(u.gwList, 4, std::max(S(200), pw - S(150 + 160 + 60 + 110) - S(24)));
        Place(u.gwResult, px, ry, pw, resH);
    }

    // --- Impulsadapter (Relay PadPuls)
    {
        int yy = py;
        Place(u.rlHead, px, yy, pw - S(330), S(22));
        Place(u.rlChanLbl, px + pw - S(324), yy, S(66), R);
        Place(u.rlChan, px + pw - S(250), yy, S(130), S(300));
        Place(u.rlRead, px + pw - S(110), yy - S(2), S(110), B);
        yy += B + S(4);
        Place(u.rlDev, px, yy, pw, R);
        yy += R + S(2);
        Place(u.rlInfo, px, yy, pw, S(54));
        yy += S(58);
        const int lw = S(110), fx = px + lw + S(4), cx = px + S(380), cl = S(110), cfx = cx + cl + S(4), tx = cfx + S(118), tw = px + pw - tx;
        Place(u.rlPrimLbl, px, yy, lw, R);
        Place(u.rlPrim, fx, yy, S(60), R);
        Place(u.rlCountLbl, cx, yy, cl, R);
        Place(u.rlCount, cfx, yy, S(110), R);
        Place(u.rlCountTxt, tx, yy, tw, R);
        yy += R + S(6);
        Place(u.rlIdLbl, px, yy, lw, R);
        Place(u.rlId, fx, yy, S(100), R);
        Place(u.rlPulseLbl, cx, yy, cl, R);
        Place(u.rlNum, cfx, yy, S(46), R);
        Place(u.rlSlash, cfx + S(46), yy, S(18), R);
        Place(u.rlDen, cfx + S(64), yy, S(46), R);
        Place(u.rlPulseTxt, tx, yy, tw, R);
        yy += R + S(6);
        Place(u.rlMedLbl, px, yy, lw, R);
        Place(u.rlMed, fx, yy, S(250), S(400));
        Place(u.rlTarA, cx, yy, px + pw - cx, R);
        yy += R + S(6);
        Place(u.rlUnitLbl, px, yy, lw, R);
        Place(u.rlUnit, fx, yy, S(170), S(400));
        Place(u.rlTarB, cx, yy, px + pw - cx, R);
        yy += R + S(6);
        Place(u.rlSample, cx, yy, px + pw - cx, R);
        yy += R + S(10);
        Place(u.rlTime, px, yy, S(290), R);
        Place(u.rlNow, px + S(296), yy, S(130), R);
        Place(u.rlPcClock, px + S(432), yy - S(2), S(80), B);
        Place(u.rlDueLbl, px + S(518), yy, S(112), R);
        Place(u.rlDue, px + S(634), yy, S(100), R);
        yy += R + S(12);
        Place(u.rlWrite, px, yy, S(100), B);
        int bx = px + S(116);
        for (auto [h, w] : { std::pair{ u.rlFreeze, 90 }, std::pair{ u.rlShort, 125 }, std::pair{ u.rlLong, 125 }, std::pair{ u.rlErase, 160 },
                             std::pair{ u.rlProt, 115 } }) {
            Place(h, bx, yy, S(w), B);
            bx += S(w + 6);
        }
    }

    // --- Funkzaehler (wM-Bus)
    {
        int yy = py;
        Place(u.wmPortLbl, px, yy, S(66), R);
        Place(u.wmPort, px + S(68), yy, S(220), S(300));
        Place(u.wmStickLbl, px + S(298), yy, S(36), R);
        Place(u.wmStick, px + S(336), yy, S(160), S(300));
        Place(u.wmModeLbl, px + S(506), yy, S(48), R);
        Place(u.wmMode, px + S(556), yy, S(170), S(300));
        yy += R + S(8);
        Place(u.wmStart, px, yy, S(150), B);
        Place(u.wmStatus, px + S(158), yy, pw - S(158) - S(244), B);
        Place(u.wmClear, px + pw - S(236), yy, S(110), B);
        Place(u.wmCsv, px + pw - S(120), yy, S(120), B);
        yy += B + S(8);
        const int hy = py + ph - B, ky = hy - S(6) - B;
        const int listsH = std::max(S(100), ky - S(8) - yy), l1 = listsH * 45 / 100;
        Place(u.wmList, px, yy, pw, l1);
        Place(u.wmRecs, px, yy + l1 + S(6), pw, listsH - l1 - S(6));
        Place(u.wmKeyLbl, px, ky, S(110), B);
        Place(u.wmKey, px + S(112), ky + S(2), S(300), R);
        Place(u.wmKeySave, px + S(420), ky, S(150), B);
        Place(u.wmKeyDel, px + S(576), ky, S(150), B);
        Place(u.wmHexLbl, px, hy, S(110), B);
        Place(u.wmHex, px + S(112), hy + S(2), pw - S(112) - S(128), R);
        Place(u.wmDecode, px + pw - S(120), hy, S(120), B);
    }
    InvalidateRect(g_wnd, nullptr, TRUE);
}

// ----------------------------------------------------------------------- Fenster anlegen

void CreateControls()
{
    // Tooltips zuerst anlegen: AddTip meldet die Steuerelemente sofort an
    u.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, g_wnd, nullptr, g_inst, nullptr);
    SendMessageW(u.tip, TTM_SETMAXTIPWIDTH, 0, 420);
    SendMessageW(u.tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 20000);

    // Kopf (immer sichtbar)
    u.lblPort = Label(-1, TXT("Anschluss", "Port"));
    u.port = Combo(-1, ID_PORT);
    u.refresh = Button(-1, ID_REFRESH, [] { return std::wstring(L"\u21BB"); });
    u.lblBaud = Label(-1, TXT("Baudrate", "Baud rate"));
    u.baud = Combo(-1, ID_BAUD);
    u.lblAddr = Label(-1, TXT("Adresse", "Address"));
    u.addr = Edit(-1, ID_ADDR);
    u.read = Button(-1, ID_READ, TXT("Lesen", "Read"));
    u.cancel = Button(-1, ID_CANCEL, TXT("Abbrechen", "Cancel"));
    u.opto = Check(-1, ID_OPTO, TXT("ZVEI-Optokopf (vorher wecken)", "ZVEI optical head (wake up first)"));
    u.mdk = Check(-1, ID_MDK, TXT("Induktiver Kopf MDK (RTS aus)", "Inductive head MDK (RTS off)"));
    u.lblRetries = Label(-1, TXT("Wiederholungen", "Retries"));
    u.retries = Combo(-1, ID_RETRIES);
    u.lblExtra = Label(-1, TXT("Zusatzwartezeit", "Extra wait"));
    u.extra = Combo(-1, ID_EXTRA);
    u.nav = Make(WC_LISTVIEWW, WS_TABSTOP | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS, ID_NAV, -1, nullptr, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(u.nav, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    AddColumn(u.nav, 0, 170);

    // Auslesen
    u.info = Label(PgRead, nullptr, 0);
    u.nke = Check(PgRead, ID_NKE, TXT("Vorher zurücksetzen (SND_NKE)", "Reset first (SND_NKE)"));
    u.allTele = Check(PgRead, ID_ALLTELE, TXT("Alle Telegramme lesen (mehrteilige Antworten)", "Read all telegrams (multi-part replies)"));
    u.records = List(PgRead, ID_RECORDS, 0);
    int w[] = { 40, 190, 120, 70, 100, 60, 45, 70, 160, 110, 160 };
    for (int i = 0; i < 11; ++i) AddColumn(u.records, i, w[i], i == 2 ? LVCFMT_RIGHT : LVCFMT_LEFT);
    u.copy = Button(PgRead, ID_COPY, TXT("Kopieren", "Copy"));
    u.csv = Button(PgRead, ID_CSV, TXT("Als CSV speichern …", "Save as CSV …"));

    // Bus durchsuchen
    u.scPrim = Radio(PgScan, ID_SC_PRIM, TXT("Primäradressen von", "Primary addresses from"));
    u.scFrom = Edit(PgScan, ID_SC_FROM, ES_NUMBER);
    u.scToLbl = Label(PgScan, TXT("bis", "to"));
    u.scTo = Edit(PgScan, ID_SC_TO, ES_NUMBER);
    u.scRead = Check(PgScan, ID_SC_READ, TXT("Gefundene Geräte auslesen (Kennnummer, Medium)", "Read found devices (ID, medium)"));
    u.scSec = Radio(PgScan, ID_SC_SEC, TXT("Sekundäradressen, Muster", "Secondary addresses, pattern"));
    u.scMask = Edit(PgScan, ID_SC_MASK, ES_UPPERCASE);
    u.scManLbl = Label(PgScan, TXT("Hersteller (optional)", "Manufacturer (optional)"));
    u.scMan = Edit(PgScan, ID_SC_MAN, ES_UPPERCASE);
    u.scBaud = Radio(PgScan, ID_SC_BAUD, TXT("Baudrate des Zählers an der Adresse oben suchen (300 bis 38400 Baud)",
                                             "Search the baud rate of the meter at the address above (300 to 38400 baud)"));
    u.scStart = Button(PgScan, ID_SC_START, TXT("Suche starten", "Start scan"));
    u.scHint = Label(PgScan, TXT("F im Muster = Platzhalter. Doppelklick auf einen Treffer übernimmt seine Adresse.",
                                 "F in the pattern = wildcard. Double-click a result to take over its address."));
    u.scList = List(PgScan, ID_SC_LIST, 0);
    int w2[] = { 55, 85, 170, 55, 180, 400 };
    for (int i = 0; i < 6; ++i) AddColumn(u.scList, i, w2[i]);
    u.scUse = Button(PgScan, ID_SC_USE, TXT("Als Adresse übernehmen", "Use as address"));
    u.scToList = Button(PgScan, ID_SC_TOLIST, TXT("In Zählerliste übernehmen", "Add to meter list"));
    AddTip(u.scToList, TXT("Übernimmt die markierten Treffer – ohne Markierung alle – mit der Baudrate oben in die Zählerliste.",
                           "Adds the selected results – all if none is selected – with the baud rate above to the meter list."));

    // Zaehlerliste
    u.mtHead = Label(PgMeters, TXT("Zählerliste für die Stichtagsablesung", "Meter list for due-date readings"));
    u.mtText = Label(PgMeters, TXT("„Alle auslesen“ liest die Zähler nacheinander; das Ergebnis lässt sich als CSV für Excel speichern. Die Liste liegt in "
                                   "MBusConfBox-meters.csv neben dem Programm. Doppelklick zeigt die gelesenen Datensätze.",
                                   "“Read all” reads the meters one after the other; the result can be saved as CSV for Excel. The list is stored in "
                                   "MBusConfBox-meters.csv next to the program. Double-click shows the records read."), 0);
    u.mtNameLbl = Label(PgMeters, TXT("Name", "Name"));
    u.mtName = Edit(PgMeters, ID_MT_NAME);
    u.mtLocLbl = Label(PgMeters, TXT("Ort", "Location"));
    u.mtLoc = Edit(PgMeters, ID_MT_LOC);
    u.mtAddrLbl = Label(PgMeters, TXT("Adresse", "Address"));
    u.mtAddr = Edit(PgMeters, ID_MT_ADDR);
    u.mtBaudLbl = Label(PgMeters, TXT("Baud", "Baud"));
    u.mtBaud = Combo(PgMeters, ID_MT_BAUD);
    u.mtAdd = Button(PgMeters, ID_MT_ADD, TXT("Eintragen", "Add"));
    u.mtChange = Button(PgMeters, ID_MT_CHANGE, TXT("Ändern", "Change"));
    u.mtRemove = Button(PgMeters, ID_MT_REMOVE, TXT("Entfernen", "Remove"));
    u.mtUp = Button(PgMeters, ID_MT_UP, [] { return std::wstring(L"▲"); });
    u.mtDown = Button(PgMeters, ID_MT_DOWN, [] { return std::wstring(L"▼"); });
    u.mtFromTop = Button(PgMeters, ID_MT_FROMTOP, TXT("Adresse von oben", "Address from above"));
    u.mtList = List(PgMeters, ID_MT_LIST, 0);
    int w4[] = { 150, 110, 110, 50, 80, 60, 130, 80, 100, 50, 100, 80, 130, 90, 130, 180 };
    for (int i = 0; i < kMeterCols; ++i) AddColumn(u.mtList, i, w4[i], (i == 8 || i == 10) ? LVCFMT_RIGHT : LVCFMT_LEFT);
    u.mtAutoBaud = Check(PgMeters, ID_MT_AUTOBAUD, TXT("Antwortet ein Zähler nicht, die anderen Baudraten probieren (und in der Liste ändern)",
                                                       "If a meter does not answer, try the other baud rates (and change them in the list)"));
    u.mtReadAll = Button(PgMeters, ID_MT_READALL, TXT("Alle auslesen", "Read all"));
    u.mtReadSel = Button(PgMeters, ID_MT_READSEL, TXT("Markierte auslesen", "Read selected"));
    u.mtCsv = Button(PgMeters, ID_MT_CSV, TXT("Als CSV speichern …", "Save as CSV …"));
    u.mtAllRec = Check(PgMeters, ID_MT_ALLREC, TXT("Alle Datensätze (eine Zeile je Wert)", "All records (one row per value)"));
    AddTip(u.mtAddr, TXT("Primäradresse (0–250) oder Kennnummer (8 Ziffern), optional mit Hersteller, Version und Medium",
                         "Primary address (0–250) or ID (8 digits), optionally with manufacturer, version and medium"));
    AddTip(u.mtList, TXT("Doppelklick übernimmt Adresse und Baudrate nach oben und zeigt die gelesenen Datensätze. Entf entfernt.\n\n"
                         "„Erfolg“ und „Antwortzeit“ zählen alle Telegramme dieser Sitzung einzeln, auch Wiederholungen – "
                         "im Dauerbetrieb zeigt das schlechte Verbindungen.\n\n"
                         "„Achtung“ im Status: Unter dieser Adresse hat ein anderer Zähler geantwortet, als in der Liste steht.",
                         "Double-click takes over address and baud rate and shows the records read. Del removes.\n\n"
                         "“Success” and “Reply time” count every telegram of this session, retries included – "
                         "in continuous mode this reveals bad connections.\n\n"
                         "“Caution” in the status: at this address another meter answered than the one in the list."));
    AddTip(u.mtUp, TXT("Nach oben schieben", "Move up"));
    AddTip(u.mtDown, TXT("Nach unten schieben", "Move down"));
    AddTip(u.mtCsv, TXT("Eine Zeile je Zähler: Zählerstand, Stichtagswert, Zeit und Status. Trennzeichen Semikolon, UTF-8.",
                        "One row per meter: reading, due-date value, time and status. Separator semicolon, UTF-8."));
    u.mtCycLbl = Label(PgMeters, TXT("Dauerbetrieb", "Continuous"));
    u.mtCycStart = Button(PgMeters, ID_MT_CYCSTART, TXT("Zyklisch auslesen", "Read cyclically"));
    u.mtCycEvery = Label(PgMeters, TXT("alle", "every"));
    u.mtCycMin = Combo(PgMeters, ID_MT_CYCMIN);
    u.mtCycSel = Check(PgMeters, ID_MT_CYCSEL, TXT("nur markierte Zähler", "selected meters only"));
    u.mtCycInfo = Label(PgMeters, nullptr, SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOTIFY);      // SS_NOTIFY: sonst kein Kurzhinweis
    AddTip(u.mtCycInfo, [] { return g_cyc.info; });                                            // der ganze Text, wenn die Zeile zu kurz ist
    u.mtHistLbl = Label(PgMeters, TXT("Verlaufsdatei", "History file"));
    u.mtHist = Edit(PgMeters, ID_MT_HIST);
    u.mtHistBrowse = Button(PgMeters, ID_MT_HISTBROWSE, TXT("Wählen …", "Choose …"));
    u.mtHistOpen = Button(PgMeters, ID_MT_HISTOPEN, TXT("Öffnen", "Open"));
    AddTip(u.mtCycStart, TXT("Liest die Zähler in festen Abständen (zur vollen Viertelstunde, Stunde …) und hängt die Werte an die Verlaufsdatei an – "
                             "z. B. um Verbrauch oder Vorlauftemperatur über Tage zu beobachten. Solange das läuft, geht der PC nicht in den Energiesparmodus. "
                             "Batteriezähler verbrauchen bei jeder Ablesung etwas Batterie: lieber 15 Minuten oder mehr.\n\n"
                             "Der Dauerbetrieb bleibt an dem Anschluss, der beim Start oben gewählt ist. Fehlt er, steht die ausgefallene Ablesung mit "
                             "Zeit und Grund im Verlauf. Ist ein COM-Anschluss wieder da, holt MBusConfBox sie einmal nach; bei einem Gateway geht es mit "
                             "dem nächsten Termin weiter.",
                             "Reads the meters at fixed intervals (on the quarter hour, hour …) and appends the values to the history file – "
                             "e.g. to watch consumption or flow temperature over days. While it runs, the PC does not go to sleep. "
                             "Battery meters use some battery for every reading: better 15 minutes or more.\n\n"
                             "Continuous reading stays on the port selected above at the start. If the port is missing, the missed reading is entered in "
                             "the history with time and reason. Once a COM port is back, MBusConfBox makes up for the reading once; with a gateway it "
                             "continues at the next scheduled time."));
    AddTip(u.mtHist, TXT("CSV-Datei (Semikolon, UTF-8). Neue Zeilen kommen ans Ende; ist die Datei gerade in Excel geöffnet, trägt MBusConfBox sie später nach. "
                         "Das Format folgt „Alle Datensätze“. Beispielwerte des Simulators kommen in eine eigene Datei mit „-Simulator“ im Namen.",
                         "CSV file (semicolon, UTF-8). New rows are appended; if the file is open in Excel, MBusConfBox adds them later. "
                         "The format follows “All records”. Sample values from the simulator go to a separate file with “-Simulator” in its name."));

    // Adresse und Kennung
    u.idHead1 = Label(PgIdent, TXT("Primäradresse ändern", "Change primary address"));
    u.idPrimLbl = Label(PgIdent, TXT("Neue Primäradresse (0–250)", "New primary address (0–250)"));
    u.idPrim = Edit(PgIdent, ID_ID_PRIM, ES_NUMBER);
    u.idPrimBtn = Button(PgIdent, ID_ID_PRIMBTN, TXT("Schreiben", "Write"));
    u.idHead2 = Label(PgIdent, TXT("Kennnummer und Sekundäradresse ändern", "Change ID and secondary address"));
    u.idIdLbl = Label(PgIdent, TXT("Neue Kennnummer (8 Ziffern)", "New ID (8 digits)"));
    u.idId = Edit(PgIdent, ID_ID_ID, ES_NUMBER);
    u.idManLbl = Label(PgIdent, TXT("Hersteller (leer = unverändert)", "Manufacturer (empty = unchanged)"));
    u.idMan = Edit(PgIdent, ID_ID_MAN, ES_UPPERCASE);
    u.idVerLbl = Label(PgIdent, TXT("Version in Hex (leer = unverändert)", "Version in hex (empty = unchanged)"));
    u.idVer = Edit(PgIdent, ID_ID_VER, ES_UPPERCASE);
    u.idMedLbl = Label(PgIdent, TXT("Medium", "Medium"));
    u.idMed = Combo(PgIdent, ID_ID_MED);
    u.idSecBtn = Button(PgIdent, ID_ID_SECBTN, TXT("Schreiben", "Write"));
    u.idHead3 = Label(PgIdent, TXT("Baudrate des Zählers", "Baud rate of the meter"));
    u.idBaudLbl = Label(PgIdent, TXT("Neue Baudrate", "New baud rate"));
    u.idBaud = Combo(PgIdent, ID_ID_BAUD);
    u.idBaudBtn = Button(PgIdent, ID_ID_BAUDBTN, TXT("Umstellen", "Change"));
    u.idBaudNote = Label(PgIdent, TXT("Der Zähler bestätigt noch mit der alten Baudrate. Danach stellt MBusConfBox die Schnittstelle um und prüft die Verbindung.",
                                      "The meter still acknowledges at the old baud rate. MBusConfBox then switches the port and checks the connection."), 0);

    // Befehle
    u.cmHead1 = Label(PgCmd, TXT("Standardbefehle (EN 13757)", "Standard commands (EN 13757)"));
    u.cmNke = Button(PgCmd, ID_CM_NKE, TXT("Zurücksetzen (SND_NKE)", "Reset (SND_NKE)"));
    u.cmNkeTxt = Label(PgCmd, TXT("Setzt die Verbindung zum Zähler zurück; er antwortet mit E5.", "Resets the link to the meter; it answers with E5."));
    u.cmResetSub = Combo(PgCmd, ID_CM_RESETSUB);
    u.cmReset = Button(PgCmd, ID_CM_RESET, TXT("Senden", "Send"));
    u.cmResetTxt = Label(PgCmd, TXT("Application Reset (CI 50), wählt bei vielen Zählern den Telegramminhalt.", "Application reset (CI 50), selects the telegram content on many meters."));
    u.cmDesel = Button(PgCmd, ID_CM_DESEL, TXT("Auswahl aufheben", "Deselect"));
    u.cmDeselTxt = Label(PgCmd, TXT("Hebt eine Auswahl über die Sekundäradresse auf (SND_NKE an 253).", "Cancels a selection via secondary address (SND_NKE to 253)."));
    u.cmHead2 = Label(PgCmd, TXT("Herstellerbefehle für Relay-Geräte (PadPuls, PadIn, AnDi)", "Manufacturer commands for Relay devices (PadPuls, PadIn, AnDi)"));
    u.cmWarn = Label(PgCmd, TXT("Diese Befehle stammen aus der Analyse von MBConf und gelten nur für Relay-Geräte. Andere Zähler können sie anders deuten – vorher die Adresse prüfen.",
                                "These commands come from the analysis of MBConf and apply to Relay devices only. Other meters may interpret them differently – check the address first."), 0);
    u.cmFreeze = Button(PgCmd, ID_CM_FREEZE, TXT("Werte einfrieren", "Freeze values"));
    u.cmFreezeTxt = Label(PgCmd, TXT("Speichert die aktuellen Zählerstände (CI 54).", "Stores the current counter values (CI 54)."), 0);
    u.cmLong = Button(PgCmd, ID_CM_LONG, TXT("Langes Telegramm", "Long telegram"));
    u.cmLongTxt = Label(PgCmd, TXT("Alle Werte senden (01 7F 00, danach Application Reset 30).", "Send all values (01 7F 00, then application reset 30)."), 0);
    u.cmShort = Button(PgCmd, ID_CM_SHORT, TXT("Kurzes Telegramm", "Short telegram"));
    u.cmShortTxt = Label(PgCmd, TXT("Nur die wichtigsten Werte senden (01 7F 00, danach Application Reset 20).", "Send only the main values (01 7F 00, then application reset 20)."), 0);
    u.cmProt = Button(PgCmd, ID_CM_PROT, TXT("Schreibschutz setzen …", "Set write protection …"));
    u.cmProtTxt = Label(PgCmd, TXT("0F 55 – danach nimmt das Gerät keine Einstellungen mehr an.", "0F 55 – afterwards the device no longer accepts settings."), 0);

    // Datensatz
    u.rcHead = Label(PgRecord, TXT("Datensatz an den Zähler schreiben (SND_UD, CI 51)", "Write a record to the meter (SND_UD, CI 51)"));
    u.rcDifLbl = Label(PgRecord, TXT("Datenfeld", "Data field"));
    u.rcDif = Combo(PgRecord, ID_RC_DIF);
    u.rcSTLbl = Label(PgRecord, TXT("Speicher / Tarif / Untereinheit", "Storage / tariff / subunit"));
    u.rcStor = Edit(PgRecord, ID_RC_STOR, ES_NUMBER);
    u.rcTarif = Edit(PgRecord, ID_RC_TARIF, ES_NUMBER);
    u.rcSub = Edit(PgRecord, ID_RC_SUB, ES_NUMBER);
    u.rcVifLbl = Label(PgRecord, TXT("Größe und Auflösung", "Quantity and resolution"));
    u.rcVif = Combo(PgRecord, ID_RC_VIF);
    u.rcVifHex = Edit(PgRecord, ID_RC_VIFHEX, ES_UPPERCASE);
    u.rcValLbl = Label(PgRecord, TXT("Wert (ganze Zahl)", "Value (whole number)"));
    u.rcVal = Edit(PgRecord, ID_RC_VAL);
    u.rcPrevLbl = Label(PgRecord, TXT("Telegrammdaten", "Telegram data"));
    u.rcPrev = Label(PgRecord, nullptr);
    u.rcWrite = Button(PgRecord, ID_RC_WRITE, TXT("Schreiben …", "Write …"));
    u.rcNote = Label(PgRecord, TXT("Der Wert zählt in der gewählten Auflösung. Beispiel: 1234,567 m³ mit „Volumen 1 l“ ergibt 1234567. "
                                   "Impulsadapter erwarten den Zählerstand meist als 8 Ziffern BCD. Vor dem Schreiben den aktuellen Datensatz "
                                   "auf der Seite „Auslesen“ vergleichen (Spalte DIF | VIF).",
                                   "The value counts in the chosen resolution. Example: 1234.567 m³ with “Volume 1 l” gives 1234567. "
                                   "Pulse adapters usually expect the counter as 8-digit BCD. Before writing, compare the current record "
                                   "on the page “Read” (column DIF | VIF)."), 0);

    // Eigenes Telegramm
    u.rwHead = Label(PgRaw, TXT("Eigenes Telegramm senden", "Send own telegram"));
    u.rwUd = Radio(PgRaw, ID_RW_UD, TXT("An die eingestellte Adresse (Rahmen, Länge und Prüfsumme automatisch):", "To the address above (frame, length and checksum automatic):"));
    u.rwCLbl = Label(PgRaw, TXT("C (hex)", "C (hex)"));
    u.rwC = Edit(PgRaw, ID_RW_C, ES_UPPERCASE);
    u.rwCiLbl = Label(PgRaw, TXT("CI (hex)", "CI (hex)"));
    u.rwCi = Edit(PgRaw, ID_RW_CI, ES_UPPERCASE);
    u.rwDataLbl = Label(PgRaw, TXT("Daten (hex)", "Data (hex)"));
    u.rwData = Edit(PgRaw, ID_RW_DATA, ES_UPPERCASE);
    u.rwFull = Radio(PgRaw, ID_RW_FULL, TXT("Bytes unverändert senden (hex):", "Send bytes unchanged (hex):"));
    u.rwHex = Edit(PgRaw, ID_RW_HEX, ES_UPPERCASE);
    u.rwReply = Check(PgRaw, ID_RW_REPLY, TXT("Antwort abwarten", "Wait for a reply"));
    u.rwSend = Button(PgRaw, ID_RW_SEND, TXT("Senden", "Send"));
    u.rwNote = Label(PgRaw, TXT("Ohne CI-Feld entsteht ein Kurztelegramm (z. B. C 5B = REQ_UD2). Antworten mit Messwerten erscheinen auf der Seite „Auslesen“.\n"
                                "Telegramme mit CI-Feld können einen Zähler ändern. MBusConfBox prüft deshalb vorher, ob unter der Adresse genau ein Zähler "
                                "antwortet. Bei der eingestellten Adresse setzt es danach auch das passende FCB ein (C 73 statt 53). Unveränderte Bytes behalten "
                                "ihres: Nach dem Auslesen oder einer Auswahl erwarten Zähler zuerst C 73. C 53 bestätigen manche dann nur, ohne den Befehl auszuführen.",
                                "Without a CI field a short frame is sent (e.g. C 5B = REQ_UD2). Replies with readings appear on the page “Read”.\n"
                                "Telegrams with a CI field can change a meter. MBusConfBox therefore first checks whether exactly one meter answers at the "
                                "address. For the address above it then also sets the right FCB (C 73 instead of 53). Unchanged bytes keep theirs: after a readout "
                                "or a selection, meters expect C 73 first. Some only acknowledge C 53 then, without executing the command."), 0);

    // Adapter und Treiber
    u.drHead = Label(PgDrivers, TXT("USB-Adapter und Treiber", "USB adapters and drivers"));
    u.drText = Label(PgDrivers, TXT("Alle seriellen Anschlüsse und angesteckten USB-Seriell-Adapter. Fehlt einem Adapter der Treiber, holt MBusConfBox ihn "
                                    "nach Rückfrage über Windows Update. Nur diese Suche geht ins Internet, und nur auf Knopfdruck.",
                                    "All serial ports and plugged-in USB serial adapters. If an adapter has no driver, MBusConfBox fetches it via Windows Update "
                                    "after asking you. Only this search goes online, and only when you click the button."), 0);
    u.drList = List(PgDrivers, ID_DR_LIST, LVS_SINGLESEL);
    int w3[] = { 70, 220, 140, 80, 200, 120, 110 };
    for (int i = 0; i < 7; ++i) AddColumn(u.drList, i, w3[i]);
    u.drResult = Label(PgDrivers, nullptr, 0);
    u.drPower = Button(PgDrivers, ID_DR_POWER, PowerButtonText);
    AddTip(u.drPower, TXT("Wie der Haken „Computer kann das Gerät ausschalten, um Energie zu sparen“ im Geräte-Manager. Braucht Administratorrechte.",
                          "Like the box “Allow the computer to turn off this device to save power” in Device Manager. Needs administrator rights."));
    u.drInstall = Button(PgDrivers, ID_DR_INSTALL, InstallButtonText);
    u.drScan = Button(PgDrivers, ID_DR_SCAN, TXT("Neu prüfen", "Check again"));
    u.drDevmgmt = Button(PgDrivers, ID_DR_DEVMGMT, TXT("Geräte-Manager", "Device Manager"));
    u.drVendor = Button(PgDrivers, ID_DR_VENDOR, TXT("Herstellerseite", "Manufacturer page"));
    AddTip(u.drVendor, TXT("Öffnet die Treiberseite des Chip-Herstellers im Browser.", "Opens the chip maker’s driver page in the browser."));
    AddTip(u.drList, TXT("Doppelklick wählt den Anschluss oben aus.", "Double-click selects the port above."));

    // Fehlersuche
    u.dgHead = Label(PgDiag, TXT("Fehlersuche am M-Bus", "Troubleshooting the M-Bus"));
    u.dgSimLbl = Label(PgDiag, TXT("Fehlerbild", "Fault"), SS_CENTERIMAGE | SS_RIGHT);
    u.dgSim = Combo(PgDiag, ID_DG_SIM);
    AddTip(u.dgSim, TXT("Nur im Simulator: stellt typische Fehler nach, um die Prüfungen auszuprobieren.\n"
                        "Am simulierten Bus hängen Zähler mit den Adressen 1 bis 4 und zwei neue Zähler, die beide noch Adresse 0 haben.",
                        "Simulator only: reproduces typical faults to try out the checks.\n"
                        "The simulated bus has meters at addresses 1 to 4 and two new meters that both still have address 0."));
    u.dgText = Label(PgDiag, TXT("Die Prüfungen fragen über Anschluss, Baudrate und Adresse von oben – so, wie die Zentrale fragt. Für klare Ergebnisse "
                                 "die Zentrale abklemmen und den Pegelwandler möglichst nahe am Zähler anschließen.",
                                 "The checks ask via the port, baud rate and address above – the way the central unit asks. For clear results, "
                                 "disconnect the central unit and connect the level converter as close to the meter as possible."), 0);
    u.dgAssist = Button(PgDiag, ID_DG_ASSIST, TXT("Zähler wird nicht gefunden …", "Meter is not found …"));
    u.dgAssistTxt = Label(PgDiag, TXT("Prüft Schritt für Schritt Leitung, Abfrage, Baudrate und Adresse und grenzt die Ursache ein",
                                      "Checks line, request, baud rate and address step by step and narrows down the cause"));
    u.dgLine = Button(PgDiag, ID_DG_LINE, TXT("Leitung prüfen", "Check line"));
    u.dgDur = Combo(PgDiag, ID_DG_DUR);
    u.dgBauds = Button(PgDiag, ID_DG_BAUDS, TXT("Baudraten am Bus", "Baud rates on the bus"));
    u.dgQual = Button(PgDiag, ID_DG_QUAL, TXT("Verbindung testen", "Test connection"));
    u.dgCount = Combo(PgDiag, ID_DG_COUNT);
    u.dgCompare = Check(PgDiag, ID_DG_COMPARE, TXT("Mit 300, 2400 und 9600 Baud vergleichen (stellt den Zähler vorübergehend um)",
                                                   "Compare 300, 2400 and 9600 baud (switches the meter temporarily)"));
    u.dgList = List(PgDiag, ID_DG_LIST, LVS_SINGLESEL);
    AddColumn(u.dgList, 0, 80);
    AddColumn(u.dgList, 1, 330);
    AddColumn(u.dgList, 2, 420);
    u.dgDetail = Make(WC_EDITW, WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, ID_DG_DETAIL, PgDiag, nullptr, WS_EX_CLIENTEDGE);
    u.dgFix = Button(PgDiag, ID_DG_FIX, TXT("Abhilfe", "Remedy"));
    u.dgReport = Button(PgDiag, ID_DG_REPORT, TXT("Bericht speichern …", "Save report …"));
    u.dgClear = Button(PgDiag, ID_DG_CLEAR, TXT("Liste leeren", "Clear list"));
    AddTip(u.dgAssist, TXT("Fragt genau wie die Zentrale. Antwortet der Zähler nicht, sucht der Assistent weiter: andere Baudraten, Testadresse 254, "
                           "Sekundäradresse ohne Hersteller und Medium, und wer überhaupt am Bus antwortet. Er ändert nichts am Zähler.",
                           "Asks exactly like the central unit. If the meter does not answer, the assistant keeps looking: other baud rates, test "
                           "address 254, secondary address without manufacturer and medium, and who answers on the bus at all. It changes nothing "
                           "in the meter."));
    AddTip(u.dgLine, TXT("Hört den Bus ab, ohne zu senden. Ruhe ist gut. Kommen Zeichen ohne Anfrage, unterscheidet der Test vollständige Telegramme "
                         "eines anderen Masters, Störzeichen und Pegel 0, nennt, was gemessen wurde, und wie sich die Ursache eingrenzen lässt. "
                         "Jede Störung steht mit Uhrzeit im Protokoll.",
                         "Listens to the bus without sending. Silence is good. If characters arrive without a request, the test tells complete "
                         "telegrams of another master, interference and level 0 apart, states what was measured and how to narrow down the cause. "
                         "Every burst is in the log with its time."));
    AddTip(u.dgBauds, TXT("Fragt mit jeder Baudrate die Testadresse 254 und alle Sekundäradressen. Zeigt, ob am Bus Zähler mit verschiedenen "
                          "Baudraten hängen.",
                          "Asks the test address 254 and all secondary addresses at every baud rate. Shows whether meters with different baud "
                          "rates are on the bus."));
    AddTip(u.dgQual, TXT("Fragt den Zähler oben mehrmals ohne Wiederholung und zählt Treffer, Fehlerarten und Antwortzeiten.",
                         "Asks the meter above several times without retries and counts hits, kinds of errors and reply times."));
    AddTip(u.dgCompare, TXT("Lange Leitungen vertragen niedrige Baudraten besser. Der Zähler wird nacheinander umgestellt und danach "
                            "zurückgestellt; währenddessen darf keine Zentrale fragen.",
                            "Long lines cope better with low baud rates. The meter is switched in turn and switched back afterwards; no central "
                            "unit may ask meanwhile."));
    AddTip(u.dgFix, TXT("Führt die Abhilfe der gewählten Zeile aus. Was den Zähler ändert, fragt vorher nach.",
                        "Carries out the remedy of the selected row. Anything that changes the meter asks first."));
    AddTip(u.dgReport, TXT("Speichert alle Ergebnisse mit Erklärungen, Einstellungen, Adapter und dem Protokoll als Textdatei – z. B. für den Installateur.",
                           "Saves all results with explanations, settings, adapter and the log as a text file – e.g. for the installer."));

    // Netzwerk-Gateways
    u.gwHead = Label(PgGateways, TXT("Netzwerk-Gateways (M-Bus über TCP/IP)", "Network gateways (M-Bus over TCP/IP)"));
    u.gwText = Label(PgGateways, TXT("Pegelwandler mit Netzwerkanschluss (M-Bus-Gateways, Seriell-Server) hier eintragen; danach stehen sie oben unter "
                                     "„Anschluss“. Transparent: Baudrate und Parität (8E1) stellt man im Gateway ein. RFC 2217: MBusConfBox stellt sie selbst ein.",
                                     "Enter level converters with a network port (M-Bus gateways, serial servers) here; they then appear above under “Port”. "
                                     "Transparent: baud rate and parity (8E1) are set in the gateway. RFC 2217: MBusConfBox sets them itself."), 0);
    u.gwNameLbl = Label(PgGateways, TXT("Name", "Name"));
    u.gwName = Edit(PgGateways, ID_GW_NAME);
    u.gwHostLbl = Label(PgGateways, TXT("Adresse", "Address"));
    u.gwHost = Edit(PgGateways, ID_GW_HOST);
    u.gwPortLbl = Label(PgGateways, TXT("Port", "Port"));
    u.gwPort = Edit(PgGateways, ID_GW_PORT, ES_NUMBER);
    u.gwModeLbl = Label(PgGateways, TXT("Betriebsart", "Mode"));
    u.gwMode = Combo(PgGateways, ID_GW_MODE);
    u.gwAdd = Button(PgGateways, ID_GW_ADD, TXT("Hinzufügen", "Add"));
    u.gwChange = Button(PgGateways, ID_GW_CHANGE, TXT("Ändern", "Change"));
    u.gwRemove = Button(PgGateways, ID_GW_REMOVE, TXT("Entfernen", "Remove"));
    u.gwTest = Button(PgGateways, ID_GW_TEST, TXT("Verbindung testen", "Test connection"));
    u.gwUse = Button(PgGateways, ID_GW_USE, TXT("Als Anschluss wählen", "Use as port"));
    u.gwList = List(PgGateways, ID_GW_LIST, LVS_SINGLESEL);
    int w5[] = { 150, 160, 60, 110, 400 };
    for (int i = 0; i < 5; ++i) AddColumn(u.gwList, i, w5[i]);
    u.gwResult = Make(WC_EDITW, WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, PgGateways, nullptr, WS_EX_CLIENTEDGE);
    AddTip(u.gwHost, TXT("IP-Adresse oder Rechnername des Gateways, z. B. 192.168.1.50", "IP address or host name of the gateway, e.g. 192.168.1.50"));
    AddTip(u.gwPort, TXT("TCP-Port des seriellen Anschlusses im Gateway (oft 10001, 4001 oder 23)",
                         "TCP port of the serial port in the gateway (often 10001, 4001 or 23)"));
    AddTip(u.gwMode, TXT("Transparent: Das Gateway reicht die Bytes nur durch – Baudrate und Parität (8E1) im Gateway einstellen; "
                         "Baudrate umstellen und Baudrate suchen gehen dann nicht.\n"
                         "RFC 2217 (Telnet mit COM-Port-Steuerung): MBusConfBox stellt Baudrate und Parität selbst ein, wie an einem COM-Anschluss.",
                         "Transparent: the gateway only passes the bytes through – set baud rate and parity (8E1) in the gateway; "
                         "changing and searching the baud rate are not possible then.\n"
                         "RFC 2217 (Telnet with COM port control): MBusConfBox sets baud rate and parity itself, as on a COM port."));
    AddTip(u.gwTest, TXT("Baut die Verbindung zum Gateway in den Feldern auf (bei RFC 2217 mit Aushandlung) und trennt sie wieder. "
                         "Fragt keinen Zähler ab.",
                         "Connects to the gateway in the fields (with negotiation for RFC 2217) and disconnects again. Asks no meter."));
    AddTip(u.gwList, TXT("Doppelklick wählt das Gateway oben als Anschluss. Entf entfernt.", "Double-click selects the gateway above as port. Del removes."));

    // Impulsadapter (Relay PadPuls)
    u.rlHead = Label(PgRelay, TXT("Impulsadapter PadPuls M1, M2 und M4 (Relay)", "Pulse adapters PadPuls M1, M2 and M4 (Relay)"));
    u.rlChanLbl = Label(PgRelay, TXT("Eingang", "Input"), SS_CENTERIMAGE | SS_RIGHT);
    u.rlChan = Combo(PgRelay, ID_RL_CHAN);
    u.rlRead = Button(PgRelay, ID_RL_READ, TXT("Lesen", "Read"));
    u.rlDev = Label(PgRelay, nullptr);
    u.rlInfo = Label(PgRelay, nullptr, 0);
    u.rlPrimLbl = Label(PgRelay, TXT("Primäradresse", "Primary address"));
    u.rlPrim = Edit(PgRelay, ID_RL_PRIM, ES_NUMBER);
    u.rlIdLbl = Label(PgRelay, TXT("Kennnummer", "ID"));
    u.rlId = Edit(PgRelay, ID_RL_ID, ES_NUMBER);
    u.rlMedLbl = Label(PgRelay, TXT("Medium", "Medium"));
    u.rlMed = Combo(PgRelay, ID_RL_MED);
    u.rlUnitLbl = Label(PgRelay, TXT("Einheit", "Unit"));
    u.rlUnit = Combo(PgRelay, ID_RL_UNIT);
    u.rlCountLbl = Label(PgRelay, TXT("Zählerstand", "Counter"));
    u.rlCount = Edit(PgRelay, ID_RL_COUNT, ES_NUMBER);
    u.rlCountTxt = Label(PgRelay, nullptr);
    u.rlPulseLbl = Label(PgRelay, TXT("Impulswert", "Pulse value"));
    u.rlNum = Edit(PgRelay, ID_RL_NUM, ES_NUMBER);
    u.rlSlash = Label(PgRelay, [] { return std::wstring(L"/"); }, SS_CENTERIMAGE | SS_CENTER);
    u.rlDen = Edit(PgRelay, ID_RL_DEN, ES_NUMBER);
    u.rlPulseTxt = Label(PgRelay, nullptr);
    u.rlTarA = Check(PgRelay, ID_RL_TARA, TXT("Tarif A (Eingang 1 und 2)", "Tariff A (inputs 1 and 2)"));
    u.rlTarB = Check(PgRelay, ID_RL_TARB, TXT("Tarif B (Eingang 3 und 4, nur M4)", "Tariff B (inputs 3 and 4, M4 only)"));
    u.rlSample = Check(PgRelay, ID_RL_SAMPLE, TXT("Verlängerte Pulsabtastung", "Extended pulse sampling"));
    u.rlTime = Check(PgRelay, ID_RL_TIME, TXT("Uhrzeit und nächsten Stichtag schreiben:", "Write time and next due date:"));
    u.rlNow = Edit(PgRelay, ID_RL_NOW);
    u.rlPcClock = Button(PgRelay, ID_RL_PCCLOCK, TXT("PC-Uhr", "PC clock"));
    u.rlDueLbl = Label(PgRelay, TXT("nächster Stichtag", "next due date"), SS_CENTERIMAGE | SS_RIGHT);
    u.rlDue = Edit(PgRelay, ID_RL_DUE);
    u.rlWrite = Button(PgRelay, ID_RL_WRITE, TXT("Schreiben …", "Write …"));
    u.rlFreeze = Button(PgRelay, ID_RL_FREEZE, TXT("Einfrieren", "Freeze"));
    u.rlShort = Button(PgRelay, ID_RL_SHORT, TXT("Kurzes Telegramm", "Short telegram"));
    u.rlLong = Button(PgRelay, ID_RL_LONG, TXT("Langes Telegramm", "Long telegram"));
    u.rlErase = Button(PgRelay, ID_RL_ERASE, TXT("Monatswerte löschen …", "Erase monthly values …"));
    u.rlProt = Button(PgRelay, ID_RL_PROT, TXT("Schreibschutz …", "Write-protect …"));
    AddTip(u.rlChan, TXT("Nur für Adresse 254: Welcher Eingang eines PadPuls M2/M4 antworten soll (vorher 01 7F an 254). "
                         "Mit einer Primär- oder Sekundäradresse antwortet der Eingang mit dieser Adresse.",
                         "Only for address 254: which input of a PadPuls M2/M4 should answer (01 7F to 254 first). "
                         "With a primary or secondary address, the input with that address answers."));
    AddTip(u.rlRead, TXT("Liest den Impulsadapter an Anschluss und Adresse oben. Die Telegramme stehen danach auch auf der Seite „Auslesen“.",
                         "Reads the pulse adapter at the port and address above. The telegrams also appear on the page “Read”."));
    AddTip(u.rlCount, TXT("Zählerstand in der gewählten Einheit, z. B. 4512 mit „10 l“ = 45120 l. Beim Schreiben übernimmt der Adapter ihn als neuen Stand.",
                          "Counter in the chosen unit, e.g. 4512 with “10 l” = 45120 l. Writing sets it as the adapter's new reading."));
    AddTip(u.rlNum, TXT("Impulswert als Bruch: 1 Impuls = Zähler/Nenner × Einheit. Beispiel: Wasserzähler mit 1 Impuls je 2,5 l und Einheit „1 l“ = 5/2.",
                        "Pulse value as a fraction: 1 pulse = numerator/denominator × unit. Example: water meter with 1 pulse per 2.5 l and unit “1 l” = 5/2."));
    AddTip(u.rlDen, TXT("Nenner des Impulswerts", "Denominator of the pulse value"));
    AddTip(u.rlTarA, TXT("Eingang 1 zählt die Impulse, Eingang 2 (bzw. die Klemme N/L) schaltet den Tarif: Kontakt offen – Haupttarif auf Eingang 1, "
                         "Kontakt geschlossen – Nebentarif auf Eingang 2.",
                         "Input 1 counts the pulses, input 2 (or terminal N/L) switches the tariff: contact open – main tariff on input 1, "
                         "contact closed – secondary tariff on input 2."));
    AddTip(u.rlTarB, TXT("Wie Tarif A für die Eingänge 3 und 4 (nur PadPuls M4).", "Like tariff A for inputs 3 and 4 (PadPuls M4 only)."));
    AddTip(u.rlSample, TXT("Bestromt die Kontakteingänge länger, z. B. für Optokoppler-Ausgänge oder größere Kapazitäten. Ab Werk an; "
                           "aus bringt etwa 10 % mehr Batterielaufzeit.",
                           "Energizes the contact inputs longer, e.g. for optocoupler outputs or larger capacitances. On by default; "
                           "off gives about 10 % more battery life."));
    AddTip(u.rlTime, TXT("Stellt die Uhr des Geräts und den nächsten Stichtag, an dem es den Zählerstand speichert. Die Uhrzeit folgt der PC-Uhr, "
                         "solange das Feld nicht von Hand geändert wird.",
                         "Sets the device clock and the next due date on which it stores the counter. The time follows the PC clock "
                         "unless the field is changed by hand."));
    AddTip(u.rlFreeze, TXT("Speichert die aktuellen Zählerstände (CI 54).", "Stores the current counter values (CI 54)."));
    AddTip(u.rlShort, TXT("Nur die wichtigsten Werte senden (01 7F 00, danach Application Reset 20).", "Send only the main values (01 7F 00, then application reset 20)."));
    AddTip(u.rlLong, TXT("Alle Werte mit Fabriknummer und Monatswerten senden (01 7F 00, danach Application Reset 30).",
                         "Send all values with serial number and monthly values (01 7F 00, then application reset 30)."));
    AddTip(u.rlErase, TXT("Löscht die gespeicherten Monatswerte (01 7F 00, danach Application Reset 80).", "Erases the stored monthly values (01 7F 00, then application reset 80)."));
    AddTip(u.rlProt, TXT("0F 55 – danach nimmt das Gerät keine Einstellungen mehr an. Aufheben nur mit der Unprotect-Taste im verplombten Gehäuse.",
                         "0F 55 – afterwards the device no longer accepts settings. Can only be removed with the Unprotect button in the sealed housing."));

    // Funkzaehler (wM-Bus)
    u.wmPortLbl = Label(PgWmbus, TXT("Anschluss", "Port"));
    u.wmPort = Combo(PgWmbus, ID_WM_PORT);
    u.wmStickLbl = Label(PgWmbus, TXT("Stick", "Stick"));
    u.wmStick = Combo(PgWmbus, ID_WM_STICK);
    u.wmModeLbl = Label(PgWmbus, TXT("Modus", "Mode"));
    u.wmMode = Combo(PgWmbus, ID_WM_MODE);
    u.wmStart = Button(PgWmbus, ID_WM_START, [] { return std::wstring(g_radio ? TR("Empfang beenden", "Stop receiving") : TR("Empfang starten", "Start receiving")); });
    u.wmStatus = Label(PgWmbus, nullptr, SS_CENTERIMAGE | SS_ENDELLIPSIS);
    u.wmClear = Button(PgWmbus, ID_WM_CLEAR, TXT("Liste leeren", "Clear list"));
    u.wmCsv = Button(PgWmbus, ID_WM_CSV, TXT("Als CSV …", "As CSV …"));
    u.wmList = List(PgWmbus, ID_WM_LIST, LVS_SINGLESEL);
    int w6[] = { 80, 150, 120, 140, 200, 120, 60, 70 };
    for (int i = 0; i < 8; ++i) AddColumn(u.wmList, i, w6[i], i == 3 || i == 6 ? LVCFMT_RIGHT : LVCFMT_LEFT);
    u.wmRecs = List(PgWmbus, ID_WM_RECS, 0);
    int w7[] = { 36, 190, 220, 70, 90, 60, 45, 200 };
    for (int i = 0; i < 8; ++i) AddColumn(u.wmRecs, i, w7[i]);
    u.wmKeyLbl = Label(PgWmbus, TXT("AES-Schlüssel", "AES key"));
    u.wmKey = Edit(PgWmbus, ID_WM_KEY, ES_UPPERCASE);
    u.wmKeySave = Button(PgWmbus, ID_WM_KEYSAVE, TXT("Schlüssel speichern", "Save key"));
    u.wmKeyDel = Button(PgWmbus, ID_WM_KEYDEL, TXT("Schlüssel entfernen", "Remove key"));
    u.wmHexLbl = Label(PgWmbus, TXT("Telegramm (hex)", "Telegram (hex)"));
    u.wmHex = Edit(PgWmbus, ID_WM_HEX, ES_UPPERCASE);
    u.wmDecode = Button(PgWmbus, ID_WM_DECODE, TXT("Auswerten", "Decode"));
    AddTip(u.wmPort, TXT("COM-Anschluss des USB-Funksticks. „SIM“ empfängt Beispieltelegramme ohne Stick.",
                         "COM port of the USB radio stick. “SIM” receives sample telegrams without a stick."));
    AddTip(u.wmStick, TXT("IMST iM871A (57600 Baud), Amber AMB8465 (9600 Baud) oder CUL mit culfw (38400 Baud)",
                          "IMST iM871A (57600 baud), Amber AMB8465 (9600 baud) or CUL with culfw (38400 baud)"));
    AddTip(u.wmMode, TXT("Funkmodus der Zähler: T1 (viele Wasser- und Wärmezähler), C1 (neuere OMS-Zähler), S1 (selten). „C1 und T1“ empfängt beide.",
                         "Radio mode of the meters: T1 (many water and heat meters), C1 (newer OMS meters), S1 (rare). “C1 and T1” receives both."));
    AddTip(u.wmList, TXT("Jeder Zähler steht einmal in der Liste, mit seinem letzten Telegramm. Orange: verschlüsselt, Schlüssel fehlt; "
                         "rot: Schlüssel falsch oder Verschlüsselung nicht unterstützt.",
                         "Every meter appears once, with its latest telegram. Orange: encrypted, key missing; "
                         "red: wrong key or encryption not supported."));
    AddTip(u.wmKey, TXT("AES-Schlüssel des markierten Zählers: 32 Hexziffern, vom Zählerhersteller oder Messdienst. Gespeichert wird er im Klartext "
                        "in MBusConfBox-wmbus.csv neben dem Programm.",
                        "AES key of the selected meter: 32 hex digits, from the meter maker or metering service. It is stored in plain text "
                        "in MBusConfBox-wmbus.csv next to the program."));
    AddTip(u.wmHex, TXT("Funktelegramm aus einem anderen Programm einfügen (L-Feld zuerst, mit oder ohne Blockprüfsummen). Ist für den Zähler "
                        "kein Schlüssel gespeichert, gilt der im Feld „AES-Schlüssel“.",
                        "Paste a radio telegram from another program (L field first, with or without block checksums). If no key is stored "
                        "for the meter, the one in the field “AES key” is used."));
    AddTip(u.wmCsv, TXT("Eine Zeile je Funkzähler: Zählerstand, Stichtag, Verschlüsselung, Empfang. Trennzeichen Semikolon, UTF-8.",
                        "One row per radio meter: reading, due date, encryption, signal. Separator semicolon, UTF-8."));

    // Protokoll, Statuszeile
    u.lblLog = Label(-1, TXT("Protokoll", "Log"));
    u.log = Make(WC_EDITW, WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL, ID_LOG, -1, nullptr, WS_EX_CLIENTEDGE);
    SendMessageW(u.log, EM_SETLIMITTEXT, 0, 0);
    u.status = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)ID_STATUS, g_inst, nullptr);

    AddTip(u.addr, TXT("0–250: Primäradresse\n254: Testadresse – antwortet jeder Zähler, nur mit einem Gerät am Bus verwenden\n"
                       "255: Rundruf ohne Antwort (nur für Befehle)\n8 Ziffern: Sekundäradresse (Kennnummer), optional mit Hersteller, Version, Medium\n"
                       "F in der Kennnummer = Platzhalter, nur zum Lesen",
                       "0–250: primary address\n254: test address – every meter answers, use with one device on the bus only\n"
                       "255: broadcast without reply (commands only)\n8 digits: secondary address (ID), optionally with manufacturer, version, medium\n"
                       "F in the ID = wildcard, for reading only"));
    AddTip(u.opto, TXT("Optischer Auslesekopf nach ZVEI: vor dem ersten Telegramm 3,5 s lang 0x55 mit 2400 Baud 8N1 senden.",
                       "ZVEI optical probe: send 0x55 at 2400 baud 8N1 for 3.5 s before the first telegram."));
    AddTip(u.mdk, TXT("Für induktive Köpfe (z. B. Sensus MDK): RTS bleibt aus, DTR an.", "For inductive heads (e.g. Sensus MDK): RTS stays off, DTR on."));
    AddTip(u.retries, TXT("So oft wird ein Telegramm ohne gültige Antwort wiederholt.", "How often a telegram without a valid reply is repeated."));
    AddTip(u.extra, TXT("Zusätzliche Wartezeit auf die Antwort, z. B. für Funk- oder Netzwerk-Wandler.", "Extra time to wait for the reply, e.g. for radio or network converters."));
    AddTip(u.refresh, TXT("COM-Anschlüsse neu einlesen", "Re-read COM ports"));
}

void InitValues()
{
    LoadGateways();
    wmbus::LoadKeys(KeysPath(), g_keys);
    FillPorts();
    FillCombos();
    auto selIdx = [](const int* list, int n, int v) {
        for (int i = 0; i < n; ++i)
            if (list[i] == v) return i;
        return 0;
    };
    SendMessageW(u.baud, CB_SETCURSEL, selIdx(kBauds, _countof(kBauds), g_set.baud), 0);
    SendMessageW(u.idBaud, CB_SETCURSEL, selIdx(kBauds, _countof(kBauds), 9600), 0);
    SendMessageW(u.retries, CB_SETCURSEL, g_set.retries, 0);
    SendMessageW(u.extra, CB_SETCURSEL, selIdx(kExtra, _countof(kExtra), g_set.extra), 0);
    SendMessageW(u.rcDif, CB_SETCURSEL, std::clamp(g_set.rcDif, 0, (int)_countof(kDif) - 1), 0);
    SendMessageW(u.rcVif, CB_SETCURSEL, std::clamp(g_set.rcVif, 0, VifCount() - 1), 0);
    SendMessageW(u.cmResetSub, CB_SETCURSEL, 0, 0);
    SendMessageW(u.idMed, CB_SETCURSEL, 0, 0);
    SetWindowTextW(u.addr, g_set.addr.c_str());
    SetCheck(u.opto, g_set.opto);
    SetCheck(u.mdk, g_set.mdk);
    SetCheck(u.nke, g_set.nke);
    SetCheck(u.allTele, g_set.allTele);
    SetCheck(u.scPrim, g_set.scanMode == 0);
    SetCheck(u.scSec, g_set.scanMode == 1);
    SetCheck(u.scBaud, g_set.scanMode == 2);
    SendMessageW(u.mtBaud, CB_SETCURSEL, BaudIndex(g_set.baud), 0);
    SetCheck(u.mtAutoBaud, g_set.mtAutoBaud);
    SetCheck(u.mtAllRec, g_set.mtAllRec);
    SendMessageW(u.mtCycMin, CB_SETCURSEL,
                 std::find(std::begin(kCycleMin), std::end(kCycleMin), g_set.cycMin) - std::begin(kCycleMin), 0);
    SetCheck(u.mtCycSel, g_set.cycSel);
    SetWindowTextW(u.mtHist, (g_set.histPath.empty() ? HistoryPathDefault() : g_set.histPath).c_str());
    LoadMeters();
    SetWindowTextW(u.scFrom, std::to_wstring(g_set.scanFrom).c_str());
    SetWindowTextW(u.scTo, std::to_wstring(g_set.scanTo).c_str());
    SetCheck(u.scRead, g_set.scanRead);
    SetWindowTextW(u.scMask, g_set.scanMask.c_str());
    SetWindowTextW(u.scMan, g_set.scanMan.c_str());
    SetWindowTextW(u.rcStor, g_set.rcStor.c_str());
    SetWindowTextW(u.rcTarif, g_set.rcTarif.c_str());
    SetWindowTextW(u.rcSub, g_set.rcSub.c_str());
    SetWindowTextW(u.rcVifHex, g_set.rcVifHex.c_str());
    SetWindowTextW(u.rcVal, g_set.rcVal.c_str());
    SetCheck(u.rwUd, g_set.rawMode == 0);
    SetCheck(u.rwFull, g_set.rawMode == 1);
    SetWindowTextW(u.rwC, g_set.rawC.c_str());
    SetWindowTextW(u.rwCi, g_set.rawCi.c_str());
    SetWindowTextW(u.rwData, g_set.rawData.c_str());
    SetWindowTextW(u.rwHex, g_set.rawHex.c_str());
    SetCheck(u.rwReply, g_set.rawReply);
    SendMessageW(u.dgDur, CB_SETCURSEL, g_set.dgDur, 0);
    SendMessageW(u.dgCount, CB_SETCURSEL, g_set.dgCount, 0);
    SetCheck(u.dgCompare, g_set.dgCompare);
    SendMessageW(u.dgSim, CB_SETCURSEL, (int)port::SimulatorFault(), 0);
    for (HWND h : { u.idId }) SendMessageW(h, EM_SETLIMITTEXT, 8, 0);
    SendMessageW(u.idMan, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.idVer, EM_SETLIMITTEXT, 2, 0);
    SendMessageW(u.idPrim, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.scMask, EM_SETLIMITTEXT, 8, 0);
    SendMessageW(u.scMan, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.scFrom, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.scTo, EM_SETLIMITTEXT, 3, 0);
    EnableWindow(u.cancel, FALSE);
    UpdatePreview();
    // Netzwerk-Gateways, Impulsadapter, Funkzaehler
    SetWindowTextW(u.gwPort, L"10001");
    SendMessageW(u.gwMode, CB_SETCURSEL, 0, 0);
    SendMessageW(u.gwPort, EM_SETLIMITTEXT, 5, 0);
    FillGateways();
    SendMessageW(u.rlChan, CB_SETCURSEL, g_set.rlChan, 0);
    SendMessageW(u.rlMed, CB_SETCURSEL, RelayMedIndex(0x07), 0);
    SendMessageW(u.rlUnit, CB_SETCURSEL, RelayUnitIndex(0x13), 0);
    SetWindowTextW(u.rlNum, L"1");
    SetWindowTextW(u.rlDen, L"1");
    SetWindowTextW(u.rlCount, L"0");
    SetCheck(u.rlSample, true);
    SetWindowTextW(u.rlNow, NowStamp().c_str());
    g_rlNowAuto = true;
    SetWindowTextW(u.rlDue, DefaultDueText().c_str());
    SendMessageW(u.rlPrim, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.rlId, EM_SETLIMITTEXT, 8, 0);
    SendMessageW(u.rlNum, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.rlDen, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(u.rlCount, EM_SETLIMITTEXT, 15, 0);
    SendMessageW(u.wmStick, CB_SETCURSEL, g_set.wmStick, 0);
    SendMessageW(u.wmMode, CB_SETCURSEL, g_set.wmMode, 0);
    SendMessageW(u.wmKey, EM_SETLIMITTEXT, 64, 0);
    ShowRelayState();
    UpdateRelayButtons(false);
    UpdateRelayPreview();
    UpdateRadioButtons();
    SetWindowTextW(u.wmStatus, RadioIdleText().c_str());
}

void CollectSettings()
{
    Settings& s = g_set;
    int pi = ComboSel(u.port);
    if (pi >= 0 && pi < (int)g_ports.size()) s.port = g_ports[pi].name;
    int bi = ComboSel(u.baud);
    if (bi >= 0) s.baud = kBauds[bi];
    s.addr = Trim(GetText(u.addr));
    s.retries = std::max(0, ComboSel(u.retries));
    s.extra = kExtra[std::max(0, ComboSel(u.extra))];
    s.opto = Checked(u.opto);
    s.mdk = Checked(u.mdk);
    s.nke = Checked(u.nke);
    s.allTele = Checked(u.allTele);
    s.scanMode = Checked(u.scSec) ? 1 : Checked(u.scBaud) ? 2 : 0;
    s.mtAutoBaud = Checked(u.mtAutoBaud);
    s.mtAllRec = Checked(u.mtAllRec);
    s.cycMin = CycleMinutesSel();
    s.cycSel = Checked(u.mtCycSel);
    s.histPath = Trim(GetText(u.mtHist));
    if (_wcsicmp(s.histPath.c_str(), HistoryPathDefault().c_str()) == 0) s.histPath.clear();   // Standard: neben der EXE (bleibt beim Verschieben richtig)
    s.scanFrom = std::clamp(_wtoi(GetText(u.scFrom).c_str()), 0, 250);
    s.scanTo = std::clamp(_wtoi(GetText(u.scTo).c_str()), 0, 250);
    s.scanRead = Checked(u.scRead);
    s.scanMask = GetText(u.scMask);
    s.scanMan = GetText(u.scMan);
    s.rcDif = std::max(0, ComboSel(u.rcDif));
    s.rcVif = std::max(0, ComboSel(u.rcVif));
    s.rcStor = GetText(u.rcStor);
    s.rcTarif = GetText(u.rcTarif);
    s.rcSub = GetText(u.rcSub);
    s.rcVifHex = GetText(u.rcVifHex);
    s.rcVal = GetText(u.rcVal);
    s.rawMode = Checked(u.rwFull) ? 1 : 0;
    s.rawC = GetText(u.rwC);
    s.rawCi = GetText(u.rwCi);
    s.rawData = GetText(u.rwData);
    s.rawHex = GetText(u.rwHex);
    s.rawReply = Checked(u.rwReply);
    s.dgDur = std::max(0, ComboSel(u.dgDur));
    s.dgCount = std::max(0, ComboSel(u.dgCount));
    s.dgCompare = Checked(u.dgCompare);
    if (int ri = ComboSel(u.wmPort); ri >= 0 && ri < (int)g_radioPorts.size()) s.wmPort = g_radioPorts[ri].name;
    s.wmStick = std::max(0, ComboSel(u.wmStick));
    s.wmMode = std::max(0, ComboSel(u.wmMode));
    s.rlChan = std::max(0, ComboSel(u.rlChan));
}

void UpdatePortStatus()
{
    const std::wstring name = TopPortName();
    int bi = ComboSel(u.baud);
    const int baud = kBauds[bi < 0 ? 3 : bi];
    port::NetAddress na;
    std::wstring s;
    if (name.empty()) {
        s = TR("Kein Anschluss gewählt", "No port selected");
    } else if (PortMissing(name)) {
        s = name + TR(" · nicht angeschlossen", " · not connected");
    } else if (port::ParseNetworkName(name, na)) {
        // Gateway: Verbindung nur waehrend eines Auftrags
        s = (na.host.find(L':') != std::wstring::npos ? L"[" + na.host + L"]" : na.host) + L":" + std::to_wstring(na.port);
        s += na.rfc2217 ? Fmt(L" · RFC 2217, %d Baud 8E1", baud) : Fmt(TR(" · transparent, %d Baud im Gateway", " · transparent, %d baud in the gateway"), baud);
    } else {
        s = port::IsSimulator(name) ? std::wstring(L"Simulator") : name;
        s += Fmt(L" · %d Baud 8E1", baud);
        if (!port::IsSimulator(name)) {
            const bool open = g_dev && g_dev->IsOpen() && _wcsicmp(g_devName.c_str(), name.c_str()) == 0;
            s += open ? TR(" · geöffnet", " · open") : TR(" · geschlossen", " · closed");
        }
    }
    if (Checked(u.opto)) s += TR(" · Optokopf", " · optical head");
    if (g_cyc.on) {
        s += TR(" · Dauerbetrieb", " · continuous");
        if (_wcsicmp(g_cyc.port.c_str(), name.c_str()) != 0) s += TR(" über ", " via ") + g_cyc.port;
    }
    SetStatus(1, s);
}

// ----------------------------------------------------------------------- Befehle

void OnCommand(int id, int code, HWND ctl)
{
    switch (id) {
    case ID_READ:
    case IDM_READ:
        if (!g_thread) StartRead();
        return;
    case ID_CANCEL:
    case IDCANCEL:
        if (g_thread) {
            g_cancel = true;
            SetStatus(0, TR("Breche ab …", "Cancelling …"));
        }
        return;
    case ID_REFRESH:
        FillPorts();
        UpdatePortStatus();
        UpdateDiagSim();
        FillAdapters();
        return;
    case ID_DR_SCAN:
        FillAdapters();
        AnnounceMissingDrivers();
        return;
    case ID_DG_ASSIST:
        DiagAssistant();
        return;
    case ID_DG_LINE:
        DiagLine();
        return;
    case ID_DG_BAUDS:
        DiagBauds();
        return;
    case ID_DG_QUAL:
        DiagQuality();
        return;
    case ID_DG_FIX:
        DiagFix();
        return;
    case ID_DG_REPORT:
        SaveDiagReport();
        return;
    case ID_DG_CLEAR:
        ClearFindings();
        return;
    case ID_DG_SIM:
        if (code == CBN_SELCHANGE && !g_thread) {
            port::SetSimulatorFault((port::SimFault)std::max(0, ComboSel(u.dgSim)));
            LogUi(mbus::LogKind::Info, TR("Simulator-Fehlerbild: ", "Simulator fault: ") + GetText(u.dgSim));
        }
        return;
    case ID_DR_INSTALL:
        if (int i = SelectedAdapter(); i >= 0) StartDriverJob(g_adapters[i].instanceId, false);
        return;
    case ID_DR_DEVMGMT:
        ShellExecuteW(g_wnd, L"open", L"devmgmt.msc", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    case ID_DR_VENDOR:
        if (int i = SelectedAdapter(); i >= 0 && g_adapters[i].chip && g_adapters[i].chip->vendorUrl)
            ShellExecuteW(g_wnd, L"open", g_adapters[i].chip->vendorUrl, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    case ID_DR_POWER:
        StartPowerJob();
        return;
    case ID_PORT:
    case ID_BAUD:
        if (code == CBN_SELCHANGE) {
            if (id == ID_PORT) {
                g_set.port = TopPortName();
                g_released.clear();
                OpenPortEarly();
                if (g_cyc.on && _wcsicmp(g_cyc.port.c_str(), g_set.port.c_str()) != 0)
                    SetStatus(0, Fmt(TR("Der Dauerbetrieb liest weiter über %s", "Continuous reading goes on via %s"), g_cyc.port.c_str()));
            }
            UpdatePortStatus();
            UpdateDiagSim();
        }
        return;
    case IDM_RELEASE:
        ReleasePort();
        UpdatePortStatus();
        return;
    case ID_OPTO:
        if (code == BN_CLICKED) {
            if (Checked(u.opto) && ComboSel(u.baud) != 3) {
                SendMessageW(u.baud, CB_SETCURSEL, 3, 0);
                LogUi(mbus::LogKind::Info, TR("Optokopf: Baudrate auf 2400 gestellt", "Optical head: baud rate set to 2400"));
            }
            UpdatePortStatus();
        }
        return;
    case ID_COPY:
    case IDM_COPY:
        CopyRecords();
        return;
    case ID_CSV:
    case IDM_CSV:
        SaveCsv();
        return;
    case IDM_SAVELOG:
        SaveLog();
        return;
    case IDM_CLEARLOG:
        SetWindowTextW(u.log, L"");
        return;
    case IDM_EXIT:
        PostMessageW(g_wnd, WM_CLOSE, 0, 0);
        return;
    case IDM_AUTOREAD:
        g_set.autoRead = !g_set.autoRead;
        RebuildMenu();
        return;
    case IDM_HELP:
        Help();
        return;
    case IDM_ABOUT:
        About();
        return;
    case ID_SC_PRIM:
    case ID_SC_SEC:
    case ID_SC_BAUD:
        SetCheck(u.scPrim, id == ID_SC_PRIM);
        SetCheck(u.scSec, id == ID_SC_SEC);
        SetCheck(u.scBaud, id == ID_SC_BAUD);
        return;
    case ID_SC_START:
        if (Checked(u.scBaud)) StartBaudSearch();
        else StartScan();
        return;
    case ID_SC_USE:
        UseFound();
        return;
    case ID_SC_TOLIST:
        FoundToMeters();
        return;
    case ID_MT_ADD:
        AddMeter();
        return;
    case ID_MT_CHANGE:
        ChangeMeter();
        return;
    case ID_MT_REMOVE:
        RemoveMeters();
        return;
    case ID_MT_UP:
    case ID_MT_DOWN:
        MoveMeter(id == ID_MT_UP ? -1 : 1);
        return;
    case ID_MT_FROMTOP:
        MeterFromTop();
        return;
    case ID_MT_READALL:
    case ID_MT_READSEL:
        StartReadMeters(id == ID_MT_READSEL);
        return;
    case ID_MT_CSV:
        SaveMetersCsv();
        return;
    case ID_MT_CYCSTART:
        if (g_cyc.on) StopCycle(true);
        else StartCycle();
        return;
    case ID_MT_HISTBROWSE:
        BrowseHistory();
        return;
    case ID_MT_HISTOPEN:
        OpenHistory();
        return;
    case ID_ID_PRIMBTN:
        WritePrimary();
        return;
    case ID_ID_SECBTN:
        WriteSecondary();
        return;
    case ID_ID_BAUDBTN:
        WriteBaud();
        return;
    case ID_CM_NKE:
        SendNke();
        return;
    case ID_CM_RESET:
        AppReset();
        return;
    case ID_CM_DESEL:
        Deselect();
        return;
    case ID_CM_FREEZE:
    case ID_CM_LONG:
    case ID_CM_SHORT:
    case ID_CM_PROT:
        RelayCommand(id - ID_CM_FREEZE);
        return;
    case ID_RC_DIF:
    case ID_RC_VIF:
        if (code == CBN_SELCHANGE) UpdatePreview();
        return;
    case ID_RC_STOR:
    case ID_RC_TARIF:
    case ID_RC_SUB:
    case ID_RC_VIFHEX:
    case ID_RC_VAL:
        if (code == EN_CHANGE) UpdatePreview();
        return;
    case ID_RC_WRITE:
        WriteRecord();
        return;
    case ID_RW_UD:
    case ID_RW_FULL:
        SetCheck(u.rwUd, id == ID_RW_UD);
        SetCheck(u.rwFull, id == ID_RW_FULL);
        return;
    case ID_RW_SEND:
        SendRaw();
        return;
    case ID_GW_ADD:
        AddGateway();
        return;
    case ID_GW_CHANGE:
        ChangeGateway();
        return;
    case ID_GW_REMOVE:
        RemoveGateway();
        return;
    case ID_GW_TEST:
        TestGateway();
        return;
    case ID_GW_USE:
        UseGateway();
        return;
    case ID_RL_READ:
        RelayRead();
        return;
    case ID_RL_WRITE:
        RelayWrite();
        return;
    case ID_RL_FREEZE:
    case ID_RL_SHORT:
    case ID_RL_LONG:
    case ID_RL_ERASE:
    case ID_RL_PROT:
        RelayCmd(id - ID_RL_FREEZE);
        return;
    case ID_RL_UNIT:
        if (code == CBN_SELCHANGE) UpdateRelayPreview();
        return;
    case ID_RL_COUNT:
    case ID_RL_NUM:
    case ID_RL_DEN:
        if (code == EN_CHANGE) UpdateRelayPreview();
        return;
    case ID_RL_TIME:
        if (code == BN_CLICKED) UpdateRelayButtons(g_thread != nullptr);
        return;
    case ID_RL_NOW:
        if (code == EN_CHANGE) g_rlNowAuto = false;            // von Hand geaendert: nicht mehr der PC-Uhr folgen
        return;
    case ID_RL_PCCLOCK:
        SetWindowTextW(u.rlNow, NowStamp().c_str());
        g_rlNowAuto = true;
        return;
    case ID_WM_START:
        if (g_radio) StopRadio();
        else StartRadio();
        return;
    case ID_WM_PORT:
        if (code == CBN_SELCHANGE)
            if (int ri = ComboSel(u.wmPort); ri >= 0 && ri < (int)g_radioPorts.size()) g_set.wmPort = g_radioPorts[ri].name;
        return;
    case ID_WM_KEYSAVE:
        SaveRadioKey();
        return;
    case ID_WM_KEYDEL:
        RemoveRadioKey();
        return;
    case ID_WM_DECODE:
        DecodePasted();
        return;
    case ID_WM_CLEAR:
        ClearRadio();
        return;
    case ID_WM_CSV:
        SaveRadioCsv();
        return;
    }
    if (id >= IDM_LANG0 && id <= IDM_LANG0 + 2) {
        static const wchar_t* l[] = { L"auto", L"de", L"en" };
        g_set.lang = l[id - IDM_LANG0];
        ResolveLanguage();
        RebuildMenu();
        UpdateTexts();
        UpdatePortStatus();
        SetStatus(0, TR("Bereit", "Ready"));
        UpdatePreview();
        return;
    }
    if (id >= IDM_THEME0 && id <= IDM_THEME0 + 2) {
        g_set.theme = (ThemeMode)(id - IDM_THEME0);
        ThemeSetMode(g_set.theme);
        ThemeApply(g_wnd);
        RebuildMenu();
        InvalidateRect(g_wnd, nullptr, TRUE);
        return;
    }
    (void)ctl;
}

LRESULT OnNotify(NMHDR* nh)
{
    if (nh->hwndFrom == u.nav && nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = (NMLISTVIEW*)nh;
        if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED) && lv->iItem >= 0 && lv->iItem < PgCount)
            ShowPage(kNavOrder[lv->iItem]);
    } else if (nh->hwndFrom == u.nav && (nh->code == NM_CLICK || nh->code == NM_DBLCLK)) {
        // Klick ins Leere: Auswahl behalten
        if (ListView_GetNextItem(u.nav, -1, LVNI_SELECTED) < 0)
            ListView_SetItemState(u.nav, NavRow(g_page), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    } else if (nh->hwndFrom == u.nav && nh->code == NM_CUSTOMDRAW) {
        // aktuelle Seite deutlich hervorheben, auch ohne Fokus und im Dunkelmodus
        NMLVCUSTOMDRAW* cd = (NMLVCUSTOMDRAW*)nh;
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && (int)cd->nmcd.dwItemSpec == NavRow(g_page)) {
            cd->nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS | CDIS_HOT);
            cd->clrTextBk = IsDark() ? RGB(52, 82, 112) : RGB(204, 228, 247);
            cd->clrText = IsDark() ? RGB(255, 255, 255) : RGB(0, 0, 0);
        }
        return CDRF_DODEFAULT;
    } else if (nh->hwndFrom == u.scList && nh->code == NM_DBLCLK) {
        UseFound();
    } else if (nh->hwndFrom == u.mtList && nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = (NMLISTVIEW*)nh;
        if ((lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED)) ShowMeterFields();
    } else if (nh->hwndFrom == u.mtList && nh->code == NM_DBLCLK) {
        UseMeter();
    } else if (nh->hwndFrom == u.mtList && nh->code == LVN_KEYDOWN) {
        if (((NMLVKEYDOWN*)nh)->wVKey == VK_DELETE) RemoveMeters();
    } else if (nh->hwndFrom == u.drList && nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = (NMLISTVIEW*)nh;
        if ((lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED)) ShowAdapterDetails();
    } else if (nh->hwndFrom == u.drList && nh->code == NM_DBLCLK) {
        UseAdapterPort();
    } else if (nh->hwndFrom == u.dgList && nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = (NMLISTVIEW*)nh;
        if ((lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED)) ShowFinding();
    } else if (nh->hwndFrom == u.dgList && nh->code == NM_DBLCLK) {
        if (IsWindowEnabled(u.dgFix)) DiagFix();
    } else if (nh->hwndFrom == u.dgList && nh->code == NM_CUSTOMDRAW) {
        // Bewertung farbig: OK gruen, Achtung orange, Fehler rot
        NMLVCUSTOMDRAW* cd = (NMLVCUSTOMDRAW*)nh;
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && cd->nmcd.dwItemSpec < g_findings.size()) {
            const bool dark = IsDark();
            switch (g_findings[cd->nmcd.dwItemSpec].level) {
            case diag::Level::Ok: cd->clrText = dark ? RGB(120, 210, 120) : RGB(0, 120, 0); break;
            case diag::Level::Warn: cd->clrText = dark ? RGB(240, 190, 90) : RGB(165, 90, 0); break;
            case diag::Level::Error: cd->clrText = dark ? RGB(255, 125, 115) : RGB(190, 0, 0); break;
            default: break;
            }
        }
        return CDRF_DODEFAULT;
    } else if (nh->hwndFrom == u.gwList && nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = (NMLISTVIEW*)nh;
        if ((lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED)) ShowGatewayFields();
    } else if (nh->hwndFrom == u.gwList && nh->code == NM_DBLCLK) {
        UseGateway();
    } else if (nh->hwndFrom == u.gwList && nh->code == LVN_KEYDOWN) {
        if (((NMLVKEYDOWN*)nh)->wVKey == VK_DELETE) RemoveGateway();
    } else if (nh->hwndFrom == u.wmList && nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = (NMLISTVIEW*)nh;
        if ((lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED)) ShowRadioMeter(true);
    } else if (nh->hwndFrom == u.wmList && nh->code == NM_CUSTOMDRAW) {
        // Verschluesselung farbig: Schluessel fehlt orange, falsch oder nicht unterstuetzt rot
        NMLVCUSTOMDRAW* cd = (NMLVCUSTOMDRAW*)nh;
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && cd->nmcd.dwItemSpec < g_rm.size()) {
            const bool dark = IsDark();
            switch (g_rm[cd->nmcd.dwItemSpec].info.crypt) {
            case wmbus::Crypt::NoKey: cd->clrText = dark ? RGB(240, 190, 90) : RGB(165, 90, 0); break;
            case wmbus::Crypt::WrongKey:
            case wmbus::Crypt::Unsupported: cd->clrText = dark ? RGB(255, 125, 115) : RGB(190, 0, 0); break;
            default: break;
            }
        }
        return CDRF_DODEFAULT;
    } else if (nh->hwndFrom == u.tip && nh->code == TTN_GETDISPINFOW) {
        NMTTDISPINFOW* di = (NMTTDISPINFOW*)nh;
        static std::wstring buf;
        auto* fn = (std::function<std::wstring()>*)GetPropW((HWND)nh->idFrom, L"MBCB.Tip");
        buf = fn ? (*fn)() : L"";
        di->lpszText = (LPWSTR)buf.c_str();
    }
    return 0;
}

// Fensterlage und Einstellungen in die INI (beim Beenden und wenn Windows beendet wird)
void SaveAllSettings()
{
    WINDOWPLACEMENT wpl{ sizeof wpl };
    if (GetWindowPlacement(g_wnd, &wpl)) {
        const RECT r = wpl.rcNormalPosition;
        g_set.x = r.left;
        g_set.y = r.top;
        g_set.w = r.right - r.left;
        g_set.h = r.bottom - r.top;
        g_set.maximized = wpl.showCmd == SW_SHOWMAXIMIZED;
    }
    CollectSettings();
    SaveSettings();
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT tr = 0;
    if (ThemeWindowMessage(h, msg, wp, lp, &tr)) return tr;
    switch (msg) {
    case WM_CREATE:
        g_wnd = h;
        g_dpi = DpiForWindow(h);
        CreateFonts();
        CreateControls();
        SetMenu(h, BuildMenu());
        InitValues();
        UpdateTexts();
        ShowPage(g_page);
        Layout();
        UpdatePortStatus();
        SetStatus(0, TR("Bereit", "Ready"));
        ThemeApply(h);
        AnnounceMissingDrivers();
        PostMessageW(h, WM_APP_OPENPORT, 0, 0);
        return 0;
    case WM_DEVICECHANGE:
        // Geraet angesteckt, entfernt oder Treiber geaendert: kurz sammeln, dann neu einlesen
        if (wp == DBT_DEVNODES_CHANGED || wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) SetTimer(h, TIMER_DEVCHANGE, 1200, nullptr);
        return TRUE;
    case WM_TIMER:
        if (wp == TIMER_DEVCHANGE) {
            KillTimer(h, TIMER_DEVCHANGE);
            OnDevicesChanged();
            return 0;
        }
        if (wp == TIMER_CYCLE) {
            CycleTick();
            return 0;
        }
        break;
    case WM_APP_DRVDONE:
        OnDriverDone();
        return 0;
    case WM_APP_OPENPORT:
        OpenPortEarly();
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) Layout();
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mi = (MINMAXINFO*)lp;
        mi->ptMinTrackSize = { S(1000), S(700) };
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == u.log || (HWND)lp == u.rcPrev) {          // Protokoll hell wie ein Eingabefeld
            SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
            SetTextColor((HDC)wp, GetSysColor(COLOR_WINDOWTEXT));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_COMMAND:
        OnCommand(LOWORD(wp), HIWORD(wp), (HWND)lp);
        return 0;
    case WM_NOTIFY:
        return OnNotify((NMHDR*)lp);
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp);
        RECT* r = (RECT*)lp;
        CreateFonts();
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        if (ThemeUpdate()) ThemeApply(h);
        InvalidateRect(h, nullptr, TRUE);
        break;
    case WM_APP_LOG: {
        std::unique_ptr<LogMsg> m((LogMsg*)lp);
        AppendLog(m->kind, m->text, m->stamp);
        return 0;
    }
    case WM_APP_READ: {
        std::unique_ptr<std::vector<mbus::Telegram>> t((std::vector<mbus::Telegram>*)lp);
        g_tele = std::move(*t);
        FillRecords();
        return 0;
    }
    case WM_APP_FOUND: {
        std::unique_ptr<mbus::Found> f((mbus::Found*)lp);
        g_found.push_back(*f);
        AddFoundRow(*f);
        std::wstring line = Fmt(TR("Gefunden: Primäradresse %u", "Found: primary address %u"), f->primary);
        if (f->haveSec || f->viaSecondary) line += L", " + f->sec.Text();
        if (!f->note.empty()) line += L" – " + f->note;
        LogUi(mbus::LogKind::Info, line);
        return 0;
    }
    case WM_APP_PROGRESS: {
        std::unique_ptr<std::wstring> s((std::wstring*)lp);
        int pos = LOWORD(wp), max = HIWORD(wp);
        if (g_thread && !g_cancel && !s->empty()) {
            if (g_progressKind == ProgMeters)
                SetStatus(0, Fmt(TR("Ablesung: Zähler %d von %d – %s", "Reading: meter %d of %d – %s"), pos + 1, max, s->c_str()));
            else if (g_progressKind == ProgBaud)
                SetStatus(0, Fmt(TR("Baudrate suchen: %s …", "Searching baud rate: %s …"), s->c_str()));
            else if (g_progressKind == ProgDiag)
                SetStatus(0, TR("Fehlersuche: ", "Troubleshooting: ") + *s + L" …");
            else
                SetStatus(0, Fmt(TR("Suche: %s – %d %%, %u gefunden", "Scanning: %s – %d %%, %u found"), s->c_str(), max ? pos * 100 / max : 0,
                                 (unsigned)g_found.size()));
        }
        return 0;
    }
    case WM_APP_METER: {
        std::unique_ptr<MeterDone> d((MeterDone*)lp);
        OnMeterDone(*d);
        return 0;
    }
    case WM_APP_FINDING: {
        std::unique_ptr<diag::Finding> f((diag::Finding*)lp);
        AddFinding(*f, false);
        return 0;
    }
    case WM_APP_GWTEST: {
        std::unique_ptr<GwTest> t((GwTest*)lp);
        OnGatewayTested(*t);
        return 0;
    }
    case WM_APP_RADIO: {
        std::unique_ptr<RadioMsg> m((RadioMsg*)lp);
        OnRadioMsg(*m);
        return 0;
    }
    case WM_APP_DONE: {
        if (g_thread) {
            WaitForSingleObject(g_thread, INFINITE);
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        std::unique_ptr<Job> j = std::move(g_job);
        SetRunning(false);
        UpdatePortStatus();
        if (j && j->result == Result::PortError) FailPendingMeters(j->openError);
        ClearMeterPending();
        if (std::exchange(g_devicesChanged, false)) SetTimer(h, TIMER_DEVCHANGE, 100, nullptr);
        auto onDone = [&j] {
            if (j && j->onDone) std::exchange(j->onDone, nullptr)(j->result);
        };
        if (g_closing) {
            onDone();
            DestroyWindow(h);
            return 0;
        }
        if (!j) return 0;
        struct AtEnd {
            std::function<void()> f;
            ~AtEnd() { f(); }
        } atEnd{ onDone };                           // auch bei den fruehen Ausstiegen unten
        std::wstring res = mbus::ResultText(j->result, g_de);
        if (j->result == Result::Ok && j->title == TR("Bus durchsuchen", "Scan bus"))
            res = Fmt(TR("fertig, %u gefunden", "finished, %u found"), (unsigned)g_found.size());
        if (j->result == Result::Ok && j->diag) res = TR("fertig", "finished");
        if (j->result == Result::NoReply && j->title == TR("Baudrate suchen", "Search baud rate"))
            res = TR("keine Antwort mit 300 bis 38400 Baud", "no reply at 300 to 38400 baud");
        if (j->blind) res = TR("gesendet, nicht bestätigt", "sent, not confirmed");         // Rundruf oder ohne Antwort gesendet
        const std::wstring why = j->result == Result::Ok ? std::wstring() : !j->openError.empty() ? FirstLine(j->openError) : j->why;
        SetStatus(0, j->title + L": " + res + (why.empty() ? L"" : L" – " + why));
        LogUi(j->result == Result::Ok && !j->blind ? mbus::LogKind::Info : mbus::LogKind::Warn, j->title + L": " + res);     // der Grund steht schon im Protokoll
        if (!j->openError.empty()) LogUi(mbus::LogKind::Error, j->openError);
        // Erst alles nachfuehren, dann melden: Solange eine Meldung offen ist, kann der Dauerbetrieb schon die naechste Ablesung beginnen
        if (j->result != Result::Ok) onDone();
        if (!j->openError.empty()) {
            if (j->quiet) return 0;
            g_com = port::Enumerate();
            std::wstring s = Fmt(TR("Der Anschluss %s lässt sich nicht öffnen:\n\n%s", "The port %s cannot be opened:\n\n%s"), j->port.c_str(), j->openError.c_str());
            if (PortMissing(j->port))
                s += TR("\n\nWindows meldet ihn nicht mehr. Bitte den Adapter anstecken oder oben einen anderen Anschluss wählen.",
                        "\n\nWindows no longer reports it. Please plug in the adapter or choose another port above.");
            else if (!port::IsNetwork(j->port))
                s += TR("\n\nIst er von einem anderen Programm belegt?", "\n\nIs it in use by another program?");
            MsgBox(s, MB_OK | MB_ICONERROR);
            return 0;
        }
        // Ob nur ein Zaehler gemeint ist, liess sich nicht feststellen. Wer die Anlage kennt, weiss es: nachfragen und mit der Zusage wiederholen
        if (j->doubt && j->again) {
            if (MsgBox(j->title + L": " + res + L"\n\n" + why + TR("\n\nTrotzdem senden?", "\n\nSend anyway?"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)
                j->again(j->doubt);
            return 0;
        }
        // Warum ein Zaehler nicht geaendert wurde, soll niemand im Protokoll suchen muessen (die Fehlersuche zeigt es in ihrer Liste)
        if (!why.empty() && (j->write || j->result == Result::Refused) && !j->quiet && !j->diag)
            MsgBox(j->title + L": " + res + L"\n\n" + why, MB_OK | MB_ICONWARNING);
        if (j->result == Result::Ok) {
            if (j->onOk) j->onOk();
            if (j->readAfter && g_set.autoRead) StartRead();
        }
        return 0;
    }
    case WM_ENDSESSION:
        // Windows wird beendet: WM_DESTROY kommt nicht mehr, und auf das Ende der laufenden Ablesung wartet niemand. Wartende Zeilen
        // und die schon gelesenen Zaehler jetzt sichern.
        if (wp) {
            QueueHistoryRows();
            StopCycle(false);
            FinishHistoryPending(false);
            if (g_metersDirty) SaveMeters();
            SaveAllSettings();
        }
        return 0;
    case WM_CLOSE:
        if (g_metersDirty && !SaveMeters() &&
            MsgBox(Fmt(TR("Die Zählerliste ließ sich nicht speichern:\n%s\n\nTrotzdem beenden? Die letzten Änderungen der Liste sind dann verloren.",
                          "The meter list could not be saved:\n%s\n\nClose anyway? The latest changes to the list are then lost."), MetersPath().c_str()),
                   MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return 0;
        if (g_cyc.on) {
            if (MsgBox(Fmt(TR("Das zyklische Auslesen läuft (%d Ablesungen bisher). Beenden und MBusConfBox schließen?",
                              "Cyclic reading is running (%d readings so far). Stop it and close MBusConfBox?"),
                           g_cyc.runs),
                       MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            StopCycle(true);
        }
        if (g_thread) {
            g_closing = true;
            g_cancel = true;
            return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: {
        SaveAllSettings();
        if (!g_cyc.pending.empty()) FinishHistoryPending(false);
        if (g_dev) g_dev->Close();
        if (g_radio) {
            // Funkempfang beenden: hoechstens 3 s warten, sonst den Auftrag dem Thread ueberlassen
            g_radio->stop = true;
            if (g_radioThread && WaitForSingleObject(g_radioThread, 3000) == WAIT_OBJECT_0) {
                CloseHandle(g_radioThread);
                g_radioThread = nullptr;
                g_radio.reset();
            } else {
                (void)g_radio.release();
            }
        }
        if (g_drvThread) (void)g_drvJob.release();      // Suche/Installation laeuft noch: Auftrag nicht freigeben
        for (const Ctl& c : g_ctl)
            if (auto* fn = (std::function<std::wstring()>*)RemovePropW(c.h, L"MBCB.Tip")) delete fn;
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    g_inst = inst;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    {
        // "--install-driver": nur Treiber ueber Windows Update installieren (mit Administratorrechten gestartet)
        int argc = 0;
        wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv && drivers::IsInstallCommand(argc, argv)) {
            int rc = drivers::RunInstallCommand(argc, argv);
            LocalFree(argv);
            return rc;
        }
        // "--adapter-power": nur den Energiespar-Schalter eines Adapters setzen (mit Administratorrechten gestartet)
        if (argv && drivers::IsPowerCommand(argc, argv)) {
            int rc = drivers::RunPowerCommand(argc, argv);
            LocalFree(argv);
            return rc;
        }
        if (argv) LocalFree(argv);
    }
    // COM fuer WMI (Energiespar-Schalter lesen) und die Dateiauswahl
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{ sizeof icc, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES };
    InitCommonControlsEx(&icc);

    LoadSettings();
    ResolveLanguage();
    wchar_t env[16];
    if (GetEnvironmentVariableW(L"MBCB_THEME", env, _countof(env))) g_set.theme = ParseThemeMode(env);     // nur fuer Tests
    if (GetEnvironmentVariableW(L"MBCB_PAGE", env, _countof(env))) g_set.page = std::clamp(_wtoi(env), 0, PgCount - 1);
    g_page = g_set.page;
    ThemeInit(g_set.theme);

    WNDCLASSEXW wc{ sizeof wc };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = L"MBusConfBoxMainWnd";
    RegisterClassExW(&wc);

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = CW_USEDEFAULT, hgt = CW_USEDEFAULT;
    if (g_set.x != INT_MIN && g_set.w > 200 && g_set.h > 200) {
        POINT pt{ g_set.x + 40, g_set.y + 20 };
        if (MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) {
            x = g_set.x;
            y = g_set.y;
            w = g_set.w;
            hgt = g_set.h;
        }
    }
    HWND wnd = CreateWindowExW(0, wc.lpszClassName, APP_NAME, WS_OVERLAPPEDWINDOW, x, y, w, hgt, nullptr, nullptr, inst, nullptr);
    if (!wnd) return 1;
    if (w == CW_USEDEFAULT) {
        UINT dpi = DpiForWindow(wnd);
        SetWindowPos(wnd, nullptr, 0, 0, MulDiv(1180, dpi, 96), MulDiv(800, dpi, 96), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    ACCEL acc[] = { { FVIRTKEY, VK_F5, IDM_READ }, { FVIRTKEY | FCONTROL, 'S', IDM_CSV } };
    HACCEL accel = CreateAcceleratorTableW(acc, _countof(acc));
    ShowWindow(wnd, g_set.maximized ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(wnd);
    SetFocus(u.addr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (TranslateAcceleratorW(wnd, accel, &m)) continue;
        if (m.message == WM_KEYDOWN && m.wParam == VK_RETURN && m.hwnd == u.addr) {
            OnCommand(ID_READ, 0, nullptr);
            continue;
        }
        if (m.message == WM_KEYDOWN && m.wParam == VK_RETURN && (m.hwnd == u.mtList || m.hwnd == u.scList || m.hwnd == u.gwList)) {   // Enter = Doppelklick
            if (m.hwnd == u.mtList) UseMeter();
            else if (m.hwnd == u.gwList) UseGateway();
            else UseFound();
            continue;
        }
        if (IsDialogMessageW(wnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
