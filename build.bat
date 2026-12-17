@echo off
rem MBusConfBox bauen: build\bin\MBusConfBox.exe (portabel, eine Datei) und build\test\mbuscli.exe
rem Voraussetzung: Visual Studio 2026 (v18) mit C++.
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
for %%d in (build build\obj build\obj\gui build\obj\cli build\bin build\test) do if not exist %%d mkdir %%d

if not exist src\app.ico powershell -NoProfile -ExecutionPolicy Bypass -File tools\make_icon.ps1 || exit /b 1

rem /PDBALTPATH:%%_PDB%% speichert nur den Dateinamen der PDB in der EXE, keinen lokalen Pfad (Benutzername).
set "CFLAGS=/nologo /std:c++20 /O2 /EHsc /W3 /MT /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /Zc:__cplusplus /Zi"
set "CORE=src\mbus.cpp src\master.cpp src\port.cpp src\sim.cpp src\drivers.cpp src\meters.cpp src\diag.cpp src\net.cpp src\aes.cpp src\wmbus.cpp src\stick.cpp src\relay.cpp"

rem ---- Pruefwerkzeug ----
cl %CFLAGS% /Fobuild\obj\cli\ /Fdbuild\obj\cli\ /Fe"build\test\mbuscli.exe" tools\mbuscli.cpp %CORE% ^
   /link /SUBSYSTEM:CONSOLE /MACHINE:X64 /DEBUG /PDBALTPATH:%%_PDB%% /OPT:REF /OPT:ICF /PDB:build\obj\cli\mbuscli.pdb setupapi.lib advapi32.lib cfgmgr32.lib ole32.lib oleaut32.lib shell32.lib ws2_32.lib bcrypt.lib || exit /b 1

rem ---- Oberflaeche ----
if exist src\main.cpp (
   rc /nologo /fo build\obj\gui\app.res src\app.rc || exit /b 1
   cl %CFLAGS% /Fobuild\obj\gui\ /Fdbuild\obj\gui\ /Fe"build\bin\MBusConfBox.exe" src\main.cpp src\theme.cpp %CORE% build\obj\gui\app.res ^
      /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /MANIFEST:NO /DEBUG /PDBALTPATH:%%_PDB%% /OPT:REF /OPT:ICF /PDB:build\obj\gui\MBusConfBox.pdb user32.lib gdi32.lib comctl32.lib ^
      shell32.lib comdlg32.lib advapi32.lib ole32.lib oleaut32.lib uxtheme.lib dwmapi.lib shlwapi.lib setupapi.lib cfgmgr32.lib ws2_32.lib bcrypt.lib || exit /b 1
   rem Laeuft die EXE noch unter Windows 7? Jede importierte Windows-Funktion muss in tools\win7-imports.txt stehen.
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\check_imports.ps1 -Exe build\bin\MBusConfBox.exe -List tools\win7-imports.txt || exit /b 1
)

echo BUILD OK: %~dp0build\bin
