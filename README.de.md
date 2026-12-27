# MBusConfBox

Kleines, portables Windows-Programm zum **Auslesen und Einstellen von M-Bus-Zählern** (EN 13757-2/-3) über einen Pegelwandler (M-Bus-Master), ein Netzwerk-Gateway oder einen optischen Auslesekopf – dazu **Relay-Impulsadapter** und **Funkzähler** (wM-Bus, EN 13757-4) über einen USB-Funkstick.

**Download:** portable Fassung unter [Releases](https://github.com/MatzeRunner8/MBusConfBox/releases).
English: [README.md](README.md)

Version 1.6.3 (Build 24)

## Was es kann

- **Auslesen** – alle Datensätze im Klartext: Größe, Wert, Einheit, Funktion, Speicher, Tarif, Untereinheit, dazu die Rohbytes. Mehrteilige Antworten werden vollständig geholt. Versteht neben der variablen auch die feste Datenstruktur älterer Zähler, mit Einheiten und Stichtagswerten. Kopieren oder als CSV speichern.
- **Bus durchsuchen** – Primäradressen 0–250 oder Sekundäradressen mit Platzhaltersuche (z. B. `FFFFFFFF`, `1234FFFF`), wahlweise nur ein Hersteller. Doppelklick übernimmt die Adresse, „In Zählerliste übernehmen“ die Treffer. Ist die Antwort einer Adresse gestört, etwa weil dort mehrere Zähler antworten, steht das beim Treffer; als Adresse übernehmen lässt er sich dann nicht. Findet außerdem die **Baudrate** eines Zählers (300 bis 38400 Baud).
- **Zählerliste** – die eigenen Zähler mit Name, Ort, Adresse und Baudrate, gespeichert in `MBusConfBox-meters.csv` neben der EXE (auch in Excel bearbeitbar). „Alle auslesen“ liest sie nacheinander in eine Tabelle: Zählerstand, Stichtagswert und Stichtag, Zählerzeit und Status je Zähler. Antwortet ein Zähler nicht, probiert das Programm die anderen Baudraten und korrigiert die Liste. Antwortet unter der Adresse ein anderer Zähler als eingetragen, steht das im Status, und die Liste ändert sich nur auf Nachfrage. Die Ablesung lässt sich als CSV für Excel speichern, eine Zeile je Zähler oder je Wert. Die Spalten „Erfolg“ und „Antwortzeit“ zählen jedes Telegramm der Sitzung – im Dauerbetrieb zeigen sie Zähler mit schlechter Verbindung.
- **Zyklisch auslesen** – liest die Zählerliste alle 1 Minute bis 24 Stunden, zur vollen Minute, Viertelstunde oder Stunde, und hängt jede Ablesung an eine Verlaufsdatei an (`MBusConfBox-history.csv`, CSV für Excel) – z. B. um Verbrauch oder Vorlauftemperatur über Tage zu beobachten. Solange das läuft, geht der PC nicht in den Energiesparmodus. Der Dauerbetrieb bleibt an dem Anschluss, der beim Start gewählt war: Fehlt er, steht die ausgefallene Ablesung mit Zeit und Grund im Verlauf. Ist ein COM-Anschluss wieder da, wird sie nachgeholt; bei einem Gateway geht es mit dem nächsten Termin weiter. Ist die Datei gerade in Excel geöffnet, werden die Zeilen nachgetragen, sobald sie wieder frei ist, spätestens beim Beenden in eine eigene Datei. Beispielwerte des Simulators stehen in einer eigenen Verlaufsdatei (`MBusConfBox-history-Simulator.csv`), nie zwischen Messwerten.
- **Funkzähler (wM-Bus)** – empfängt Funkzähler über einen USB-Stick (IMST iM871A, Amber AMB8465 oder CUL mit culfw) im Modus C1, T1 oder S1: Kennnummer, Hersteller, Gerät, Zählerstand, Verschlüsselung, Empfangsstärke und alle Datensätze. Entschlüsselt AES-128 (OMS-Sicherheitsmodus 5 und 7, AES-CTR der ELL) mit einem Schlüssel je Zähler; Kompakttelegramme (z. B. Kamstrup) werden ausgewertet, sobald ein vollständiges Telegramm des Zählers da war. Ein Telegramm aus einem anderen Programm lässt sich als Hex einfügen und auswerten; die Liste als CSV speichern. Siehe unten.
- **Adresse und Kennung** – Primäradresse, Kennnummer, Hersteller, Version, Medium und Baudrate des Zählers ändern. Siehe „Schreiben“ unten.
- **Impulsadapter (Relay)** – liest und stellt Relay PadPuls M1, M2 und M4 ein: Primäradresse, Kennnummer, Medium, Einheit, Zählerstand, Impulswert als Bruch (z. B. 5/2 × 1 l), Tarif A/B, verlängerte Pulsabtastung, Uhrzeit und nächster Stichtag; Werte einfrieren, kurzes/langes Telegramm, Monatswerte löschen, Schreibschutz. Zeigt Geräteuhr, Stichtagswert, Fabriknummer und Monatswerte. Siehe unten.
- **Befehle** – SND_NKE, Application Reset mit Subcode, Auswahl aufheben; Herstellerbefehle für Relay-Impulsadapter (Werte einfrieren, langes/kurzes Telegramm, Schreibschutz).
- **Datensatz schreiben** – z. B. Zählerstände von Impulsadaptern setzen (BCD oder Ganzzahl, Speicher/Tarif/Untereinheit, Einheit und Auflösung) mit Vorschau der Telegrammbytes.
- **Eigenes Telegramm** – beliebiges Telegramm senden, Antworten werden entschlüsselt. Kann es einen Zähler ändern, prüft das Programm vorher, ob genau einer antwortet.
- **Netzwerk-Gateways** – Pegelwandler mit Netzwerkanschluss (M-Bus-Gateways, Seriell-Server) einmal eintragen, danach stehen sie in der Anschlussliste wie ein COM-Anschluss: transparent (TCP) oder RFC 2217, mit Verbindungstest. Siehe unten.
- **Adapter und Treiber** – alle COM-Anschlüsse und USB-Seriell-Adapter (CP210x, FTDI, CH340, PL2303 …) mit Treiberstand und Energiesparen; fehlende Treiber über Windows Update installieren, das Energiesparen des Adapters dauerhaft abschalten.
- **Fehlersuche** – wenn die Zentrale einen Zähler nicht findet oder die Leitung gestört ist: ein Assistent, der die Ursache Schritt für Schritt eingrenzt, ein Leitungstest, ein Verbindungstest mit Antwortzeiten und eine Prüfung der Baudraten am Bus. Die Ergebnisse nennen, was gemessen wurde, und spekulieren nicht: Wo die Messung nicht reicht, nennen sie den Versuch, der entscheidet. Steht die Abhilfe fest, gibt es einen Abhilfe-Knopf. Die Ergebnisse lassen sich als Bericht speichern (siehe unten).
- **Protokoll** aller gesendeten und empfangenen Bytes mit Zeitstempel.
- **Simulator** (Anschluss „SIM“) zum Ausprobieren ohne Zähler, mit zuschaltbaren Fehlerbildern (Störimpulse, Kurzschluss, lange Leitung, langsamer Zähler, falsche Baudrate, Wackelkontakt, einzelner Zähler, andere Zentrale fragt am Bus). Er enthält auch zwei Relay-Impulsadapter (PadPuls M2 an Adresse 11/12, PadPuls M1 an 13) und auf der Seite „Funkzähler“ fünf Funkzähler, drei davon verschlüsselt (der Schlüssel steht beim Markieren des Zählers im Feld).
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
| `1234FFFF` | Sekundäradresse mit Platzhaltern (`F`), nur zum Lesen |

## Schreiben

Bevor MBusConfBox einen Zähler ändert, fragt es unter der eingestellten Adresse nach. Geschrieben wird nur, wenn daraus ein eindeutiges Ziel folgt:

- **Primäradresse oder vollständige Sekundäradresse:** Kommt keine fehlerfreie Antwort zurück, etwa weil zwei Zähler dieselbe Adresse haben, schreibt es nicht.
- **Nicht sicher zu erkennen:** Bestätigt ein Gerät nur und liefert keine Daten, oder kommen mal gestörte, mal fehlerfreie Antworten, nennt MBusConfBox den Grund und fragt, ob es trotzdem senden soll.
- **Kennnummer ohne Hersteller, Version oder Medium:** Es wählt den Zähler, der antwortet, über seine vollständige Sekundäradresse aus.
- **Platzhalter (`F`) in der Kennnummer:** zum Schreiben nicht erlaubt.
- **254:** erst nach Rückfrage und nur, wenn genau ein Zähler antwortet. Hört er auf seine Sekundäradresse, geht der Befehl dorthin statt an 254.
- **Über ein Netzwerk-Gateway:** Zwei Antworten nacheinander müssen dieselbe Kennung nennen, denn viele Gateways melden gestörte Zeichen nicht.
- **255 (Rundruf):** erst nach Rückfrage. Kein Zähler bestätigt den Befehl; MBusConfBox meldet deshalb „gesendet, nicht bestätigt“.
- **Baudrate:** Antwortet mit der neuen Baudrate unter dieser Adresse schon ein anderes Gerät, wird nicht umgestellt. Danach prüft es, mit welcher Baudrate der Zähler antwortet.

Beim Impulsadapter muss außerdem genau das Gerät antworten, das zuletzt gelesen wurde.

Für „Eigenes Telegramm“ an die eingestellte Adresse gilt dasselbe, und das Programm setzt das FCB selbst. Bei Bytes, die unverändert hinausgehen, fragt es vorher nur Daten ab, denn ihr FCB bleibt, wie es eingegeben wurde. Antworten nachweislich mehrere Geräte, sendet es nicht; lässt es sich nicht sicher erkennen, fragt es, ob es trotzdem senden soll.

## USB-Pegelwandler

USB-Wandler wie der Relay M-Bus Micro-Master USB schickt Windows nach kurzer Ruhe in den Energiesparmodus; dabei fällt die Busspannung weg. MBusConfBox öffnet den gewählten Anschluss deshalb gleich beim Start und hält ihn offen, bis das Programm beendet wird (oder „Datei → Anschluss freigeben“). Nach dem Öffnen wartet es 2,5 s, bis die Busspannung steht. Meldet sich der Wandler beim Aufwachen neu an, öffnet es den Anschluss automatisch erneut.

Soll die Busspannung auch dann anbleiben, wenn MBusConfBox nicht läuft, hilft „Energiesparen ausschalten …“ auf der Seite **Adapter und Treiber**. Das entspricht dem Haken „Computer kann das Gerät ausschalten, um Energie zu sparen“ im Geräte-Manager; Windows fragt nach Administratorrechten, und derselbe Knopf erlaubt das Energiesparen wieder.

Der Micro-Master braucht den Treiber „Silicon Labs CP210x“. Fehlt er, taucht der Wandler nicht als COM-Anschluss auf; MBusConfBox meldet das im Protokoll und markiert die Seite **Adapter und Treiber** mit „(!)“. Dort sucht der Knopf „Treiber über Windows Update installieren“ den passenden Treiber, fragt nach und installiert ihn (Windows fragt nach Administratorrechten). Danach wird der neue Anschluss oben gewählt und geöffnet. Bietet Windows Update nichts an, führt „Herstellerseite“ zur Treiberseite des Chip-Herstellers. Die Liste aktualisiert sich von selbst, wenn ein Gerät angesteckt oder entfernt wird.

## Netzwerk-Gateways

Auf der Seite **Netzwerk-Gateways** Name, IP-Adresse oder Rechnername und Port des Gateways eintragen und die Betriebsart wählen:

- **Transparent (TCP)** – das Gateway reicht die Bytes unverändert durch. Baudrate und Parität (M-Bus: 8E1) stellt man im Gateway selbst ein, meist auf seiner Webseite; die Baudrate oben muss dazu passen. Über ein transparentes Gateway sucht und ändert MBusConfBox deshalb keine Baudrate eines Zählers – danach wäre er nicht mehr erreichbar. Optokopf-Wecken und RTS für induktive Köpfe gehen nicht.
- **RFC 2217** (Telnet mit COM-Port-Steuerung) – MBusConfBox stellt Baudrate und Parität selbst ein, wie an einem COM-Anschluss; Baudrate suchen und umstellen funktionieren. Beherrscht das Gateway kein RFC 2217 oder bestätigt es die Baudrate nicht, sagt das der Verbindungstest. Meldet es eine andere Baudrate als verlangt, öffnet MBusConfBox den Anschluss nicht.

„Verbindung testen“ baut nur die Verbindung auf (bei RFC 2217 mit Aushandlung) und trennt sie wieder; es fragt keinen Zähler ab. Ein Gateway wird für jeden Auftrag verbunden und danach wieder freigegeben, damit eine Zentrale oder ein anderes Programm es zwischendurch nutzen kann. Die Gateways stehen in `MBusConfBox.ini`.

## Relay-Impulsadapter

Die Seite **Impulsadapter (Relay)** liest den PadPuls an Anschluss und Adresse von oben. Schreiben geht erst danach: Hersteller, Version und Eingang übernimmt MBusConfBox aus der Antwort des Geräts, und vor dem Schreiben zeigt es eine Zusammenfassung mit den Telegrammbytes. Aus einer unvollständigen Antwort übernimmt es keine Einstellungen. Uhrzeit und Stichtag gehen von 2000 bis 2099. Mit Adresse 254 (nur ein Gerät am Bus) wählt „Eingang“, welcher Eingang eines PadPuls M2/M4 antwortet; mit einer Primär- oder Sekundäradresse antwortet der Eingang mit dieser Adresse.

**Schreibschutz** (0F 55): Danach nimmt das Gerät keine Einstellungen mehr an. Aufheben lässt er sich nur mit der Unprotect-Taste im verplombten Gehäuse – nicht über den Bus. MBusConfBox fragt vor dem Setzen nach und sperrt danach „Schreiben“ und „Monatswerte löschen“.

## Funkzähler (wM-Bus)

Funkstick anstecken, seinen Anschluss, den Stick-Typ und den Funkmodus wählen und den Empfang starten. Unterstützte Sticks: IMST iM871A (57600 Baud), Amber AMB8465 (9600 Baud) und CUL/nanoCUL mit culfw (38400 Baud). Modus „C1 und T1“ empfängt beide Arten; T1 nutzen viele Wasser- und Wärmezähler, C1 neuere OMS-Zähler. M-Bus-Aufträge laufen am anderen Anschluss währenddessen weiter.

Verschlüsselte Zähler brauchen den AES-Schlüssel des Zählers (32 Hexziffern, vom Lieferanten oder Messstellenbetreiber). **Die Schlüssel stehen im Klartext** in `MBusConfBox-wmbus.csv` neben der EXE (Kennnummer;Hersteller;Schlüssel;Name) – wer diese Datei lesen kann, kann diese Zähler entschlüsseln. Die Datei entsprechend aufbewahren.

## Fehlersuche

Die Seite **Fehlersuche** fragt über Anschluss, Baudrate und Adresse von oben – so, wie die Zentrale fragt. Für klare Ergebnisse die Zentrale abklemmen und den Pegelwandler möglichst nahe am Zähler anschließen.

- **Zähler wird nicht gefunden …** – lauscht 2 s auf der Leitung und fragt dann genau wie die Zentrale. Antwortet der Zähler nicht, sucht der Assistent weiter: die Adresse mit den anderen Baudraten, die Testadresse 254 (verrät bei einem einzelnen Zähler die echte Primäradresse), die Sekundäradresse ohne Hersteller/Version/Medium und wer überhaupt am Bus antwortet. Er erkennt unter anderem: falsche Baudrate, falsche Primäradresse, doppelt vergebene Adresse (neue Zähler haben oft alle Adresse 0), falscher Hersteller oder falsches Medium in der Sekundäradresse, zu langsame Antworten und Daten in mehreren Telegrammen. Antwortet der Zähler einwandfrei, sagt er das – dann liegt die Ursache bei der Zentrale oder auf der Leitung dorthin, und er nennt die Schritte, die beides trennen.
- **Leitung prüfen** – lauscht, ohne zu senden, 5 s bis 8 Stunden. Ruhe ist gut. Kommen Zeichen ohne Anfrage, unterscheidet der Test vollständige Telegramme eines anderen Masters, Störzeichen und Pegel 0 (Anteil an der Zeit, längstes Stück). Er nennt, was gemessen wurde, und die Schritte, die die Ursache eingrenzen – ob ein Pegel 0 vom Bus oder vom Pegelwandler kommt, zeigt zum Beispiel der Test ohne Bus. Jede Störung steht mit Uhrzeit im Protokoll.
- **Verbindung testen** – 10 bis 200 Abfragen ohne Wiederholung: Trefferquote, Fehlerarten (keine Antwort, Paritäts-/Rahmenfehler, Prüfsumme, weitere Zeichen oder ein zweites Telegramm nach der Antwort, Pegel 0 statt Antwort) und Antwortzeit kürzeste/mittlere/längste gegen die Grenze der Norm. Auf Wunsch Vergleich von 300, 2400 und 9600 Baud – dazu wird der Zähler vorübergehend umgestellt und danach zurückgestellt.
- **Baudraten am Bus** – fragt mit jeder Baudrate, wer antwortet; zeigt Zähler mit verschiedenen Baudraten an einem Bus.
- **Abhilfe** – je nach Ergebnis: Baudrate des Zählers umstellen, Primäradresse vergeben, richtige Sekundäradresse übernehmen oder die passende Bus-Suche starten. Was einen Zähler ändert, fragt vorher nach.
- **Bericht speichern …** – alle Ergebnisse mit Erklärung, Einstellungen, Adapter und Protokoll als Textdatei, z. B. für den Installateur.

Was keine Software kann: Busspannung oder Strom messen. Auch mithören bei einer laufenden Zentrale geht mit dem Micro-Master nicht (er ist selbst ein Master). Der Bericht nennt, was mit dem Messgerät zu prüfen ist.

## Portabel

Läuft unter Windows 7 SP1, 8.1, 10 und 11 (64 Bit); die dunkle Darstellung braucht Windows 10 ab Version 1809. Keine Installation. Einstellungen und Gateways liegen in `MBusConfBox.ini`, die Zählerliste in `MBusConfBox-meters.csv`, der Verlauf in `MBusConfBox-history.csv` und die Funkschlüssel in `MBusConfBox-wmbus.csv`, alle neben der EXE. Keine Aktualisierungsprüfung, keine Telemetrie. Netzwerkverbindungen gehen nur zu den eingetragenen Gateways; ins Internet geht nur die Treibersuche über Windows Update, und nur auf Knopfdruck.

## Herkunft

Eigene Entwicklung (Clean-Room). Ablauf und Zeitverhalten (Antwortzeit, Wiederholungen, FCB, Optokopf-Wecken), die Relay-Herstellerbefehle und die PadPuls-Einstellungen wurden aus einer Analyse des Programms MBConf abgeleitet; es wurde kein fremder Code übernommen. Funk-M-Bus folgt EN 13757-4/-7 und der OMS-Spezifikation; einige Beispiel-Funktelegramme im Simulator stammen aus den Testdaten des Open-Source-Projekts wmbusmeters.

**Nicht getestet mit echten Zählern** – geprüft ist das Programm bisher nur gegen die eingebauten Simulatoren (354 automatische Prüfungen). Das gilt auch für Netzwerk-Gateways, Relay-Impulsadapter und Funksticks: Keines davon wurde bisher mit echter Hardware ausprobiert. Vor dem Schreiben an wichtigen Zählern erst lesen und die Werte vergleichen.

## Bauen

Visual Studio 2026 (Build Tools) mit C++-Werkzeugen, dann `build.bat`. Ergebnis: `build\bin\MBusConfBox.exe`, dazu das Prüfprogramm `build\test\mbuscli.exe` (`mbuscli selftest`; `mbuscli selftest ?` nennt die Gruppen, die sich auch einzeln und gleichzeitig starten lassen). Nach dem Linken prüft `tools\check_imports.ps1`, dass die EXE nur Windows-Funktionen benutzt, die es schon unter Windows 7 gibt (Liste: `tools\win7-imports.txt`).

## Lizenz

MIT, © 2026 justbox
