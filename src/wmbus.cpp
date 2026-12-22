// MBusConfBox - Funk-M-Bus: Pruefsummen, Entschluesseln, Auswerten, Schluesselliste (siehe wmbus.h)
#include "wmbus.h"
#include "meters.h"
#include <algorithm>
#include <cstring>

namespace wmbus {

namespace {

#define TR(d, e) (de ? L##d : L##e)

uint32_t Le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool CrcOk(const uint8_t* p, size_t n, const uint8_t* crc)        // Pruefsumme steht MSB zuerst hinter den Daten
{
    uint16_t c = Crc16(p, n);
    return crc[0] == (uint8_t)(c >> 8) && crc[1] == (uint8_t)c;
}

void PutCrc(Bytes& out, const uint8_t* p, size_t n)
{
    uint16_t c = Crc16(p, n);
    out.push_back((uint8_t)(c >> 8));
    out.push_back((uint8_t)c);
}

// Laenge der Daten eines Datensatzes nach dem DIF; bei variabler Laenge (LVAR) aus dem ersten Datenbyte,
// das dann mitgezaehlt wird. -1 = nicht bestimmbar
int DataLen(uint8_t dif, const uint8_t* p, size_t avail)
{
    static const int fixed[16] = { 0, 1, 2, 3, 4, 4, 6, 8, 0, 1, 2, 3, 4, -2, 6, -1 };
    int f = fixed[dif & 0x0F];
    if (f != -2) return f;
    if (!avail) return -1;
    uint8_t l = p[0];
    if (l < 0xC0) return 1 + l;
    if (l <= 0xDF) return 1 + (l & 0x0F);
    if (l <= 0xEF) return 1 + (l - 0xE0);
    return -1;
}

// Ab b[i]: VIF mit Klartext (Laenge und Zeichen direkt nach 7C/FC) und VIFE. false = Telegramm vorher zu Ende
bool SkipVib(const Bytes& b, size_t& i)
{
    if (i >= b.size()) return false;
    uint8_t v = b[i++];
    if ((v & 0x7F) == 0x7C) {
        if (i >= b.size() || b.size() - i - 1 < b[i]) return false;
        i += 1u + b[i];
    }
    while (v & 0x80) {
        if (i >= b.size()) return false;
        v = b[i++];
    }
    return true;
}

// DIF/DIFE/VIF/VIFE aller Datensaetze (ohne Fuellbytes und Herstellerdaten) = Format fuer Kompakttelegramme
bool Layout(const Bytes& app, Bytes& list)
{
    const size_t n = app.size();
    size_t i = 0;
    while (i < n) {
        uint8_t dif = app[i];
        if (dif == 0x2F) {
            ++i;
            continue;
        }
        if ((dif & 0x0F) == 0x0F) break;                     // 0F/1F: Herstellerdaten bis zum Ende
        size_t s = i++;
        uint8_t d = dif;
        while (d & 0x80) {
            if (i >= n) return false;
            d = app[i++];
        }
        if (!SkipVib(app, i)) return false;
        list.insert(list.end(), app.begin() + (ptrdiff_t)s, app.begin() + (ptrdiff_t)i);
        int len = DataLen(dif, i < n ? &app[i] : nullptr, n - i);
        if (len < 0 || i + (size_t)len > n) return false;
        i += (size_t)len;
    }
    return true;
}

// Kompakttelegramm: Werte nach dem gemerkten Format wieder zu vollstaendigen Datensaetzen zusammensetzen
bool Expand(const Bytes& list, const uint8_t* val, size_t nval, Bytes& app)
{
    size_t i = 0, vi = 0;
    while (i < list.size()) {
        size_t s = i;
        uint8_t dif = list[i++];
        uint8_t d = dif;
        while (d & 0x80) {
            if (i >= list.size()) return false;
            d = list[i++];
        }
        if (!SkipVib(list, i)) return false;
        app.insert(app.end(), list.begin() + (ptrdiff_t)s, list.begin() + (ptrdiff_t)i);
        int len = DataLen(dif, vi < nval ? val + vi : nullptr, nval - vi);
        if (len < 0 || vi + (size_t)len > nval) return false;
        app.insert(app.end(), val + vi, val + vi + len);
        vi += (size_t)len;
    }
    app.insert(app.end(), val + vi, val + nval);             // was uebrig ist (z. B. Herstellerdaten)
    return true;
}

} // namespace

uint16_t Crc16(const uint8_t* p, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; ++i) {
        crc ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; ++b) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x3D65) : (uint16_t)(crc << 1);
    }
    return (uint16_t)~crc;
}

