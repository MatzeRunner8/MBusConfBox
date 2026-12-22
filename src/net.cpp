// MBusConfBox - Netzwerk-Gateways: M-Bus-Pegelwandler mit Netzwerkanschluss
//
// Zwei Betriebsarten:
//   tcp://host:port      transparenter TCP-Server: jedes Byte geht unveraendert auf den Bus. Baudrate
//                        und Paritaet (8E1) stellt man im Gateway ein.
//   rfc2217://host:port  Telnet mit COM-Port-Steuerung (RFC 2217): MBusConfBox stellt Baudrate, Paritaet
//                        und die Leitungen DTR/RTS selbst ein und erfaehrt Paritaets-/Rahmenfehler.
// Dazu die Gegenstelle (Bridge), die einen Anschluss als Gateway anbietet: fuer den Selbsttest.
#include <winsock2.h>
#include <ws2tcpip.h>
#include "port.h"
#include <algorithm>
#include <cwchar>
#include <mutex>
#include <utility>

namespace port {

namespace {

bool g_netDe = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;   // Sprache der Fehlertexte

enum : uint8_t {
    IAC = 255, DONT = 254, DO = 253, WONT = 252, WILL = 251, SB = 250, SE = 240,
    OPT_BINARY = 0, OPT_SGA = 3, OPT_COMPORT = 44,
    CP_SET_BAUDRATE = 1, CP_SET_DATASIZE = 2, CP_SET_PARITY = 3, CP_SET_STOPSIZE = 4, CP_SET_CONTROL = 5,
    CP_NOTIFY_LINESTATE = 6, CP_SET_LINESTATE_MASK = 10, CP_PURGE_DATA = 12, CP_SERVER = 100,
};

bool WinsockReady(std::wstring& err)
{
    static std::once_flag once;
    static int rc = 0;
    std::call_once(once, [] {
        WSADATA w;
        rc = WSAStartup(MAKEWORD(2, 2), &w);
    });
    if (rc) err = L"WSAStartup: " + std::to_wstring(rc);
    return rc == 0;
}

std::wstring SockError(int e)
{
    wchar_t* m = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, (DWORD)e, 0, (LPWSTR)&m, 0, nullptr);
    std::wstring s = m ? m : L"";
    if (m) LocalFree(m);
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ' || s.back() == L'.')) s.pop_back();
    return s + L" (" + std::to_wstring(e) + L")";
}

void NoDelay(SOCKET s)
{
    BOOL one = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (const char*)&one, sizeof one);
}

