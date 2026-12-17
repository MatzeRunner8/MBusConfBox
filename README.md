# MBusConfBox

Small portable Windows tool to **read and configure M-Bus meters** (EN 13757-2/-3) via a level converter (M-Bus master) or an optical probe.

**Download:** portable version under [Releases](https://github.com/MatzeRunner8/MBusConfBox/releases).
Deutsch: [README.de.md](README.de.md)

Version 1.4.1 (build 7)

## Features

- **Read** – all records in plain text: quantity, value, unit, function, storage, tariff, subunit and raw bytes. Multi-telegram replies are fetched completely. Copy or save as CSV.
- **Scan bus** – primary addresses 0–250 or secondary addresses with wildcard search (e.g. `FFFFFFFF`, `1234FFFF`), optionally one manufacturer only. Double-click takes over the address, “Add to meter list” takes over the results. Also finds the **baud rate** of a meter (300 to 38400 baud).
- **Meter list** – your meters with name, location, address and baud rate, stored in `MBusConfBox-meters.csv` next to the EXE (also editable in Excel). “Read all” reads them one after the other into one table: meter reading, due-date value and due date, meter time and status per meter. If a meter does not answer, the other baud rates are tried and the list is corrected. Save the reading as CSV for Excel, one row per meter or one row per value. The columns “Success” and “Reply time” count every telegram of the session – in continuous mode they reveal meters with a bad connection.
- **Cyclic reading** – reads the meter list every 1 minute to 24 hours, on the full minute, quarter hour or hour, and appends every reading to a history file (`MBusConfBox-history.csv`, CSV for Excel) – e.g. to watch consumption or flow temperature over days. While it runs, the PC does not go to sleep. If the file is open in Excel, the rows are added as soon as it is closed again; nothing is lost.
- **Address and ID** – change primary address, ID, manufacturer, version, medium and baud rate of the meter.
- **Commands** – SND_NKE, application reset with subcode, deselect; manufacturer commands for Relay pulse adapters (freeze values, long/short telegram, write protection).
- **Write record** – e.g. set counter values of pulse adapters (BCD or integer, storage/tariff/subunit, unit and resolution) with a preview of the telegram bytes.
- **Own telegram** – send any telegram; replies are decoded.
- **Adapters and drivers** – all COM ports and USB serial adapters (CP210x, FTDI, CH340, PL2303 …) with their driver state and power saving; install missing drivers via Windows Update, turn off the adapter’s power saving permanently.
- **Troubleshooting** – when the central unit does not find a meter or the line is disturbed: an assistant that looks for the cause step by step, a line test, a connection test with reply times and a check of the baud rates on the bus. Results come with an explanation and a remedy button, and can be saved as a report (see below).
- **Log** of all sent and received bytes with timestamps.
- **Simulator** (port “SIM”) to try it without a meter, with switchable faults (interference, short circuit, long line, slow meter, wrong baud rate, loose contact, single meter).
- ZVEI optical probe (0x55 wake-up), inductive head (RTS off), retries and extra wait time.
- German/English, light/dark.

## Addresses

| Input | Meaning |
|---|---|
| `0` … `250` | primary address |
| `254` | test address – every meter answers, use with one device only |
| `255` | broadcast without reply, commands only |
| `12345678` | secondary address (ID) |
| `12345678 ABC 01 07` | secondary address with manufacturer, version, medium (`*` = any) |

## USB level converters

Windows puts USB converters such as the Relay M-Bus Micro-Master USB into power saving after a short idle time, which switches off the bus voltage. MBusConfBox therefore opens the selected port right at start and keeps it open until the program exits (or “File → Release port”). After opening it waits 2.5 s for the bus voltage. If the converter re-registers while waking up, it opens the port again automatically.

To keep the bus voltage on even when MBusConfBox is not running, use “Turn off power saving …” on the page **Adapters and drivers**. This is the same as the box “Allow the computer to turn off this device to save power” in Device Manager; Windows asks for administrator rights, and the same button allows power saving again.

The Micro-Master needs the “Silicon Labs CP210x” driver. Without it the converter does not show up as a COM port; MBusConfBox reports this in the log and marks the page **Adapters and drivers** with “(!)”. There the button “Install driver via Windows Update” finds the matching driver, asks and installs it (Windows asks for administrator rights). Afterwards the new port is selected and opened. If Windows Update offers nothing, “Manufacturer page” leads to the chip maker’s driver page. The list updates by itself when a device is plugged in or removed.

## Troubleshooting

The page **Troubleshooting** asks via the port, baud rate and address above – the way the central unit asks. For clear results, disconnect the central unit and connect the level converter as close to the meter as possible.

- **Meter is not found …** – listens to the line for 2 s, then asks exactly like the central unit. If the meter does not answer, it keeps looking: the address at the other baud rates, the test address 254 (reveals the real primary address of a single meter), the secondary address without manufacturer/version/medium, and who answers on the bus at all. It recognises among others: wrong baud rate, wrong primary address, the same address used twice (new meters often all have address 0), wrong manufacturer or medium in the secondary address, meters that answer too slowly, and data spread over several telegrams. If the meter answers fine, it says so – then the cause is on the side of the central unit or the line to it.
- **Check line** – listens without sending, from 5 s to 8 hours. Silence is good; characters without a request mean interference (pumps, frequency converters, loose contact, a second master); a permanent 0 level means a short circuit or overload. Every burst is logged with its time.
- **Test connection** – 10 to 200 requests without retries: success rate, kinds of errors (no reply, parity/framing errors, checksum, several devices answering) and reply time min/avg/max against the limit of the standard. Optionally compares 300, 2400 and 9600 baud – the meter is switched temporarily and switched back afterwards.
- **Baud rates on the bus** – asks at every baud rate who answers; shows meters with different baud rates on one bus.
- **Remedy** – depending on the result: switch the meter's baud rate, assign the primary address, take over the correct secondary address, or start the matching bus scan. Anything that changes a meter asks first.
- **Save report …** – all results with explanations, settings, adapter and log as a text file, e.g. for the installer.

What software cannot do: measure bus voltage or current. The Micro-Master cannot listen in on a running central unit either (it is a master itself). The report lists what to check with a multimeter.

## Portable

Runs on Windows 7 SP1, 8.1, 10 and 11 (64-bit); dark mode needs Windows 10 version 1809 or later. No installation. Settings are stored in `MBusConfBox.ini`, the meter list in `MBusConfBox-meters.csv` and the history in `MBusConfBox-history.csv`, all next to the EXE. No update check, no telemetry. Only the driver search via Windows Update goes online, and only when you click it.

## Origin

Own development (clean room). Procedure and timing (reply timeout, retries, FCB, optical wake-up) and the Relay manufacturer commands were derived from an analysis of the program MBConf; no third-party code was copied.

**Not tested with real meters** – so far it has only been checked against the built-in simulator (109 automatic checks). Read first and compare before writing to important meters.

## Build

Visual Studio 2026 (Build Tools) with C++ tools, then `build.bat`. Output: `build\bin\MBusConfBox.exe` plus the test tool `build\test\mbuscli.exe` (`mbuscli selftest`). After linking, `tools\check_imports.ps1` checks that the EXE only uses Windows functions that Windows 7 already has (list: `tools\win7-imports.txt`).

## License

MIT, © 2026 justbox