bool StripCrc(Bytes& f, Crc& kind)
{
    kind = Crc::None;
    if (f.size() < 12) return true;
    const size_t L = f[0];
    // Format A: L zaehlt ohne Pruefsummen; Block 1 = 10 Byte + CRC, dann Bloecke zu 16 Byte + CRC
    if (L >= 9) {
        const size_t data = L - 9, blocks = (data + 15) / 16;
        if (f.size() == 12 + data + 2 * blocks) {
            bool ok = CrcOk(f.data(), 10, f.data() + 10);
            Bytes out(f.begin(), f.begin() + 10);
            size_t p = 12;
            for (size_t b = 0; ok && b < blocks; ++b) {
                size_t len = std::min<size_t>(16, data - b * 16);
                ok = CrcOk(f.data() + p, len, f.data() + p + len);
                out.insert(out.end(), f.begin() + (ptrdiff_t)p, f.begin() + (ptrdiff_t)(p + len));
                p += len + 2;
            }
            if (!ok) return false;
            f = out;
            kind = Crc::FormatA;
            return true;
        }
    }
    // Format B: L zaehlt mit Pruefsummen; Block 1+2 (hoechstens 126 Byte) + CRC, dann ggf. Block 3 (ab 1 Byte) + CRC.
    // Mit 129 oder 130 Byte bliebe fuer Block 3 kein Datenbyte: das kann kein Format B sein.
    if (f.size() == L + 1 && L >= 12 && f.size() != 129 && f.size() != 130) {
        Bytes out;
        bool ok;
        if (L + 1 <= 128) {
            ok = CrcOk(f.data(), L - 1, f.data() + L - 1);
            out.assign(f.begin(), f.begin() + (ptrdiff_t)(L - 1));
        } else {
            ok = CrcOk(f.data(), 126, f.data() + 126) && CrcOk(f.data() + 128, L + 1 - 130, f.data() + L - 1);
            out.assign(f.begin(), f.begin() + 126);
            out.insert(out.end(), f.begin() + 128, f.begin() + (ptrdiff_t)(L - 1));
        }
        if (ok) {
            out[0] = (uint8_t)(out.size() - 1);
            f = out;
            kind = Crc::FormatB;
            return true;
        }
    }
    if (f.size() > L + 1) f.resize(L + 1);                    // Anhaengsel (z. B. RSSI) abschneiden
    return true;
}

Bytes AddCrcA(const Bytes& f)
{
    Bytes out(f.begin(), f.begin() + std::min<size_t>(10, f.size()));
    PutCrc(out, f.data(), out.size());
    for (size_t p = 10; p < f.size(); p += 16) {
        size_t len = std::min<size_t>(16, f.size() - p);
        out.insert(out.end(), f.begin() + (ptrdiff_t)p, f.begin() + (ptrdiff_t)(p + len));
        PutCrc(out, f.data() + p, len);
    }
    return out;
}

Bytes AddCrcB(const Bytes& f)
{
    Bytes out = f;
    if (f.size() <= 126) {
        out[0] = (uint8_t)(f.size() + 1);
        PutCrc(out, out.data(), out.size());
    } else {
        out.assign(f.begin(), f.begin() + 126);
        out[0] = (uint8_t)(f.size() + 3);
        PutCrc(out, out.data(), 126);
        size_t s = out.size();
        out.insert(out.end(), f.begin() + 126, f.end());
        PutCrc(out, out.data() + s, f.size() - 126);
    }
    return out;
}

