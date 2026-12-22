#pragma once
// MBusConfBox - Relay-Impulsadapter PadPuls M1, M2 (auch M2C) und M4 (M4C)
//
// Telegrammaufbau nach den Bedienungsanleitungen von Relay (PadPuls M1 V1.3, PadPuls M2 V2.2,
// PadPuls M2C/M4C V2.2):
//   RSP_UD (M2/M4): 0C VIF Stand | 04 6D Uhrzeit | 42 6C letzter Stichtag | 4C VIF Stichtagswert |
//                   42 EC 7E naechster Stichtag | [Langtelegramm: Fabriknummer, Monatswerte, Version, Fehler] |
//                   0F Info Zaehler(BCD) Nenner PStat
//   SND_UD (M2/M4): [01 7F Kanal] 01 7A Primaeradresse | 07 79 ID Hersteller Generation Medium |
//                   0C VIF Stand (muss an Telegrammposition 24 beginnen) | [04 6D Uhrzeit 42 6C naechster Stichtag] |
//                   0F Optionen Zaehler Nenner (immer noetig, wird zuerst ausgewertet)
//   PadPuls M1:     06 VIF Stand (6 Byte binaer) | 0F 01 Zaehler Nenner
#include "mbus.h"

namespace relay {

using mbus::Bytes;

enum class Model { Unknown, M1, M2, M4 };
Model ModelFromHeader(uint16_t man, uint8_t version);   // nur Hersteller REL
std::wstring ModelName(Model m);
int Ports(Model m);                                      // Eingaenge (Kanaele): 1, 2 oder 4

struct Date {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
    bool valid = false;
};
std::wstring DateText(const Date& d, bool withTime);

struct State {
    bool ok = false;
    Model model = Model::Unknown;
    uint8_t version = 0, medium = 0, status = 0, access = 0;
    uint8_t id[4]{};
    uint16_t man = 0;
    uint8_t vif = 0x13;
    uint64_t counter = 0;
    Date now, lastDue, nextDue;
    bool haveDue = false;
    uint64_t dueValue = 0;
    bool haveInfo = false;
    uint8_t info = 0, pstat = 0;
    int numerator = 1, denominator = 1;
    int port = 0;                                        // Kanal, von dem die Daten stammen (0 = Port 1)
    bool tariffA = false, tariffB = false, sampleLong = false;
    bool longMode = false;                               // Langtelegramm (Fabriknummer, Monatswerte ...)
    std::wstring fabNo, software;
    int errFlags = -1;
    int monthly = 0;
    bool WriteProtected() const { return (status & 0x80) != 0; }
    bool EepromError() const { return (status & 0x08) != 0; }
};
// Antwort eines PadPuls auswerten; false + why, wenn es keiner ist oder die Antwort unvollstaendig ist. Nur nach einer
// vollstaendigen Antwort darf geschrieben werden: Einstell-Telegramme setzen immer alle Werte neu.
bool Parse(const std::vector<mbus::Telegram>& ts, State& s, std::wstring& why, bool de);

struct Settings {
    Model model = Model::M2;
    int port = 0;                                        // M2/M4: Kanal 0..3
    int primary = -1;                                    // 0..250
    uint8_t id[4]{};
    uint16_t man = 0x48AC;                               // REL
    uint8_t version = 0x42, medium = 0x07;
    bool writeCounter = true;
    uint8_t vif = 0x13;
    uint64_t counter = 0;
    int numerator = 1, denominator = 1;
    bool tariffA = false, tariffB = false, sampleLong = true;
    bool writeTime = false;                              // Uhrzeit und naechsten Stichtag mitschreiben
    Date now, nextDue;
};
// Die Datentypen F und G speichern nur zwei Jahresstellen; das Geraet rechnet sie zu 2000 bis 2099
constexpr int MIN_YEAR = 2000, MAX_YEAR = 2099;
// "TT.MM.JJJJ" bzw. mit Uhrzeit "TT.MM.JJJJ hh:mm"; false bei ungueltigem Datum oder Jahr ausserhalb 2000 bis 2099
bool ParseDateText(const std::wstring& s, Date& d, bool withTime);
// Nutzdaten fuer SND_UD mit CI 51 nach Handbuch; false + err bei unzulaessigen Werten
bool BuildWrite(const Settings& s, Bytes& data, std::wstring& err, bool de);

Bytes CmdSelectPort(int port);                           // 01 7F Kanal (fuer Adresse 254)

// Einheiten der Auswahlliste (wie im Handbuch: Zehnerpotenzen von Wh, J, l/m3, kg und HKV-Einheiten)
struct Unit {
    uint8_t vif;
    int factor;                                          // 1, 10, 100
    const wchar_t* base;                                 // "l"
};
const std::vector<Unit>& Units();
const Unit* FindUnit(uint8_t vif);
std::wstring UnitText(uint8_t vif);                      // "10 l"
std::wstring PulseText(int numerator, int denominator, uint8_t vif, bool de);   // "1 Impuls = 0,5 l"
std::wstring CounterText(uint64_t counter, uint8_t vif, bool de);              // "4512 × 10 l = 45120 l"

} // namespace relay