bool SendAll(SOCKET s, const uint8_t* p, size_t n)
{
    while (n) {
        int k = send(s, (const char*)p, (int)std::min<size_t>(n, 65536), 0);
        if (k <= 0) return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

// 0 = nichts da, 1 = lesbar, -1 = Fehler
int WaitReadable(SOCKET s, DWORD ms)
{
    fd_set r;
    FD_ZERO(&r);
    FD_SET(s, &r);
    timeval tv{ (long)(ms / 1000), (long)((ms % 1000) * 1000) };
    int k = select(0, &r, nullptr, nullptr, &tv);
    return k < 0 ? -1 : k;
}

// Daten fuer Telnet: 0xFF verdoppeln
void Escape(const uint8_t* p, size_t n, std::vector<uint8_t>& out)
{
    for (size_t i = 0; i < n; ++i) {
        out.push_back(p[i]);
        if (p[i] == IAC) out.push_back(IAC);
    }
}

void PutSub(std::vector<uint8_t>& out, uint8_t cmd, const std::vector<uint8_t>& val)
{
    out.insert(out.end(), { IAC, SB, OPT_COMPORT, cmd });
    Escape(val.data(), val.size(), out);
    out.insert(out.end(), { IAC, SE });
}

std::vector<uint8_t> Be32(uint32_t v) { return { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; }

// Telnet-Empfang zerlegen: Nutzdaten, Optionen (WILL/WONT/DO/DONT) und Unterverhandlungen (SB ... SE)
class TelnetDecoder {
public:
    std::function<void(uint8_t cmd, uint8_t opt)> onOption;
    std::function<void(const std::vector<uint8_t>&)> onSub;

    void Feed(const uint8_t* b, size_t n, std::vector<uint8_t>& data)
    {
        for (size_t i = 0; i < n; ++i) {
            const uint8_t c = b[i];
            switch (st_) {
            case St::Data:
                if (c == IAC) st_ = St::Iac;
                else data.push_back(c);
                break;
            case St::Iac:
                if (c == IAC) {
                    data.push_back(IAC);
                    st_ = St::Data;
                } else if (c == SB) {
                    sb_.clear();
                    st_ = St::Sb;
                } else if (c >= WILL && c <= DONT) {
                    cmd_ = c;
                    st_ = St::Opt;
                } else {
                    st_ = St::Data;                     // NOP, GA, AYT ...: nichts zu tun
                }
                break;
            case St::Opt:
                if (onOption) onOption(cmd_, c);
                st_ = St::Data;
                break;
            case St::Sb:
                if (c == IAC) st_ = St::SbIac;
                else if (sb_.size() < 256) sb_.push_back(c);
                break;
            case St::SbIac:
                if (c == SE) {
                    if (onSub) onSub(sb_);
                    st_ = St::Data;
                } else if (c == IAC) {
                    if (sb_.size() < 256) sb_.push_back(IAC);
                    st_ = St::Sb;
                } else {
                    st_ = St::Data;
                }
                break;
            }
        }
    }

private:
    enum class St { Data, Iac, Opt, Sb, SbIac } st_ = St::Data;
    uint8_t cmd_ = 0;
    std::vector<uint8_t> sb_;
};

class Net : public Port {
public:
    explicit Net(NetAddress a) : a_(std::move(a)) {}
    ~Net() override { Close(); }

    bool Open(int baud, std::wstring& err) override
    {
        Close();
        if (!WinsockReady(err)) return false;
        ADDRINFOW hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        ADDRINFOW* res = nullptr;
        const std::wstring where = Where();
        int rc = GetAddrInfoW(a_.host.c_str(), std::to_wstring(a_.port).c_str(), &hints, &res);
        if (rc != 0) {
            err = where + L": " + SockError(rc);
            return false;
        }
        std::wstring last;
        const DWORD t0 = GetTickCount();
        for (ADDRINFOW* ai = res; ai && s_ == INVALID_SOCKET; ai = ai->ai_next) {
            SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (s == INVALID_SOCKET) {
                last = SockError(WSAGetLastError());
                continue;
            }
            u_long nb = 1;
            ioctlsocket(s, FIONBIO, &nb);
            bool ok = connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0;
            if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set w, e;
                FD_ZERO(&w);
                FD_SET(s, &w);
                FD_ZERO(&e);
                FD_SET(s, &e);
                timeval tv{ 4, 0 };
                int k = select(0, nullptr, &w, &e, &tv);
                int soerr = 0, len = sizeof soerr;
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &len);
                if (k == 0) last = SockError(WSAETIMEDOUT);
                else if (k < 0) last = SockError(WSAGetLastError());
                else if (soerr) last = SockError(soerr);
                else ok = FD_ISSET(s, &w) != 0;
            } else if (!ok) {
                last = SockError(WSAGetLastError());
            }
            if (!ok) {
                closesocket(s);
                continue;
            }
            nb = 0;
            ioctlsocket(s, FIONBIO, &nb);
            NoDelay(s);
            s_ = s;
        }
        FreeAddrInfoW(res);
        if (s_ == INVALID_SOCKET) {
            err = where + L": " + last;
            return false;
        }
        connectMs_ = GetTickCount() - t0;
        closed_ = false;
        rx_.clear();
        flags_ = 0;
        baud_ = baud;
        parity_ = Parity::Even;
        sentBaud_ = 0;
        sentDtr_ = sentRts_ = -1;
        silent_ = false;
        note_.clear();
        if (a_.rfc2217 && !Negotiate(err)) {
            Close();
            return false;
        }
        if (!Configure(baud, Parity::Even, err)) {
            Close();
            return false;
        }
        Purge();
        return true;
    }

    void Close() override
    {
        if (s_ != INVALID_SOCKET) {
            shutdown(s_, SD_BOTH);
            closesocket(s_);
            s_ = INVALID_SOCKET;
        }
        rx_.clear();
        dec_ = TelnetDecoder{};
        comport_ = false;
    }

    bool IsOpen() const override { return s_ != INVALID_SOCKET && !closed_; }
    bool IsNetwork() const override { return true; }
    bool FixedSettings() const override { return !a_.rfc2217; }
    int Baud() const override { return baud_; }

    bool Configure(int baud, Parity p, std::wstring& err) override
    {
        if (!a_.rfc2217 || s_ == INVALID_SOCKET) {             // transparent: stellt das Gateway selbst
            baud_ = baud;
            parity_ = p;
            return true;
        }
        if (baud == sentBaud_ && p == sentParity_) return true;
        std::vector<uint8_t> out;
        PutSub(out, CP_SET_BAUDRATE, Be32((uint32_t)baud));
        PutSub(out, CP_SET_DATASIZE, { 8 });
        PutSub(out, CP_SET_PARITY, { (uint8_t)(p == Parity::Even ? 3 : 1) });
        PutSub(out, CP_SET_STOPSIZE, { 1 });
        ackBaud_ = 0;
        ackParity_ = -1;
        sentBaud_ = 0;                                         // gilt erst mit der Bestaetigung
        // Das Gateway antwortet mit den Werten, die jetzt wirklich gelten. Bleibt das einmal aus, nicht jedes Mal so lange warten.
        const bool sent = SendRaw(out), acked = sent && WaitAck(silent_ ? 200 : 1500);
        if (!sent || closed_) {
            closed_ = true;
            err = Where() + TR(L": Verbindung unterbrochen", L": connection lost");
            return false;
        }
        const std::wstring want = std::to_wstring(baud);
        if (acked && (ackBaud_ > (uint32_t)baud + (uint32_t)baud / 30 || ackBaud_ + (uint32_t)baud / 30 < (uint32_t)baud)) {
            const std::wstring is = std::to_wstring(ackBaud_);
            baud_ = (int)std::min<uint32_t>(ackBaud_, 1000000);        // so steht das Gateway jetzt
            err = Where() + (g_netDe ? L": Das Gateway meldet " + is + L" Baud, verlangt waren " + want + L" Baud. Ob es " + want +
                                           L" Baud kann, steht in seinem Datenblatt."
                                     : L": The gateway reports " + is + L" baud, " + want + L" baud were requested. Whether it supports " + want +
                                           L" baud is in its data sheet.");
            return false;
        }
        const uint8_t wantParity = p == Parity::Even ? 3 : 1;
        if (!acked && !silent_)
            note_ = Where() + (g_netDe ? L": Das Gateway hat die Umstellung auf " + want + L" Baud nicht bestätigt. Ob sie gilt, zeigt erst die Antwort eines Zählers."
                                       : L": The gateway has not confirmed the change to " + want + L" baud. Only a reply from a meter shows whether it applies.");
        else if (acked && ackParity_ >= 0 && ackParity_ != wantParity)
            note_ = Where() + (g_netDe ? L": Das Gateway meldet eine andere Parität (" + ParityName(ackParity_) + L") als verlangt (" + ParityName(wantParity) + L")."
                                       : L": The gateway reports a different parity (" + ParityName(ackParity_) + L") than requested (" + ParityName(wantParity) + L").");
        silent_ = !acked;
        baud_ = baud;
        parity_ = p;
        sentBaud_ = baud;
        sentParity_ = p;
        return true;
    }
    std::wstring TakeNote() override { return std::exchange(note_, std::wstring()); }

    bool Write(const uint8_t* p, size_t n, std::wstring& err) override
    {
        if (!IsOpen()) {
            err = Where() + TR(L": nicht verbunden", L": not connected");
            return false;
        }
        bool ok;
        if (a_.rfc2217) {
            std::vector<uint8_t> out;
            Escape(p, n, out);
            ok = SendRaw(out);
        } else {
            ok = SendAll(s_, p, n);
        }
        if (!ok) {
            closed_ = true;
            err = Where() + L": " + SockError(WSAGetLastError());
        }
        return ok;
    }

    int Read(uint8_t* p, size_t n, DWORD timeoutMs) override
    {
        if (s_ == INVALID_SOCKET) return -1;
        const DWORD start = GetTickCount();
        for (;;) {
            if (!rx_.empty()) {
                size_t k = std::min(n, rx_.size());
                std::copy(rx_.begin(), rx_.begin() + k, p);
                rx_.erase(rx_.begin(), rx_.begin() + k);
                return (int)k;
            }
            if (closed_) return -1;
            DWORD el = GetTickCount() - start;
            if (el >= timeoutMs) return 0;
            if (!Pump(timeoutMs - el) && rx_.empty()) return -1;
        }
    }

    void Purge() override
    {
        // was schon unterwegs ist, verwerfen (Telnet-Befehle darin trotzdem auswerten)
        for (int i = 0; i < 64 && s_ != INVALID_SOCKET && !closed_ && WaitReadable(s_, 0) > 0; ++i)
            if (!Pump(0)) break;
        rx_.clear();
        flags_ = 0;
    }

    void SetLines(bool dtr, bool rts) override
    {
        if (!a_.rfc2217 || s_ == INVALID_SOCKET || closed_) return;
        std::vector<uint8_t> out;
        if (sentDtr_ != (int)dtr) PutSub(out, CP_SET_CONTROL, { (uint8_t)(dtr ? 8 : 9) });
        if (sentRts_ != (int)rts) PutSub(out, CP_SET_CONTROL, { (uint8_t)(rts ? 11 : 12) });
        if (out.empty() || !SendRaw(out)) return;
        sentDtr_ = dtr;
        sentRts_ = rts;
    }

    DWORD TakeErrorFlags() override { return std::exchange(flags_, 0); }
    bool Alive() override { return IsOpen(); }

    // fuer TestNetwork
    DWORD ConnectMs() const { return connectMs_; }
    uint32_t AckBaud() const { return ackBaud_; }             // zuletzt bestaetigte Baudrate, 0 = keine Bestaetigung

private:
    // Bestaetigung der Baudrate abwarten; die der Paritaet folgt unmittelbar darauf
    bool WaitAck(DWORD ms)
    {
        const DWORD start = GetTickCount();
        for (DWORD el = 0; (!ackBaud_ || ackParity_ < 0) && !closed_ && el < ms; el = GetTickCount() - start)
            if (!Pump(ackBaud_ ? std::min<DWORD>(ms - el, 50) : ms - el) || (ackBaud_ && GetTickCount() - start > 300 && ackParity_ < 0)) break;
        return ackBaud_ != 0;
    }
    static std::wstring ParityName(int v)
    {
        static const wchar_t* de[] = { L"keine", L"ungerade", L"gerade", L"Mark", L"Space" };
        static const wchar_t* en[] = { L"none", L"odd", L"even", L"mark", L"space" };
        return v >= 1 && v <= 5 ? (g_netDe ? de : en)[v - 1] : std::to_wstring(v);
    }
    static const wchar_t* TR(const wchar_t* d, const wchar_t* e) { return g_netDe ? d : e; }
    std::wstring Where() const { return a_.host + L":" + std::to_wstring(a_.port); }

    bool SendRaw(const std::vector<uint8_t>& b) { return s_ != INVALID_SOCKET && SendAll(s_, b.data(), b.size()); }

    // wartet hoechstens ms auf Daten und verarbeitet, was ankommt; false = Verbindung weg
    bool Pump(DWORD ms)
    {
        int w = WaitReadable(s_, ms);
        if (w < 0) {
            closed_ = true;
            return false;
        }
        if (w == 0) return true;
        uint8_t buf[4096];
        int k = recv(s_, (char*)buf, sizeof buf, 0);
        if (k <= 0) {
            closed_ = true;
            return false;
        }
        if (!a_.rfc2217) {
            rx_.insert(rx_.end(), buf, buf + k);
            return true;
        }
        if (!dec_.onOption) {
            dec_.onOption = [this](uint8_t cmd, uint8_t opt) { OnOption(cmd, opt); };
            dec_.onSub = [this](const std::vector<uint8_t>& sb) { OnSub(sb); };
        }
        dec_.Feed(buf, (size_t)k, rx_);
        return true;
    }

    void OnOption(uint8_t cmd, uint8_t opt)
    {
        const bool ours = opt == OPT_BINARY || opt == OPT_SGA || opt == OPT_COMPORT;
        if (cmd == DO) {
            if (opt == OPT_COMPORT) comport_ = true;
            if (!ours) SendRaw({ IAC, WONT, opt });
        } else if (cmd == WILL) {
            if (opt != OPT_BINARY && opt != OPT_SGA) SendRaw({ IAC, DONT, opt });
        } else if (cmd == DONT && opt == OPT_COMPORT) {
            refused_ = true;
        }
    }

    void OnSub(const std::vector<uint8_t>& sb)
    {
        if (sb.size() < 2 || sb[0] != OPT_COMPORT) return;
        const uint8_t code = sb[1];
        if (code == CP_SERVER + CP_SET_BAUDRATE && sb.size() >= 6)
            ackBaud_ = (uint32_t)sb[2] << 24 | (uint32_t)sb[3] << 16 | (uint32_t)sb[4] << 8 | sb[5];
        if (code == CP_SERVER + CP_SET_PARITY && sb.size() >= 3) ackParity_ = sb[2];
        if (code == CP_SERVER + CP_NOTIFY_LINESTATE && sb.size() >= 3) {
            const uint8_t ls = sb[2];
            if (ls & 0x02) flags_ |= CE_OVERRUN;
            if (ls & 0x04) flags_ |= CE_RXPARITY;
            if (ls & 0x08) flags_ |= CE_FRAME;
            if (ls & 0x10) flags_ |= CE_BREAK;
        }
    }

    bool Negotiate(std::wstring& err)
    {
        comport_ = refused_ = false;
        ackBaud_ = 0;
        ackParity_ = -1;
        if (!SendRaw({ IAC, WILL, OPT_COMPORT, IAC, WILL, OPT_BINARY, IAC, DO, OPT_BINARY, IAC, WILL, OPT_SGA, IAC, DO, OPT_SGA })) {
            err = Where() + L": " + SockError(WSAGetLastError());
            return false;
        }
        const DWORD start = GetTickCount();
        while (!comport_ && !refused_ && !closed_ && GetTickCount() - start < 2500) Pump(100);
        if (!comport_) {
            err = Where() + TR(L": Das Gateway beherrscht RFC 2217 nicht (keine Zusage für die COM-Port-Steuerung). "
                               L"Betriebsart „transparent“ wählen und Baudrate und Parität im Gateway einstellen.",
                               L": The gateway does not support RFC 2217 (no consent to COM port control). "
                               L"Choose mode “transparent” and set baud rate and parity in the gateway.");
            return false;
        }
        std::vector<uint8_t> out;
        PutSub(out, CP_SET_CONTROL, { 1 });                              // keine Flusssteuerung
        PutSub(out, CP_SET_LINESTATE_MASK, { 0x1E });                    // Ueberlauf, Paritaet, Rahmen, Break melden
        return SendRaw(out);
    }

    NetAddress a_;
    SOCKET s_ = INVALID_SOCKET;
    bool closed_ = true, comport_ = false, refused_ = false, silent_ = false;    // silent_: bestaetigt Einstellungen nicht
    std::vector<uint8_t> rx_;
    TelnetDecoder dec_;
    DWORD flags_ = 0, connectMs_ = 0;
    int baud_ = 2400, sentBaud_ = 0, sentDtr_ = -1, sentRts_ = -1;
    Parity parity_ = Parity::Even, sentParity_ = Parity::Even;
    uint32_t ackBaud_ = 0;
    int ackParity_ = -1;
    std::wstring note_;
};

} // namespace