Info Decoder::Decode(const Bytes& frame, const aes::Key* key, bool de)
{
    Info r;
    if (frame.size() < 11 || frame[0] < 10) {
        r.note = TR("zu kurz für ein Funktelegramm", "too short for a radio telegram");
        return r;
    }
    if (frame.size() < (size_t)frame[0] + 1) {
        r.note = TR("unvollständig (L-Feld größer als das Telegramm)", "incomplete (L field larger than the telegram)");
        return r;
    }
    Bytes b(frame.begin(), frame.begin() + frame[0] + 1);
    r.c = b[1];
    r.man = (uint16_t)(b[2] | b[3] << 8);
    memcpy(r.id, &b[4], 4);
    r.version = b[8];
    r.type = b[9];
    r.idText = mbus::BcdId(r.id);
    r.ok = true;
    // Adresse fuer die Verschluesselung und den Kopf der Datensaetze; ein langer TPL-Kopf ersetzt sie
    uint8_t man[2] = { b[2], b[3] }, id[4] = { b[4], b[5], b[6], b[7] }, ver = b[8], typ = b[9];
    uint8_t acc = 0, sts = 0;
    uint16_t sig = 0;
    size_t i = 10;
    auto fail = [&](const wchar_t* d, const wchar_t* e) {
        r.note = de ? d : e;
        return r;
    };
    std::vector<std::wstring> layers;

    // ---- ELL: erweiterte Sicherungsschicht
    if (b[i] >= 0x8C && b[i] <= 0x8F) {
        const uint8_t ci = b[i];
        const size_t need = ci == 0x8C ? 2 : ci == 0x8D ? 8 : ci == 0x8E ? 10 : 16;
        if (i + 1 + need > b.size()) return fail(L"ELL-Kopf unvollständig", L"ELL header incomplete");
        r.ell = true;
        layers.push_back(L"ELL");
        const uint8_t cc = b[i + 1];
        acc = b[i + 2];
        size_t p = i + 3;
        if (ci == 0x8E || ci == 0x8F) p += 8;                // eigene Adresse in der ELL
        if (ci == 0x8D || ci == 0x8F) {
            const uint32_t sn = Le32(&b[p]);
            const int enc = (int)(sn >> 29);
            p += 4;
            if (enc == 1) {
                r.mode = -1;
                r.encBytes = (int)(b.size() - p);
                if (!key) {
                    r.crypt = Crypt::NoKey;
                    return fail(L"Telegramm ist verschlüsselt (AES-CTR der ELL); Schlüssel eintragen.",
                                L"Telegram is encrypted (AES-CTR of the ELL); enter the key.");
                }
                if (b.size() < p + 3) return fail(L"ELL ohne Nutzdaten", L"ELL without payload");
                uint8_t iv[16];
                memcpy(iv, man, 2);
                memcpy(iv + 2, &b[4], 6);
                iv[8] = cc;
                memcpy(iv + 9, &b[p - 4], 4);
                iv[13] = iv[14] = iv[15] = 0;                // FN = 0, BC = 0
                Bytes plain(b.size() - p);
                if (!aes::Ctr(*key, iv, &b[p], plain.size(), plain.data())) return fail(L"AES nicht verfügbar", L"AES not available");
                std::copy(plain.begin(), plain.end(), b.begin() + (ptrdiff_t)p);
                uint16_t c = Crc16(&b[p + 2], b.size() - p - 2);
                uint16_t got = (uint16_t)(b[p] | b[p + 1] << 8);
                if (got != c && got != (uint16_t)(c >> 8 | c << 8)) {
                    r.crypt = Crypt::WrongKey;
                    return fail(L"Entschlüsseln misslungen: Prüfsumme der Nutzdaten falsch – Schlüssel falsch?",
                                L"Decryption failed: payload checksum wrong – wrong key?");
                }
                r.crypt = Crypt::Decrypted;
            } else if (enc != 0) {
                r.crypt = Crypt::Unsupported;
                return fail(L"Verschlüsselung der ELL nicht unterstützt", L"ELL encryption not supported");
            }
            p += 2;                                          // Pruefsumme der Nutzdaten
        }
        i = p;
        if (i >= b.size()) return fail(L"ELL ohne Nutzdaten", L"ELL without payload");
    }

    // ---- AFL: Authentifizierung und Fragmentierung
    uint32_t mcr = 0;
    bool haveMcr = false;
    if (b[i] == 0x90) {
        if (i + 4 > b.size()) return fail(L"AFL unvollständig", L"AFL incomplete");
        r.afl = true;
        layers.push_back(L"AFL");
        const size_t end = i + 2 + b[i + 1];
        if (end > b.size()) return fail(L"AFL unvollständig", L"AFL incomplete");
        const uint16_t fcl = (uint16_t)(b[i + 2] | b[i + 3] << 8);
        if (fcl & 0x4000) return fail(L"Telegramm in Teilen (AFL-Fragmente) – nicht unterstützt", L"Fragmented telegram (AFL) – not supported");
        size_t p = i + 4;
        if (fcl & 0x2000) ++p;                               // MCL
        if (fcl & 0x0200) p += 2;                            // KI
        if (fcl & 0x0800) {                                  // MCR
            if (p + 4 > end) return fail(L"AFL unvollständig", L"AFL incomplete");
            mcr = Le32(&b[p]);
            haveMcr = true;
        }
        i = end;
        if (i >= b.size()) return fail(L"AFL ohne Nutzdaten", L"AFL without payload");
    }

    // ---- TPL
    const uint8_t ci = b[i];
    size_t ap = 0;
    uint16_t cw = 0;
    bool tplHeader = false;
    if (ci == 0x7A || ci == 0x8A) {
        if (i + 5 > b.size()) return fail(L"TPL-Kopf unvollständig", L"TPL header incomplete");
        acc = b[i + 1];
        sts = b[i + 2];
        cw = (uint16_t)(b[i + 3] | b[i + 4] << 8);
        ap = i + 5;
        tplHeader = true;
        layers.push_back(TR("TPL kurz", "TPL short"));
    } else if (ci == 0x72 || ci == 0x8B) {
        if (i + 13 > b.size()) return fail(L"TPL-Kopf unvollständig", L"TPL header incomplete");
        memcpy(id, &b[i + 1], 4);
        memcpy(man, &b[i + 5], 2);
        ver = b[i + 7];
        typ = b[i + 8];
        acc = b[i + 9];
        sts = b[i + 10];
        cw = (uint16_t)(b[i + 11] | b[i + 12] << 8);
        ap = i + 13;
        tplHeader = true;
        // der lange Kopf nennt den Zaehler selbst (die Sicherungsschicht gehoert dann oft einem Funkmodul)
        memcpy(r.id, id, 4);
        r.idText = mbus::BcdId(id);
        r.man = (uint16_t)(man[0] | man[1] << 8);
        r.version = ver;
        r.type = typ;
        layers.push_back(TR("TPL lang", "TPL long"));
    } else if (ci == 0x78) {
        ap = i + 1;
        layers.push_back(TR("TPL ohne Kopf", "TPL without header"));
    } else if (ci == 0x79) {
        ap = i + 1;
        r.compact = true;
        layers.push_back(TR("TPL kompakt", "TPL compact"));
    } else {
        r.layers = L"CI " + mbus::HexString(&ci, 1);
        return fail(L"Aufbau nach diesem CI-Feld nicht unterstützt (herstellerspezifisch?)",
                    L"Layout after this CI field not supported (manufacturer specific?)");
    }
    for (size_t k = 0; k < layers.size(); ++k) r.layers += (k ? L", " : L"") + layers[k];
    r.access = acc;
    r.status = sts;
    sig = cw;

    // ---- Sicherheitsmodus der TPL
    if (tplHeader) {
        const int mode = (cw >> 8) & 0x1F;
        const int blocks = (cw >> 4) & 0x0F;
        if (mode != 0) r.mode = mode;
        if (mode == 7) {
            if (ap >= b.size()) return fail(L"Konfigurationserweiterung fehlt", L"configuration extension missing");
            ++ap;                                            // CFE
        }
        if (mode == 5 || mode == 7) {
            const size_t n = (size_t)blocks * 16;
            r.encBytes = (int)n;
            if (n) {
                if (ap + n > b.size()) return fail(L"weniger verschlüsselte Daten als angekündigt", L"less encrypted data than announced");
                if (!key) {
                    r.crypt = Crypt::NoKey;
                    return fail(L"Telegramm ist verschlüsselt; Schlüssel eintragen.", L"Telegram is encrypted; enter the key.");
                }
                uint8_t iv[16]{};
                aes::Key k = *key;
                if (mode == 5) {
                    memcpy(iv, man, 2);
                    memcpy(iv + 2, id, 4);
                    iv[6] = ver;
                    iv[7] = typ;
                    memset(iv + 8, acc, 8);
                } else {
                    if (!haveMcr) {
                        r.crypt = Crypt::Unsupported;
                        return fail(L"Modus 7 ohne Nachrichtenzähler (AFL) – nicht unterstützt", L"Mode 7 without message counter (AFL) – not supported");
                    }
                    uint8_t in[16];                          // Schluesselableitung nach OMS: CMAC(K, 00 | MCR | ID | 07..)
                    in[0] = 0x00;
                    in[1] = (uint8_t)mcr;
                    in[2] = (uint8_t)(mcr >> 8);
                    in[3] = (uint8_t)(mcr >> 16);
                    in[4] = (uint8_t)(mcr >> 24);
                    memcpy(in + 5, id, 4);
                    memset(in + 9, 0x07, 7);
                    if (!aes::Cmac(*key, in, 16, k.b)) return fail(L"AES nicht verfügbar", L"AES not available");
                }
                Bytes plain(n);
                if (!aes::CbcDecrypt(k, iv, &b[ap], n, plain.data())) return fail(L"AES nicht verfügbar", L"AES not available");
                if (plain[0] != 0x2F || plain[1] != 0x2F) {
                    r.crypt = Crypt::WrongKey;
                    return fail(L"Entschlüsseln misslungen (Kennung 2F 2F fehlt) – Schlüssel falsch?",
                                L"Decryption failed (marker 2F 2F missing) – wrong key?");
                }
                std::copy(plain.begin(), plain.end(), b.begin() + (ptrdiff_t)ap);
                r.crypt = Crypt::Decrypted;
            }
        } else if (mode != 0) {
            r.crypt = Crypt::Unsupported;
            return fail(L"Dieser Sicherheitsmodus wird nicht unterstützt", L"This security mode is not supported");
        }
    }

    // ---- Datensaetze
    Bytes app(b.begin() + (ptrdiff_t)ap, b.end());
    if (r.compact) {
        if (app.size() < 4) return fail(L"Kompakttelegramm unvollständig", L"Compact frame incomplete");
        const uint16_t fs = (uint16_t)(app[0] | app[1] << 8);
        auto it = formats_.find(fs);
        if (it == formats_.end())
            return fail(L"Kompakttelegramm: Aufbau noch unbekannt – es braucht zuerst ein vollständiges Telegramm dieses Zählers.",
                        L"Compact frame: layout not known yet – a full telegram of this meter is needed first.");
        Bytes full;
        if (!Expand(it->second, app.data() + 4, app.size() - 4, full))
            return fail(L"Kompakttelegramm passt nicht zum gemerkten Aufbau", L"Compact frame does not match the remembered layout");
        app = full;
    } else {
        Bytes list;
        if (Layout(app, list) && !list.empty()) {
            const uint16_t c = Crc16(list.data(), list.size());
            formats_[c] = list;
            formats_[(uint16_t)(c >> 8 | c << 8)] = list;
        }
    }
    r.app = app;
    mbus::Frame f;
    f.type = mbus::FrameType::Long;
    f.c = 0x08;
    f.ci = mbus::CI_RSP_VAR;
    f.data.assign(id, id + 4);
    f.data.insert(f.data.end(), { man[0], man[1], ver, typ, acc, sts, (uint8_t)sig, (uint8_t)(sig >> 8) });
    f.data.insert(f.data.end(), app.begin(), app.end());
    mbus::DecodeResponse(f, r.tele, de);
    r.decoded = true;
    if (!r.tele.error.empty()) r.note = r.tele.error;
    return r;
}

