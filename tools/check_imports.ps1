# MBusConfBox - prueft die Importe der fertigen EXE gegen tools\win7-imports.txt
#
# Die Liste enthaelt nur Funktionen, die es schon unter Windows 7 SP1 gibt. Eine neue Funktion bricht
# den Bau ab: erst nachsehen, ab welcher Windows-Version es sie gibt; dann in die Liste aufnehmen oder
# (wenn es sie erst spaeter gibt) mit GetProcAddress laden und einen Ausweichweg vorsehen.
# Aufruf aus build.bat (dumpbin muss im PATH sein, also nach vcvars64.bat).
param([Parameter(Mandatory = $true)][string]$Exe, [Parameter(Mandatory = $true)][string]$List)

$allowed = @{}
foreach ($l in Get-Content -LiteralPath $List) {
    $s = $l.Trim()
    if ($s -eq '' -or $s.StartsWith(';')) { continue }
    $allowed[$s.ToUpperInvariant()] = $true
}

$dll = $null
$found = New-Object System.Collections.Generic.List[string]
foreach ($l in (& dumpbin /nologo /imports $Exe)) {
    if ($l -match '^\s*Summary\s*$') { break }
    if ($l -match '^\s{4}(\S+\.dll)\s*$') { $dll = $Matches[1].ToUpperInvariant(); continue }
    if (-not $dll) { continue }
    if ($l -match '^\s+[0-9A-Fa-f]+\s+([A-Za-z_][A-Za-z0-9_@$?]*)\s*$') { $found.Add($dll + '!' + $Matches[1]) | Out-Null; continue }
    if ($l -match '^\s+Ordinal\s+(\d+)\s*$') { $found.Add($dll + '!Ordinal' + $Matches[1]) | Out-Null }
}
if ($found.Count -lt 50) { Write-Host "check_imports: Importe nicht lesbar ($($found.Count))"; exit 1 }

$new = @($found | Where-Object { -not $allowed.ContainsKey($_.ToUpperInvariant()) } | Sort-Object -Unique)
if ($new.Count -gt 0) {
    Write-Host ''
    Write-Host 'Neue Windows-Funktionen in der EXE (nicht in tools\win7-imports.txt):'
    foreach ($n in $new) { Write-Host "   $n" }
    Write-Host 'Pruefen, ab welcher Windows-Version es sie gibt. Erst ab Windows 8/10: mit GetProcAddress laden.'
    Write-Host 'Schon unter Windows 7 SP1 vorhanden: in tools\win7-imports.txt aufnehmen.'
    exit 1
}
Write-Host "Importe geprueft: $($found.Count) Funktionen, alle schon unter Windows 7 vorhanden."
exit 0
