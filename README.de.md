# MBusConfBox

Kleines, portables Windows-Programm zum **Auslesen und Einstellen von M-Bus-Zählern** (EN 13757-2/-3) über einen Pegelwandler (M-Bus-Master) oder einen optischen Auslesekopf.

**Download:** portable Fassung unter [Releases](https://github.com/MatzeRunner8/MBusConfBox/releases).
English: [README.md](README.md)

Version 1.3.0 (Build 5)

## Was es kann

- **Auslesen** – alle Datensätze im Klartext: Größe, Wert, Einheit, Funktion, Speicher, Tarif, Untereinheit, dazu die Rohbytes. Mehrteilige Antworten werden vollständig geholt. Kopieren oder als CSV speichern.
- **Bus durchsuchen** – Primäradressen 0–250 oder Sekundäradressen mit Platzhaltersuche (z. B. `FFFFFFFF`, `1234FFFF`), wahlweise nur ein Hersteller. Doppelklick übernimmt die Adresse, „In Zählerliste übernehmen“ die Treffer. Findet außerdem die **Baudrate** eines Zählers (300 bis 38400 Baud).
- **Zählerliste** – die eigenen Zähler mit Name, Ort, Adresse und Baudrate, gespeichert in `MBusConfBox-meters.csv` neben der EXE (auch in Excel bearbeitbar). „Alle auslesen“ liest sie nacheinander in eine Tabelle: Zählerstand, Stichtagswert und Stichtag, Zählerzeit und Status je Zähler. Antwortet ein Zähler nicht, probiert das Programm die anderen Baudraten und korrigiert die Liste. Die Ablesung lässt sich als CSV für Excel speichern, eine Zeile je Zähler oder je Wert.
- **Zyklisch auslesen** – liest die Zählerliste alle 1 Minute bis 24 Stunden, zur vollen Minute, Viertelstunde oder Stunde, und hängt jede Ablesung an eine Verlaufsdatei an (`MBusConfBox-history.csv`, CSV für Excel) – z. B. um Verbrauch oder Vorlauftemperatur über Tage zu beobachten. Solange das läuft, geht der PC nicht in den Energiesparmodus. Ist die Datei gerade in Excel geöffnet, werden die Zeilen nachgetragen, sobald sie wieder frei ist; es geht nichts verloren.
- **Adresse und Kennung** – Primäradresse, Kennnummer, Hersteller, Version, Medium und Baudrate des Zählers ändern.
- **Befehle** – SND_NKE, Application Reset mit Subcode, Auswahl aufheben; Herstellerbefehle für Relay-Impulsadapter (Werte einfrieren, langes/kurzes Telegramm, Schreibschutz).
- **Datensatz schreiben** – z. B. Zählerstände von Impulsadaptern setzen (BCD oder Ganzzahl, Speicher/Tarif/Untereinheit, Einheit und Auflösung) mit Vorschau der Telegrammbytes.
- **Eigenes Telegramm** – beliebiges Telegramm senden, Antworten werden entschlüsselt.
- **Adapter und Treiber** – alle COM-Anschlüsse und USB-Seriell-Adapter (CP210x, FTDI, CH340, PL2303 …) mit Treiberstand und Energiesparen; fehlende Treiber über Windows Update installieren, das Energiesparen des Adapters dauerhaft abschalten.
- **Protokoll** aller gesendeten und empfangenen Bytes mit Zeitstempel.
- **Simulator** (Anschluss „SIM“) zum Ausprobieren ohne Zähler.
- ZVEI-Optokopf (Wecken mit 0x55), induktiver Kopf (RTS aus), Wiederholungen und Zusatzwartezeit einstellbar.
- Deutsch/Englisch, hell/dunkel.

## Adressen

| Eingabe | Bedeutung |
|---|---|
| `0` … `250` | Primäradresse |
| `254` | Testadresse – jeder Zähler antwortet, nur mit einem Gerät am Bus |
| `255` | Rundruf ohne Antwort, nur für Befehle |
| `12345678` | Sekundäradresse (Kennnummer) |
| `12345678 ABC 01 07` | Sekundäradresse mit Hersteller, Version, Medium (`*` = beliebig) |

## USB-Pegelwandler

USB-Wandler wie der Relay M-Bus Micro-Master USB schickt Windows nach kurzer Ruhe in den Energiesparmodus; dabei fällt die Busspannung weg. MBusConfBox öffnet den gewählten Anschluss deshalb gleich beim Start und hält ihn offen, bis das Programm beendet wird (oder „Datei → Anschluss freigeben“). Nach dem Öffnen wartet es 2,5 s, bis die Busspannung steht. Meldet sich der Wandler beim Aufwachen neu an, öffnet es den Anschluss automatisch erneut.

Soll die Busspannung auch dann anbleiben, wenn MBusConfBox nicht läuft, hilft „Energiesparen ausschalten …“ auf der Seite **Adapter und Treiber**. Das entspricht dem Haken „Computer kann das Gerät ausschalten, um Energie zu sparen“ im Geräte-Manager; Windows fragt nach Administratorrechten, und derselbe Knopf erlaubt das Energiesparen wieder.

Der Micro-Master braucht den Treiber „Silicon Labs CP210x“. Fehlt er, taucht der Wandler nicht als COM-Anschluss auf; MBusConfBox meldet das im Protokoll und markiert die Seite **Adapter und Treiber** mit „(!)“. Dort sucht der Knopf „Treiber über Windows Update installieren“ den passenden Treiber, fragt nach und installiert ihn (Windows fragt nach Administratorrechten). Danach wird der neue Anschluss oben gewählt und geöffnet. Bietet Windows Update nichts an, führt „Herstellerseite“ zur Treiberseite des Chip-Herstellers. Die Liste aktualisiert sich von selbst, wenn ein Gerät angesteckt oder entfernt wird.

## Portabel

Keine Installation. Die Einstellungen liegen in `MBusConfBox.ini`, die Zählerliste in `MBusConfBox-meters.csv` und der Verlauf in `MBusConfBox-history.csv`, alle neben der EXE. Keine Aktualisierungsprüfung, keine Telemetrie. Ins Internet geht nur die Treibersuche über Windows Update, und nur auf Knopfdruck.

## Herkunft

Eigene Entwicklung (Clean-Room). Ablauf und Zeitverhalten (Antwortzeit, Wiederholungen, FCB, Optokopf-Wecken) sowie die Relay-Herstellerbefehle wurden aus einer Analyse des Programms MBConf abgeleitet; es wurde kein fremder Code übernommen.

**Nicht getestet mit echten Zählern** – geprüft ist das Programm bisher nur gegen den eingebauten Simulator (79 automatische Prüfungen). Vor dem Schreiben an wichtigen Zählern erst lesen und die Werte vergleichen.

## Bauen

Visual Studio 2026 (Build Tools) mit C++-Werkzeugen, dann `build.bat`. Ergebnis: `build\bin\MBusConfBox.exe`, dazu das Prüfprogramm `build\test\mbuscli.exe` (`mbuscli selftest`).

## Lizenz

MIT, © 2026 justbox
