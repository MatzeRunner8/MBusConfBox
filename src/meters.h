#pragma once
// MBusConfBox - Zaehlerliste (Datei neben der EXE) und Ablesung mehrerer Zaehler (Stichtagsablesung)
//
// Die Liste ist eine CSV-Datei (UTF-8, Semikolon), die sich auch in Excel bearbeiten laesst:
// Name; Ort; Adresse; Baudrate; Kennnummer; Hersteller; Medium (hex). Die erste Zeile enthaelt die Spaltenkoepfe.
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

// Art eines Datensatzes (nach VIF)
enum class Quantity { Other, Energy, Volume, Mass, Hca, Date, DateTime };
Quantity Classify(const mbus::Record& r);

// Das Wichtigste einer Ablesung: Kennung, Hauptwert (nach Medium), Stichtagswert, Uhrzeit des Zaehlers
struct Summary {
    bool header = false;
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

// Einen Zaehler der Liste lesen: Baudrate einstellen, adressieren, alle Telegramme holen.
// autoBaud: ohne Antwort die anderen Baudraten probieren; foundBaud = neue Baudrate (0 = unveraendert).
mbus::Result ReadMeter(mbus::Master& m, const Meter& mt, bool nke, bool allTele, bool autoBaud,
                       std::vector<mbus::Telegram>& out, int& foundBaud, std::wstring& err);

} // namespace meters
