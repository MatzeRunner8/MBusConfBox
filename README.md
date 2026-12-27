# MBusConfBox

Small portable Windows tool to **read and configure M-Bus meters** (EN 13757-2/-3) via a level converter (M-Bus master), a network gateway or an optical probe – plus **Relay pulse adapters** and **wireless M-Bus meters** (EN 13757-4) via a USB radio stick.

**Download:** portable version under [Releases](https://github.com/MatzeRunner8/MBusConfBox/releases).
Deutsch: [README.de.md](README.de.md)

Version 1.6.3 (build 24)

## Features

- **Read** – all records in plain text: quantity, value, unit, function, storage, tariff, subunit and raw bytes. Multi-telegram replies are fetched completely. Besides the variable data structure it understands the fixed one of older meters, with units and due-date values. Copy or save as CSV.
- **Scan bus** – primary addresses 0–250 or secondary addresses with wildcard search (e.g. `FFFFFFFF`, `1234FFFF`), optionally one manufacturer only. Double-click takes over the address, “Add to meter list” takes over the results. If the reply of an address is garbled, for example because several meters answer there, the result says so and cannot be taken over as an address. Also finds the **baud rate** of a meter (300 to 38400 baud).
- **Meter list** – your meters with name, location, address and baud rate, stored in `MBusConfBox-meters.csv` next to the EXE (also editable in Excel). “Read all” reads them one after the other into one table: meter reading, due-date value and due date, meter time and status per meter. If a meter does not answer, the other baud rates are tried and the list is corrected. If a different meter than the one entered answers at the address, the status says so, and the list only changes if you confirm. Save the reading as CSV for Excel, one row per meter or one row per value. The columns “Success” and “Reply time” count every telegram of the session – in continuous mode they reveal meters with a bad connection.
- **Cyclic reading** – reads the meter list every 1 minute to 24 hours, on the full minute, quarter hour or hour, and appends every reading to a history file (`MBusConfBox-history.csv`, CSV for Excel) – e.g. to watch consumption or flow temperature over days. While it runs, the PC does not go to sleep. Continuous reading stays on the port that was selected at the start: if the port is missing, the missed reading is entered in the history with time and reason. Once a COM port is back, the reading is made up for; with a gateway, reading continues at the next scheduled time. If the file is open in Excel, the rows are added as soon as it is closed again, at the latest on exit to a file of their own. Sample values from the simulator go to a separate history file (`MBusConfBox-history-Simulator.csv`), never between real readings.
- **Radio meters (wM-Bus)** – receives wireless M-Bus meters with a USB stick (IMST iM871A, Amber AMB8465 or CUL with culfw) in mode C1, T1 or S1: ID, manufacturer, device, meter reading, encryption, signal strength and all records. Decrypts AES-128 (OMS security modes 5 and 7, AES-CTR of the ELL) with one key per meter; compact telegrams (e.g. Kamstrup) are decoded once a full telegram of the meter has arrived. Paste a telegram from another program as hex to decode it; save the list as CSV. See below.
- **Address and ID** – change primary address, ID, manufacturer, version, medium and baud rate of the meter. See “Writing” below.
- **Pulse adapters (Relay)** – reads and configures Relay PadPuls M1, M2 and M4: primary address, ID, medium, unit, counter reading, pulse value as a fraction (e.g. 5/2 × 1 l), tariff A/B, extended pulse sampling, device clock and next due date; freeze values, short/long telegram, erase monthly values, write protection. Shows the device clock, due-date value, serial number and monthly values. See below.
- **Commands** – SND_NKE, application reset with subcode, deselect; manufacturer commands for Relay pulse adapters (freeze values, long/short telegram, write protection).
- **Write record** – e.g. set counter values of pulse adapters (BCD or integer, storage/tariff/subunit, unit and resolution) with a preview of the telegram bytes.
- **Own telegram** – send any telegram; replies are decoded. If it can change a meter, the program first checks whether exactly one answers.
- **Network gateways** – level converters with a network port (M-Bus gateways, serial device servers) are entered once and then appear in the port list like a COM port: transparent TCP or RFC 2217, with a connection test. See below.
- **Adapters and drivers** – all COM ports and USB serial adapters (CP210x, FTDI, CH340, PL2303 …) with their driver state and power saving; install missing drivers via Windows Update, turn off the adapter’s power saving permanently.
- **Troubleshooting** – when the central unit does not find a meter or the line is disturbed: an assistant that narrows down the cause step by step, a line test, a connection test with reply times and a check of the baud rates on the bus. Results state what was measured and do not speculate: where the measurement is not enough, they name the test that decides. Where the remedy is clear, there is a remedy button. Results can be saved as a report (see below).
- **Log** of all sent and received bytes with timestamps.
- **Simulator** (port “SIM”) to try it without a meter, with switchable faults (interference, short circuit, long line, slow meter, wrong baud rate, loose contact, single meter, another central unit asking on the bus). It also contains two Relay pulse adapters (PadPuls M2 at addresses 11/12, PadPuls M1 at 13) and, on the page “Radio meters”, five radio meters, three of them encrypted (the key is filled in when you select the meter).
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
| `1234FFFF` | secondary address with wildcards (`F`), for reading only |

## Writing

Before MBusConfBox changes a meter, it asks at the address you entered. It only writes if the answer leaves one clear target:

- **Primary address or complete secondary address:** if no error-free reply comes back, for example because two meters share the address, it does not write.
- **Cannot be told for certain:** if a device only acknowledges and sends no data, or if garbled and clean replies alternate, MBusConfBox gives the reason and asks whether to send anyway.
- **ID without manufacturer, version or medium:** it selects the meter that answers by its complete secondary address.
- **Wildcards (`F`) in the ID:** not allowed for writing.
- **254:** only after asking you, and only if exactly one meter answers. If that meter reacts to its secondary address, the command goes there instead of to 254.
- **Through a network gateway:** two replies in a row must give the same identification, because many gateways do not report garbled characters.
- **255 (broadcast):** only after asking you. No meter acknowledges the command, so MBusConfBox reports “sent, not confirmed”.
- **Baud rate:** if another device already answers at this address at the new baud rate, the meter is not switched. Afterwards it checks which baud rate the meter answers at.

For pulse adapters, the device that was read last must be the one that answers.

The same applies to “Own telegram” when it goes to the address you entered, and the program sets the FCB itself. For bytes sent unchanged it only requests data beforehand, because their FCB stays as entered. If several devices are proven to answer, it does not send; if that cannot be told for certain, it asks whether to send anyway.

## USB level converters

Windows puts USB converters such as the Relay M-Bus Micro-Master USB into power saving after a short idle time, which switches off the bus voltage. MBusConfBox therefore opens the selected port right at start and keeps it open until the program exits (or “File → Release port”). After opening it waits 2.5 s for the bus voltage. If the converter re-registers while waking up, it opens the port again automatically.

To keep the bus voltage on even when MBusConfBox is not running, use “Turn off power saving …” on the page **Adapters and drivers**. This is the same as the box “Allow the computer to turn off this device to save power” in Device Manager; Windows asks for administrator rights, and the same button allows power saving again.

The Micro-Master needs the “Silicon Labs CP210x” driver. Without it the converter does not show up as a COM port; MBusConfBox reports this in the log and marks the page **Adapters and drivers** with “(!)”. There the button “Install driver via Windows Update” finds the matching driver, asks and installs it (Windows asks for administrator rights). Afterwards the new port is selected and opened. If Windows Update offers nothing, “Manufacturer page” leads to the chip maker’s driver page. The list updates by itself when a device is plugged in or removed.

## Network gateways

Enter name, IP address or host name and port of the gateway on the page **Network gateways** and choose the mode:

- **Transparent (TCP)** – the gateway passes the bytes through unchanged. Baud rate and parity (M-Bus: 8E1) are set in the gateway itself, usually on its web page; the baud rate above must match it. Over a transparent gateway MBusConfBox therefore neither searches nor changes the baud rate of a meter – afterwards the meter would no longer be reachable. Optical probe wake-up and RTS for inductive heads are not possible.
- **RFC 2217** (Telnet with COM port control) – MBusConfBox sets baud rate and parity itself, as on a COM port; baud rate search and change work. If the gateway does not support RFC 2217 or does not confirm the baud rate, the connection test says so. If it reports a different baud rate than requested, MBusConfBox does not open the port.

“Test connection” only connects (with negotiation for RFC 2217) and disconnects again; it does not ask any meter. A gateway is connected for each job and released afterwards, so that a central unit or another program can use it in between. The gateways are stored in `MBusConfBox.ini`.

## Relay pulse adapters

The page **Pulse adapters (Relay)** reads the PadPuls at the port and address above. Writing is only possible afterwards: manufacturer, version and input are taken from the device’s reply, and before writing MBusConfBox shows a summary with the telegram bytes. It takes no settings from an incomplete reply. Clock and due date range from 2000 to 2099. With address 254 (only one device on the bus) “Input” selects which input of a PadPuls M2/M4 answers; with a primary or secondary address, the input with that address answers.

**Write protection** (0F 55): afterwards the device accepts no settings any more. It can only be removed with the Unprotect button inside the sealed housing – not via the bus. MBusConfBox asks before setting it and then locks “Write” and “Erase monthly values”.

## Radio meters (wM-Bus)

Plug in the radio stick, choose its port, the stick type and the radio mode, and start reception. Supported sticks: IMST iM871A (57600 baud), Amber AMB8465 (9600 baud) and CUL/nanoCUL with culfw (38400 baud). Mode “C1 and T1” receives both kinds; T1 is used by many water and heat meters, C1 by newer OMS meters. M-Bus jobs keep running on the other port in the meantime.

Encrypted meters need the AES key of the meter (32 hex digits, from the supplier or meter operator). **The keys are stored in plain text** in `MBusConfBox-wmbus.csv` next to the EXE (ID;manufacturer;key;name) – anyone who can read this file can decrypt these meters. Keep the file accordingly.

## Troubleshooting

The page **Troubleshooting** asks via the port, baud rate and address above – the way the central unit asks. For clear results, disconnect the central unit and connect the level converter as close to the meter as possible.

- **Meter is not found …** – listens to the line for 2 s, then asks exactly like the central unit. If the meter does not answer, it keeps looking: the address at the other baud rates, the test address 254 (reveals the real primary address of a single meter), the secondary address without manufacturer/version/medium, and who answers on the bus at all. It recognises among others: wrong baud rate, wrong primary address, the same address used twice (new meters often all have address 0), wrong manufacturer or medium in the secondary address, meters that answer too slowly, and data spread over several telegrams. If the meter answers fine, it says so – then the cause is on the side of the central unit or the line to it, and it names the steps that tell the two apart.
- **Check line** – listens without sending, from 5 s to 8 hours. Silence is good. If characters arrive without a request, the test tells complete telegrams of another master, interference and level 0 (share of the time, longest stretch) apart. It states what was measured and the steps that narrow down the cause – whether a level 0 comes from the bus or from the level converter is shown, for example, by the test without the bus. Every burst is logged with its time.
- **Test connection** – 10 to 200 requests without retries: success rate, kinds of errors (no reply, parity/framing errors, checksum, extra characters or a second telegram after the reply, level 0 instead of a reply) and reply time min/avg/max against the limit of the standard. Optionally compares 300, 2400 and 9600 baud – the meter is switched temporarily and switched back afterwards.
- **Baud rates on the bus** – asks at every baud rate who answers; shows meters with different baud rates on one bus.
- **Remedy** – depending on the result: switch the meter's baud rate, assign the primary address, take over the correct secondary address, or start the matching bus scan. Anything that changes a meter asks first.
- **Save report …** – all results with explanations, settings, adapter and log as a text file, e.g. for the installer.

What software cannot do: measure bus voltage or current. The Micro-Master cannot listen in on a running central unit either (it is a master itself). The report lists what to check with a multimeter.

## Portable

Runs on Windows 7 SP1, 8.1, 10 and 11 (64-bit); dark mode needs Windows 10 version 1809 or later. No installation. Settings and gateways are stored in `MBusConfBox.ini`, the meter list in `MBusConfBox-meters.csv`, the history in `MBusConfBox-history.csv` and the radio keys in `MBusConfBox-wmbus.csv`, all next to the EXE. No update check, no telemetry. Network connections go only to the gateways you enter; the driver search via Windows Update goes online only when you click it.

## Origin

Own development (clean room). Procedure and timing (reply timeout, retries, FCB, optical wake-up), the Relay manufacturer commands and the PadPuls settings were derived from an analysis of the program MBConf; no third-party code was copied. Wireless M-Bus follows EN 13757-4/-7 and the OMS specification; some sample radio telegrams in the simulator come from the test data of the open-source project wmbusmeters.

**Not tested with real meters** – so far it has only been checked against the built-in simulators (354 automatic checks). This also applies to network gateways, Relay pulse adapters and radio sticks: none of them has been tried with real hardware yet. Read first and compare before writing to important meters.

## Build

Visual Studio 2026 (Build Tools) with C++ tools, then `build.bat`. Output: `build\bin\MBusConfBox.exe` plus the test tool `build\test\mbuscli.exe` (`mbuscli selftest`; `mbuscli selftest ?` lists the groups, which can also be run one at a time or in parallel). After linking, `tools\check_imports.ps1` checks that the EXE only uses Windows functions that Windows 7 already has (list: `tools\win7-imports.txt`).

## License

MIT, © 2026 justbox