std::wstring CryptText(Crypt c, bool de)
{
    switch (c) {
    case Crypt::None: return TR("unverschlüsselt", "not encrypted");
    case Crypt::Decrypted: return TR("entschlüsselt", "decrypted");
    case Crypt::NoKey: return TR("Schlüssel fehlt", "key missing");
    case Crypt::WrongKey: return TR("Schlüssel falsch?", "wrong key?");
    default: return TR("nicht unterstützt", "not supported");
    }
}

std::wstring ModeText(const Info& i, bool de)
{
    switch (i.mode) {
    case 0: return TR("keine", "none");
    case -1: return TR("AES-CTR (ELL)", "AES-CTR (ELL)");
    case 5: return TR("AES-CBC (Modus 5)", "AES-CBC (mode 5)");
    case 7: return TR("AES-CBC, abgeleiteter Schlüssel (Modus 7)", "AES-CBC, derived key (mode 7)");
    default: return (de ? L"Modus " : L"mode ") + std::to_wstring(i.mode);
    }
}

std::wstring CFieldText(uint8_t c, bool de)
{
    switch (c) {
    case 0x44: return TR("SND_NR (sendet von selbst)", "SND_NR (sends on its own)");
    case 0x46: return TR("SND_IR (Installation)", "SND_IR (installation)");
    case 0x47: return TR("ACC_NR (bereit zum Empfang)", "ACC_NR (ready to receive)");
    case 0x48: return TR("ACC_DMD (bittet um Zugriff)", "ACC_DMD (requests access)");
    case 0x08:
    case 0x18:
    case 0x28:
    case 0x38: return TR("RSP_UD (Antwort)", "RSP_UD (response)");
    default: return L"C " + mbus::HexString(&c, 1);
    }
}