void SetLanguage(bool de) { g_netDe = de; }

bool ParseNetworkName(const std::wstring& name, NetAddress& a)
{
    std::wstring s = name;
    bool rfc;
    if (_wcsnicmp(s.c_str(), L"tcp://", 6) == 0) {
        rfc = false;
        s = s.substr(6);
    } else if (_wcsnicmp(s.c_str(), L"rfc2217://", 10) == 0) {
        rfc = true;
        s = s.substr(10);
    } else {
        return false;
    }
    while (!s.empty() && s.back() == L'/') s.pop_back();
    size_t colon = s.rfind(L':');
    if (colon == std::wstring::npos || colon == 0 || colon + 1 >= s.size()) return false;
    std::wstring host = s.substr(0, colon), p = s.substr(colon + 1);
    if (host.size() > 2 && host.front() == L'[' && host.back() == L']') host = host.substr(1, host.size() - 2);   // [IPv6]
    for (wchar_t c : p)
        if (!iswdigit(c)) return false;
    int port = _wtoi(p.c_str());
    if (port < 1 || port > 65535 || host.empty()) return false;
    for (wchar_t c : host)
        if (c <= L' ' || c == L'/' || c == L'\\') return false;
    a.host = host;
    a.port = port;
    a.rfc2217 = rfc;
    return true;
}

