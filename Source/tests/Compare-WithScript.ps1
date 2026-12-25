# Loads the same files with Update-RepairSource.ps1 (side A) and forge_cli.exe (side B) into two new repair sources and
# compares the results. Exit code 1 on any difference. Needs PowerShell 7 (pwsh), a build, and 60 GB free.
# Without -Files it loads nothing and only compares what an earlier run left in Root.
#   .\Source\tests\Compare-WithScript.ps1 -Files D:\install.wim, D:\patch.msu
#Requires -Version 7
param([string[]]$Files, [string]$Root = 'C:\ForgeTest\Compare')
$ErrorActionPreference = 'Stop'
$live = 'C:\_batch\RepairSource'
$cli = "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe"
$Root = [IO.Path]::GetFullPath($Root, $PWD.ProviderPath).TrimEnd('\')
if ($Root -notmatch '^[a-z]:\\') { throw "Root must be a folder on a local drive: $Root" }
if ("$Root\".StartsWith("$live\", 'OrdinalIgnoreCase')) { throw "Root is inside $live, which is in use." }
$problems = [Collections.Generic.List[string]]::new()

function Invoke-Load([string]$Side, [string]$File) {
    $to = "$Root\$Side\WinSxS"
    Write-Host "`n[$Side] $File"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    # Always with -Destination: without it the script writes to the repair source in use
    $out = if ($Side -eq 'A') { pwsh -NoProfile -NonInteractive -File "$live\Update-RepairSource.ps1" $File -Destination $to 2>&1 }
    else { & $cli $File -Destination $to 2>&1 }
    $code = $LASTEXITCODE
    $out = $out | ForEach-Object { "$_" -replace '\x1b\[[\d;]*m' }
    $out | Add-Content "$Root\$Side.log"
    $out | Out-Host
    if ($code) { throw "Side $Side could not load $File (exit code $code)." }
    $clock.Elapsed
}

# Every file and folder: path in WinSxS -> size and SHA-256
function Get-Listing([string]$Side) {
    $store = "\\?\$Root\$Side\WinSxS"
    $dir = [IO.DirectoryInfo]::new($store)
    $all = $dir.GetFiles('*', 'AllDirectories')
    $n = [Environment]::ProcessorCount
    $lines = 0..($n - 1) | ForEach-Object -ThrottleLimit $n -Parallel {
        $all = $using:all; $cut = ($using:store).Length + 1
        for ($i = $_; $i -lt $all.Count; $i += $using:n) {
            $f = $all[$i]
            $hash = try { $s = [IO.File]::OpenRead($f.FullName); try { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($s)) } finally { $s.Dispose() } } catch { 'UNREADABLE' }
            "$($f.FullName.Substring($cut))`t$($f.Length)`t$hash"
        }
    }
    $folders = $dir.GetDirectories('*', 'AllDirectories')
    $lines = @($lines) + @($folders | ForEach-Object { "$($_.FullName.Substring($store.Length + 1))\`t`tfolder" })
    [IO.File]::WriteAllLines("$Root\$Side-files.txt", [string[]]$lines)
    $map = [Collections.Generic.Dictionary[string, string]]::new()    # upper and lower case count as different
    foreach ($l in $lines) { $at = $l.IndexOf("`t"); $map[$l.Substring(0, $at)] = $l.Substring($at + 1) }
    Write-Host ('[{0}] {1} files, {2} folders, {3:N2} GB' -f $Side, $all.Count, $folders.Count, (($all | Measure-Object Length -Sum).Sum / 1GB))
    if (-not $all.Count) { $problems.Add("side $Side is empty") }
    if ($map.Count -ne $all.Count + $folders.Count) { $problems.Add("side ${Side}: only $($map.Count) of $($all.Count + $folders.Count) files and folders were compared") }
    , $map
}

if ($Files) {
    $Files = (Get-Item -LiteralPath $Files).FullName
    foreach ($s in 'A', 'B') { if (Test-Path "$Root\$s*") { throw "There are results of an earlier run in $Root. Delete them first: the files must go into empty sources." } }
    if ((Get-PSDrive $Root[0]).Free -lt 60GB) { throw "Less than 60 GB free on $($Root[0]):" }
    New-Item -ItemType Directory $Root -Force | Out-Null
    # One file at a time on each side, so a difference can be traced to one load
    $times = foreach ($f in $Files) { [pscustomobject]@{ File = Split-Path $f -Leaf; Script = Invoke-Load A $f; Forge = Invoke-Load B $f } }
    $times | Format-Table File, @{ n = 'Script'; e = { '{0:hh\:mm\:ss}' -f $_.Script } }, @{ n = 'Forge'; e = { '{0:hh\:mm\:ss}' -f $_.Forge } } | Out-String | Write-Host
}

# --- Files
$clock = [Diagnostics.Stopwatch]::StartNew()
$a = Get-Listing A; $b = Get-Listing B
$found = [ordered]@{
    'only in A' = @($a.Keys | Where-Object { -not $b.ContainsKey($_) } | Sort-Object)
    'only in B' = @($b.Keys | Where-Object { -not $a.ContainsKey($_) } | Sort-Object)
    'different' = @($a.Keys | Where-Object { $b.ContainsKey($_) -and ($a[$_] -cne $b[$_] -or $a[$_] -match 'UNREADABLE') } | Sort-Object)
}
foreach ($kind in $found.Keys) {
    [IO.File]::WriteAllLines("$Root\$kind.txt", [string[]]$found[$kind])
    if (-not $found[$kind]) { continue }
    $problems.Add("$($found[$kind].Count) $kind")
    Write-Host "`n${kind}:"
    $found[$kind] | Select-Object -First 20 | ForEach-Object { Write-Host "  $_"; if ($kind -eq 'different') { Write-Host "    A $($a[$_])`n    B $($b[$_])" } }
}

# --- builds.csv, warnings and what is left beside WinSxS
$rows = @{}; $warnings = @{}
foreach ($s in 'A', 'B') {
    $csv = @(Import-Csv -LiteralPath "$Root\$s\builds.csv")
    $rows[$s] = @($csv | Select-Object * -ExcludeProperty Loaded | ConvertTo-Csv)
    foreach ($f in $Files) { if ($f -notin $csv.Source) { $problems.Add("side $s has no row for $f") } }
    Write-Host "`n[$s] builds.csv: $($csv.Count) rows"; $rows[$s] | Out-Host
    if (-not (Test-Path -LiteralPath "$Root\$s.log")) { $problems.Add("$s.log is missing, so the warnings cannot be compared") }
    $warnings[$s] = @(Get-Content "$Root\$s.log" -ErrorAction Ignore | Where-Object { $_ -match '^WARNING: ' -and $_ -notmatch 'NoTypeInformation' })    # PowerShell 7's own remark on the script's Export-Csv
    Write-Host "[$s] $($warnings[$s].Count) warnings"; $warnings[$s] | Out-Host
    foreach ($x in (Get-ChildItem "$Root\$s" -Force).Name) { if ($x -notin 'WinSxS', 'builds.csv' -and -not ($s -eq 'B' -and $x -eq 'builds')) { $problems.Add("side $s has a leftover: $x") } }
}
if (($rows.A -join "`n") -cne ($rows.B -join "`n")) { $problems.Add('the rows of builds.csv are not equal') }
# The script names any one left-out component: the order of a hashtable differs per run. So the names may differ, but none of them may be in a source.
$first = ' First: (\S+)$'
if (($warnings.A -replace $first -join "`n") -cne ($warnings.B -replace $first -join "`n")) { $problems.Add('the warnings are not equal') }
foreach ($w in $warnings.A + $warnings.B) {
    if ($w -match $first -and ($a.ContainsKey("Manifests\$($Matches[1]).manifest") -or $b.ContainsKey("Manifests\$($Matches[1]).manifest"))) { $problems.Add("$($Matches[1]) was left out on one side but is in a source") }
}

Write-Host ("`n{0} only in A, {1} only in B, {2} different (compared in {3:hh\:mm\:ss})" -f $found[0].Count, $found[1].Count, $found[2].Count, $clock.Elapsed)
if ($problems) { Write-Host "NOT EQUAL: $($problems -join '; ')" -ForegroundColor Red; exit 1 }
Write-Host 'EQUAL' -ForegroundColor Green
exit 0