bool LoadKeys(const std::wstring& path, std::vector<KeyEntry>& out)
{
    out.clear();
    std::wstring text;
    if (!meters::ReadUtf8File(path, text)) return false;
    for (const auto& row : meters::CsvParse(text, L';')) {
        if (row.empty() || row[0].empty()) continue;
        std::wstring id;
        for (wchar_t c : row[0])
            if (c != L' ') id += c;
        if (id.size() != 8 || !std::all_of(id.begin(), id.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) continue;   // Kopfzeile
        KeyEntry k;
        k.id = id;
        if (row.size() > 1) k.man = row[1];
        if (row.size() > 2) k.key = row[2];
        if (row.size() > 3) k.name = row[3];
        out.push_back(k);
    }
    return true;
}

bool SaveKeys(const std::wstring& path, const std::vector<KeyEntry>& keys)
{
    std::wstring t = L"Kennnummer;Hersteller;Schlüssel;Name\r\n";
    for (const auto& k : keys)
        t += meters::CsvQuote(k.id, L';') + L";" + meters::CsvQuote(k.man, L';') + L";" + meters::CsvQuote(k.key, L';') + L";" +
             meters::CsvQuote(k.name, L';') + L"\r\n";
    return meters::WriteUtf8File(path, t);
}

const KeyEntry* FindKey(const std::vector<KeyEntry>& keys, const std::wstring& id, const std::wstring& man)
{
    for (const auto& k : keys)
        if (k.id == id && (k.man.empty() || _wcsicmp(k.man.c_str(), man.c_str()) == 0)) return &k;
    return nullptr;
}

} // namespace wmbus