std::wstring NetworkName(const NetAddress& a)
{
    std::wstring h = a.host.find(L':') != std::wstring::npos ? L"[" + a.host + L"]" : a.host;
    return (a.rfc2217 ? L"rfc2217://" : L"tcp://") + h + L":" + std::to_wstring(a.port);
}

std::unique_ptr<Port> CreateNetwork(const std::wstring& name)
{
    NetAddress a;
    if (!ParseNetworkName(name, a)) return nullptr;
    return std::make_unique<Net>(a);
}

std::unique_ptr<Port> Create(const std::wstring& name)
{
    if (IsSimulator(name)) return CreateSimulator();
    if (auto n = CreateNetwork(name)) return n;
    return CreateSerial(name);
}

NetTest TestNetwork(const std::wstring& name, int baud, std::wstring& text, bool de)
{
    NetAddress a;
    if (!ParseNetworkName(name, a)) {
        text = de ? L"Keine gültige Gateway-Adresse." : L"Not a valid gateway address.";
        return NetTest::Failed;
    }
    Net n(a);
    std::wstring err;
    if (!n.Open(baud, err)) {
        text = err;
        return NetTest::Failed;
    }
    const std::wstring ms = std::to_wstring(n.ConnectMs()), b = std::to_wstring(baud);
    NetTest r = NetTest::Ok;
    if (!a.rfc2217) {
        text = de ? L"Verbindung steht (Aufbau " + ms + L" ms). Transparent: Baudrate und Parität (8E1) stellt man im Gateway ein."
                  : L"Connected (set up in " + ms + L" ms). Transparent: baud rate and parity (8E1) are set in the gateway.";
    } else if (n.AckBaud()) {
        const std::wstring is = std::to_wstring(n.AckBaud());
        text = de ? L"Verbindung steht (Aufbau " + ms + L" ms). RFC 2217 ausgehandelt; das Gateway bestätigt " + is + L" Baud."
                  : L"Connected (set up in " + ms + L" ms). RFC 2217 negotiated; the gateway confirms " + is + L" baud.";
    } else {
        r = NetTest::Unconfirmed;
        text = de ? L"Baudrate nicht bestätigt. Die Verbindung steht (Aufbau " + ms + L" ms) und RFC 2217 ist ausgehandelt, auf die Umstellung auf " + b +
                        L" Baud kam aber keine Bestätigung. Ob sie gilt, zeigt das Auslesen eines Zählers mit bekannter Baudrate."
                  : L"Baud rate not confirmed. The connection is up (set up in " + ms + L" ms) and RFC 2217 is negotiated, but the change to " + b +
                        L" baud was not confirmed. Reading a meter with a known baud rate shows whether it applies.";
    }
    if (const std::wstring note = n.TakeNote(); !note.empty() && r == NetTest::Ok) text += L"\n" + note;
    n.Close();
    return r;
}

