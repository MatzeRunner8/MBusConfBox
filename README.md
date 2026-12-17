# MBusConfBox

Small portable Windows tool to **read and configure M-Bus meters** (EN 13757-2/-3) via a level converter (M-Bus master) or an optical probe.

**Download:** portable version under [Releases](https://github.com/MatzeRunner8/MBusConfBox/releases).
Deutsch: [README.de.md](README.de.md)

Version 1.3.0 (build 5)

## Features

- **Read** – all records in plain text: quantity, value, unit, function, storage, tariff, subunit and raw bytes. Multi-telegram replies are fetched completely. Copy or save as CSV.
- **Scan bus** – primary addresses 0–250 or secondary addresses with wildcard search (e.g. `FFFFFFFF`, `1234FFFF`), optionally one manufacturer only. Double-click takes over the address, “Add to meter list” takes over the results. Also finds the **baud rate** of a meter (300 to 38400 baud).
- **Meter list** – your meters with name, location, address and baud rate, stored in `MBusConfBox-meters.csv` next to the EXE (also editable in Excel). “Read all” reads them one after the other into one table: meter reading, due-date value and due date, meter time and status per meter. If a meter does not answer, the other baud rates are tried and the list is corrected. Save the reading as CSV for Excel, one row per meter or one row per value.
- **Cyclic reading** – reads the meter list every 1 minute to 24 hours, on the full minute, quarter hour or hour, and appends every reading to a history file (`MBusConfBox-history.csv`, CSV for Excel) – e.g. to watch consumption or flow temperature over days. While it runs, the PC does not go to sleep. If the file is open in Excel, the rows are added as soon as it is closed again; nothing is lost.
- **Address and ID** – change primary address, ID, manufacturer, version, medium and baud rate of the meter.
- **Commands** – SND_NKE, application reset with subcode, deselect; manufacturer commands for Relay pulse adapters (freeze values, long/short telegram, write protection).
- **Write record** – e.g. set counter values of pulse adapters (BCD or integer, storage/tariff/subunit, unit and resolution) with a preview of the telegram bytes.
- **Own telegram** – send any telegram; replies are decoded.
- **Adapters and drivers** – all COM ports and USB serial adapters (CP210x, FTDI, CH340, PL2303 …) with their driver state and power saving; install missing drivers via Windows Update, turn off the adapter’s power saving permanently.
- **Log** of all sent and received bytes with timestamps.
- **Simulator** (port “SIM”) to try it without a meter.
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

## Portable

No installation. Settings are stored in `MBusConfBox.ini`, the meter list in `MBusConfBox-meters.csv` and the history in `MBusConfBox-history.csv`, all next to the EXE. No update check, no telemetry. Only the driver search via Windows Update goes online, and only when you click it.

## Origin

Own development (clean room). Procedure and timing (reply timeout, retries, FCB, optical wake-up) and the Relay manufacturer commands were derived from an analysis of the program MBConf; no third-party code was copied.

**Not tested with real meters** – so far it has only been checked against the built-in simulator (79 automatic checks). Read first and compare before writing to important meters.

## Build

Visual Studio 2026 (Build Tools) with C++ tools, then `build.bat`. Output: `build\bin\MBusConfBox.exe` plus the test tool `build\test\mbuscli.exe` (`mbuscli selftest`).

## License

MIT, © 2026 justbox
