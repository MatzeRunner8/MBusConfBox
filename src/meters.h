#pragma once
// MBusConfBox - Zaehlerliste (Datei neben der EXE) und Ablesung mehrerer Zaehler (Stichtagsablesung)
//
// Die Liste ist eine CSV-Datei (UTF-8, Semikolon), die sich auch in Excel bearbeiten laesst:
// Name; Ort; Adresse; Baudrate; Kennnummer; Hersteller; Medium (hex). Die erste Zeile enthaelt die Spaltenkoepfe.
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include "master.h"

namespace meters {

struct Meter {
    std::wstring name, location;
    std::wstring address;          // wie im Adressfeld: "5" oder "12345678 REL 01 07"
    int baud = 2400;
    std::wstring id, man, medium;  // zuletzt gelesene Kennung: 8 Ziffern, 3 Buchstaben, Medium in hex ("07")
    int key = 0;                   // laufende Nummer, nur zur Laufzeit
};

// Datei lesen: false und err leer = Datei gibt es (noch) nicht
bool Load(const std::wstring& path, std::vector<Meter>& out, std::wstring& err, bool de);
bool Save(const std::wstring& path, const std::vector<Meter>& list, bool de);

// Adresse fuer die Liste pruefen: keine Platzhalter, kein Rundruf
bool CheckAddress(const std::wstring& addr, std::wstring& err, bool de);

// CSV-Hilfen
std::wstring CsvQuote(const std::wstring& s, wchar_t sep);
std::vector<std::vector<std::wstring>> CsvParse(const std::wstring& text, wchar_t sep);
bool ReadUtf8File(const std::wstring& path, std::wstring& text);
bool WriteUtf8File(const std::wstring& path, const std::wstring& text);   // mit BOM, ersetzt die Datei erst am Ende

// ---- Verlaufsdatei fuer das zyklische Auslesen
// Erste Zeile einer Textdatei (ohne BOM und Zeilenende). exists = false: Datei fehlt oder ist leer.
// false: Datei vorhanden, aber nicht lesbar.
bool ReadFirstLine(const std::wstring& path, std::wstring& line, bool& exists);

// Zeilen (mit Zeilenende) an die CSV-Datei anhaengen. Eine neue oder leere Datei bekommt BOM und headers[0];
// eine vorhandene muss mit einem der headers beginnen (z. B. deutsche oder englische Kopfzeile). Fehlt am Ende der
// Datei der Zeilenumbruch, wird er ergaenzt. Geht das Schreiben schief, bleibt die Datei, wie sie war.
enum class Append { Ok, HeaderMismatch, Failed };
Append AppendCsv(const std::wstring& path, const std::vector<std::wstring>& headers, const std::wstring& rows, DWORD* winErr = nullptr);

// Zeitraster: naechster Zeitpunkt nach 'after', der ein Vielfaches von 'minutes' ist (gezaehlt ab Mitternacht
// Ortszeit, wenn 'after' eine Ortszeit in FILETIME-Einheiten ist), z. B. 14:15, 14:30 bei 15 Minuten
uint64_t NextSlot(uint64_t after, int minutes);
uint64_t LocalNow();                          // Ortszeit in FILETIME-Einheiten (100 ns)
// Termin next, nachdem die Uhr um back zurueckgestellt wurde (Ende der Sommerzeit, Zeitabgleich): der naechste im Raster, der nach
// wirklich vergangener Zeit nicht zu frueh kommt. Bliebe next stehen, fiele die doppelte Stunde aus
uint64_t SlotAfterClockBack(uint64_t next, uint64_t back, int minutes);
std::wstring SlotText(uint64_t t, bool de);   // "14:30" bzw. "17.12. 14:30", wenn nicht heute

// Art eines Datensatzes (nach VIF)
enum class Quantity { Other, Energy, Volume, Mass, Hca, Date, DateTime };
Quantity Classify(const mbus::Record& r);

// Das Wichtigste einer Ablesung: Kennung, Hauptwert (nach Medium), Stichtagswert, Uhrzeit des Zaehlers
struct Summary {
    bool header = false, fixed = false;      // fixed: feste Datenstruktur (siehe mbus::StatusText)
    std::wstring id, man;                    // man = 3 Buchstaben (leer bei fester Datenstruktur)
    uint8_t version = 0, medium = 0xFF, status = 0;
    std::wstring quantity, value, unit;      // Hauptwert, z. B. Energie / 12345 / kWh
    bool numeric = false;
    double number = 0;
    std::wstring dueValue, dueDate;          // Stichtagswert (Speicher 1, gleiche Groesse) und Stichtag
    std::wstring meterTime;                  // Datum/Uhrzeit des Zaehlers
    std::wstring note;                       // Hinweis aus dem Telegramm (Decoderfehler)
};
Summary Summarize(const std::vector<mbus::Telegram>& ts);
// Stammt die Ablesung vom Zaehler des Eintrags? Vergleicht Kennnummer und Hersteller, soweit beide Seiten sie kennen.
// Leer = passt (oder nicht vergleichbar), sonst der Unterschied in Worten
std::wstring IdentityMismatch(const Meter& mt, const Summary& s, bool de);

// Einen Zaehler der Liste lesen: Baudrate einstellen, adressieren, alle Telegramme holen.
// autoBaud: ohne Antwort die anderen Baudraten probieren; foundBaud = neue Baudrate (0 = unveraendert).
mbus::Result ReadMeter(mbus::Master& m, const Meter& mt, bool nke, bool allTele, bool autoBaud,
                       std::vector<mbus::Telegram>& out, int& foundBaud, std::wstring& err);

} // namespace meters