// ------------------------------------------------------------------ Gegenstelle (Gateway nachbilden)

Bridge::~Bridge() { Stop(); }

bool Bridge::Start(int tcpPort, bool rfc2217, bool any, std::function<std::unique_ptr<Port>()> make, std::wstring& err)
{
    Stop();
    if (!WinsockReady(err)) return false;
    SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (l == INVALID_SOCKET) {
        err = SockError(WSAGetLastError());
        return false;
    }
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)tcpPort);
    sa.sin_addr.s_addr = htonl(any ? INADDR_ANY : INADDR_LOOPBACK);
    if (bind(l, (sockaddr*)&sa, sizeof sa) != 0 || listen(l, 1) != 0) {
        err = SockError(WSAGetLastError());
        closesocket(l);
        return false;
    }
    int len = sizeof sa;
    getsockname(l, (sockaddr*)&sa, &len);
    port_ = ntohs(sa.sin_port);
    listen_ = (uintptr_t)l;
    rfc_ = rfc2217;
    make_ = std::move(make);
    stop_ = false;
    thread_ = CreateThread(nullptr, 0, Run, this, 0, nullptr);
    return thread_ != nullptr;
}

void Bridge::Stop()
{
    stop_ = true;
    if (thread_) {
        WaitForSingleObject(thread_, 5000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (listen_ != ~(uintptr_t)0) {
        closesocket((SOCKET)listen_);
        listen_ = ~(uintptr_t)0;
    }
}

DWORD WINAPI Bridge::Run(void* p)
{
    Bridge* b = (Bridge*)p;
    while (!b->stop_) {
        if (WaitReadable((SOCKET)b->listen_, 100) <= 0) continue;
        SOCKET s = accept((SOCKET)b->listen_, nullptr, nullptr);
        if (s == INVALID_SOCKET) continue;
        ++b->clients_;
        b->Serve((uintptr_t)s);
        closesocket(s);
    }
    return 0;
}

void Bridge::Serve(uintptr_t sock)
{
    SOCKET s = (SOCKET)sock;
    NoDelay(s);
    std::unique_ptr<Port> dev = make_();
    std::wstring err;
    int baud = 2400;
    Parity parity = Parity::Even;
    if (!dev || !dev->Open(baud, err)) return;
    TelnetDecoder dec;
    std::vector<uint8_t> replies;
    if (rfc_) {
        dec.onOption = [&](uint8_t cmd, uint8_t opt) {
            const bool ours = opt == OPT_BINARY || opt == OPT_SGA || opt == OPT_COMPORT;
            if (cmd == WILL) replies.insert(replies.end(), { IAC, (uint8_t)(ours ? DO : DONT), opt });
            if (cmd == DO) replies.insert(replies.end(), { IAC, (uint8_t)(ours && opt != OPT_COMPORT ? WILL : WONT), opt });
        };
        dec.onSub = [&](const std::vector<uint8_t>& sb) {
            if (sb.size() < 3 || sb[0] != OPT_COMPORT) return;
            std::vector<uint8_t> val(sb.begin() + 2, sb.end());
            std::wstring e;
            switch (sb[1]) {
            case CP_SET_BAUDRATE:
                if (val.size() >= 4) {
                    uint32_t v = (uint32_t)val[0] << 24 | (uint32_t)val[1] << 16 | (uint32_t)val[2] << 8 | val[3];
                    if (v) baud = onlyBaud_ ? (int)onlyBaud_ : (int)v;
                    dev->Configure(baud, parity, e);
                    val = Be32((uint32_t)baud);
                }
                break;
            case CP_SET_PARITY:
                if (val[0] == 1 || val[0] == 3) {
                    parity = val[0] == 3 ? Parity::Even : Parity::None;
                    dev->Configure(baud, parity, e);
                }
                val[0] = parity == Parity::Even ? 3 : 1;
                break;
            case CP_SET_CONTROL:
                if (val[0] == 8 || val[0] == 9 || val[0] == 11 || val[0] == 12) dev->SetLines(true, true);
                break;
            case CP_PURGE_DATA:
                dev->Purge();
                break;
            default:
                break;
            }
            if (!noAck_) PutSub(replies, (uint8_t)(CP_SERVER + sb[1]), val);
        };
    }
    uint8_t buf[2048];
    while (!stop_) {
        int w = WaitReadable(s, 2);
        if (w < 0) break;
        if (w > 0) {
            int k = recv(s, (char*)buf, sizeof buf, 0);
            if (k <= 0) break;
            std::vector<uint8_t> data;
            if (rfc_) dec.Feed(buf, (size_t)k, data);
            else data.assign(buf, buf + k);
            if (!replies.empty()) {
                if (!SendAll(s, replies.data(), replies.size())) break;
                replies.clear();
            }
            if (!data.empty() && !dev->Write(data.data(), data.size(), err)) break;
        }
        int n = dev->Read(buf, sizeof buf, 1);
        if (n < 0) break;
        std::vector<uint8_t> out;
        if (n > 0) {
            if (rfc_) Escape(buf, (size_t)n, out);
            else out.assign(buf, buf + n);
        }
        if (rfc_) {
            DWORD fl = dev->TakeErrorFlags();
            uint8_t ls = (uint8_t)(((fl & CE_OVERRUN) ? 0x02 : 0) | ((fl & CE_RXPARITY) ? 0x04 : 0) | ((fl & CE_FRAME) ? 0x08 : 0) |
                                   ((fl & CE_BREAK) ? 0x10 : 0));
            if (ls) PutSub(out, CP_SERVER + CP_NOTIFY_LINESTATE, { ls });
        }
        if (!out.empty() && !SendAll(s, out.data(), out.size())) break;
    }
    dev->Close();
}

} // namespace port
