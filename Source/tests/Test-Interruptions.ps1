# Stops forge_cli.exe at every fault point of a load, a clean-up and a start over, by ending the process as a power cut would, and
# checks what the next start makes of it. Stops the recovery as well. Uses tiny fake images and a fake update in TEMP.
# Needs a build first: Source\build.ps1
#Requires -Version 7
$ErrorActionPreference = 'Stop'
$cli = "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe"
$wimlib = "$PSScriptRoot\..\..\Tools\wimlib-imagex.exe"
$t = Join-Path $env:TEMP "ForgeStop_$PID"
$rs = "$t\RS"
$parts = [ordered]@{ 'WinSxS' = 'WinSxS_old'; 'builds.csv' = 'builds_old.csv'; 'builds' = 'builds_old' }

function Get-Comp([string]$Name, [int]$Ubr) { "amd64_${Name}_31bf3856ad364e35_10.0.26100.${Ubr}_none_00000000000000ff" }
function New-FakeImage([int]$Ubr) {
    foreach ($name in 'microsoft-windows-ntdll', 'app', 'other') {
        $c = Get-Comp $name $Ubr
        [void](New-Item -ItemType Directory "$t\$Ubr.src\Windows\WinSxS\$c", "$t\$Ubr.src\Windows\WinSxS\Manifests" -Force)
        [IO.File]::WriteAllText("$t\$Ubr.src\Windows\WinSxS\$c\$name.dll", "$name $Ubr")
        [IO.File]::WriteAllText("$t\$Ubr.src\Windows\WinSxS\Manifests\$c.manifest", '<assembly />')
    }
    & $wimlib capture "$t\$Ubr.src" "$t\$Ubr.wim" 'Test' --compress=fast --image-property WINDOWS/ARCH=9 --image-property WINDOWS/EDITIONID=Professional --image-property WINDOWS/VERSION/BUILD=26200 --image-property "WINDOWS/VERSION/SPBUILD=$Ubr" | Out-Null
    if ($LASTEXITCODE) { throw "wimlib capture failed: $LASTEXITCODE" }
}
function New-FakeUpdate([int]$Ubr) {
    $c = Get-Comp 'net' $Ubr
    [void](New-Item -ItemType Directory "$t\$Ubr.cab.src\$c")
    [IO.File]::WriteAllText("$t\$Ubr.cab.src\$c\net.dll", "net $Ubr")
    [IO.File]::WriteAllText("$t\$Ubr.cab.src\$c.manifest", ('<assembly><file name="net.dll"><hash><dsig:DigestValue>' + [Convert]::ToBase64String([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes("net $Ubr"))) + '</dsig:DigestValue></hash></file></assembly>'))
    [IO.File]::WriteAllText("$t\$Ubr.cab.src\update.mum", "<?xml version=`"1.0`"?><assembly><assemblyIdentity name=`"Package_for_DotNetRollup_481`" version=`"10.0.$Ubr.1`" processorArchitecture=`"amd64`" language=`"neutral`" /><package identifier=`"KB$Ubr`" /></assembly>")
    $ddf = '.OPTION EXPLICIT', '.Set Cabinet=on', '.Set Compress=on', '.Set MaxDiskSize=0', ".Set DiskDirectory1=`"$t`"", ".Set CabinetNameTemplate=`"$Ubr.cab`"", ".Set RptFileName=`"$t\rpt`"", ".Set InfFileName=`"$t\inf`""
    $ddf += Get-ChildItem "$t\$Ubr.cab.src" -Recurse -File | ForEach-Object { "`"$($_.FullName)`" `"$($_.FullName.Substring("$t\$Ubr.cab.src".Length + 1))`"" }
    [IO.File]::WriteAllLines("$t\x.ddf", [string[]]$ddf)
    makecab.exe /F "$t\x.ddf" | Out-Null
    if ($LASTEXITCODE) { throw "makecab failed: $LASTEXITCODE" }
}

# Runs the program; stops it at a fault point if one is given. Returns true if it was stopped there
function Invoke-Forge([string[]]$Arguments, [string]$StopAt) {
    $env:FORGE_STOP_AT = $StopAt
    try { $script:out = & { $ErrorActionPreference = 'Continue'; & $cli @Arguments -AllowUnsigned 2>&1 | Out-String } } finally { $env:FORGE_STOP_AT = $null }
    $script:code = $LASTEXITCODE
    $code -eq 99
}
function Assert([bool]$Ok, [string]$What) { if (-not $Ok) { throw "FAILED at ${script:where}: $What`n$out`n$((Get-ChildItem $rs -Force).Name -join ', ')" } }
function Reset-Source([string]$From) {
    if (Test-Path $rs) { Remove-Item $rs -Recurse -Force }
    Copy-Item $From $rs -Recurse
}
# One source under its normal or its old names: each file with its content, the lists, and the rows without the time of loading
function Get-Source([string]$Root, [switch]$Old, [switch]$FilesOnly) {
    $lines = foreach ($name in $parts.Keys) {
        $path = "$Root\$($Old ? $parts[$name] : $name)"
        if ($name -eq 'builds.csv') { if (-not $FilesOnly -and (Test-Path $path)) { Import-Csv $path | ForEach-Object { "row $($_.Build) $($_.Edition) $($_.FilesAdded) $($_.ImageId) $($_.Source)" } } }
        elseif (Test-Path $path) { Get-ChildItem $path -Recurse -File | Sort-Object FullName | ForEach-Object { "$name$($_.FullName.Substring($path.Length)) $([IO.File]::ReadAllText($_.FullName))" } }
    }
    $lines -join "`n"
}
function Test-Clean([string[]]$Allowed) { -not (Get-ChildItem $rs -Force | Where-Object Name -NotIn (@($parts.Keys) + $Allowed)) }

# Each name in $At, the 1st, 2nd, 3rd... time it is reached, until it is not reached any more. $Recovery: the same for the start after it
function Test-Stops([string]$What, [string]$From, [string[]]$Arguments, [string[]]$At, [string[]]$Recovery, [scriptblock]$Check, [scriptblock]$Before = {}) {
    foreach ($point in $At) {
        for ($n = 1; ; $n++) {
            $script:where = "$What, ${point}:$n"
            Reset-Source $From
            . $Before
            $stopped = Invoke-Forge $Arguments "${point}:$n"
            if (-not $stopped) { Assert ($n -gt 1) 'this fault point was never reached'; break }
            Copy-Item $rs "$t\Stopped" -Recurse
            $script:twice = 0
            . $Check
            foreach ($again in $Recovery) {
                for ($m = 1; ; $m++) {
                    $script:where = "$What, ${point}:$n, then ${again}:$m"
                    Reset-Source "$t\Stopped"
                    if (-not (Invoke-Forge ('status', $rs) "${again}:$m")) { break }
                    $script:twice++
                    . $Check
                }
            }
            Remove-Item "$t\Stopped" -Recurse -Force
            $script:points++; $script:second += $twice
            Write-Host "ok   $What stopped at ${point}:$n$(if ($twice) { ", and $twice times again while recovering" })"
        }
    }
}
$points = 0; $second = 0
$cleaning = 'clean-moving', 'clean-moved', 'flushed', 'clean-history', 'clean-done', 'clean-deleting'
$undoing = 'clean-retired', 'clean-back', 'clean-deleting'
$swapping = 'flushed', 'swap-started', 'swap-old-1', 'swap-new-1', 'swap-old-2', 'swap-new-2', 'swap-old-3', 'swap-new-3', 'new-deleting'

try {
    [void](New-Item -ItemType Directory $t)
    2000, 3000, 4000 | ForEach-Object { New-FakeImage $_ }    # above 1742: a clean-up keeps what is below
    400, 500 | ForEach-Object { New-FakeUpdate $_ }

    # The sources to start from, and what each job gives without an interruption
    $where = 'preparing'
    foreach ($i in 2000, 3000) { [void](Invoke-Forge "$t\$i.wim", '-Destination', "$t\Old\WinSxS"); if ($code) { throw $out } }
    $old = Get-Source "$t\Old"; $oldFiles = Get-Source "$t\Old" -FilesOnly
    Copy-Item "$t\Old" "$t\FromScript" -Recurse; Remove-Item "$t\FromScript\builds" -Recurse
    $jobs = @{ load = "$t\4000.wim", '-Destination', "$rs\WinSxS"; patch = "$t\400.cab", '-Destination', "$rs\WinSxS"; keep = 'keep', $rs, '2000', '-Yes'; startover = 'startover', $rs, "$t\4000.wim", "$t\400.cab", '-Yes' }
    $done = @{}; $doneFiles = @{}
    foreach ($job in $jobs.Keys) {
        Reset-Source "$t\Old"
        [void](Invoke-Forge $jobs[$job])
        if ($code) { throw $out }
        $done[$job] = Get-Source $rs; $doneFiles[$job] = Get-Source $rs -FilesOnly
        if ($job -eq 'startover') { Copy-Item $rs "$t\Swapped" -Recurse }
    }
    if (($done.Values + $old | Select-Object -Unique).Count -ne 5) { throw 'The jobs do not differ, so this test proves nothing.' }

    # After every recovery: the folder opens without a complaint, and one more load works and leaves nothing behind
    function Test-After([string[]]$Allowed) {
        if ($twice) { return }
        [void](Invoke-Forge "$t\500.cab", '-Destination', "$rs\WinSxS")
        Assert (-not $code) 'one more load'
        Assert (Test-Clean $Allowed) 'nothing of the interruption is left after one more load'
        Assert ((Get-Source $rs) -like "*net 500*KB500*") 'the load is in the source'
    }

    # --- A load: the old files are all there, and the same load again completes it
    foreach ($job in 'load', 'patch') {
        Test-Stops $job "$t\Old" $jobs[$job] 'extracted', 'moving', 'moved', 'flushed' @() {
            [void](Invoke-Forge 'status', $rs)
            Assert (-not $code) 'status after the stop'
            $now = (Get-Source $rs -FilesOnly) -split "`n"
            Assert (-not ($oldFiles -split "`n" | Where-Object { $_ -notin $now })) 'no file of the old source is gone or changed'
            Assert (-not ($now -notlike '*.tmp *' | Where-Object { $_ -notin ($doneFiles[$job] -split "`n") })) 'only files of the new build were added'
            [void](Invoke-Forge $jobs[$job])
            Assert (-not $code -and (Get-Source $rs -FilesOnly) -eq $doneFiles[$job]) 'the same load again gives the complete result'
            Assert (((Import-Csv "$rs\builds.csv").Build -join ' ') -eq ("26200.2000 26200.3000 " + ($job -eq 'load' ? '26200.4000' : '10.0.400.1'))) 'builds.csv fits'
            Test-After
        }
    }

    # --- A clean-up: always ends as planned
    Test-Stops 'keep' "$t\Old" $jobs.keep (@('clean-planned') + $cleaning.Where({ $_ -ne 'flushed' })) $cleaning {
        [void](Invoke-Forge 'status', $rs)
        Assert (-not $code -and (Get-Source $rs) -eq $done.keep) 'the clean-up is finished as planned'
        Assert (Test-Clean) 'nothing is left'
        Test-After
    }
    # Stopped before the plan was in place: nothing had begun
    Test-Stops 'keep, before the plan' "$t\Old" $jobs.keep 'flushed' $cleaning {
        [void](Invoke-Forge 'status', $rs)
        Assert (-not $code -and (Get-Source $rs) -in $old, $done.keep -and (Test-Clean)) 'the source is the old one or the planned one'
        Test-After
    }
    # Out of date, because the script loaded something after the stop: all goes back
    Reset-Source "$t\Old"
    if (-not (Invoke-Forge $jobs.keep 'clean-moved')) { throw 'clean-moved was not reached' }
    Copy-Item $rs "$t\OutOfDate" -Recurse
    Copy-Item "$t\Old" "$t\Back" -Recurse
    $row = (Import-Csv "$rs\builds.csv")[0]; $row.Build = '26200.700'; $row.ImageId = '0x7/1'
    foreach ($folder in 'OutOfDate', 'Back') { $row | Export-Csv "$t\$folder\builds.csv" -Append }
    $back = Get-Source "$t\Back"
    Test-Stops 'undoing a clean-up' "$t\OutOfDate" 'status', $rs $undoing $undoing {
        [void](Invoke-Forge 'status', $rs)
        Assert (-not $code -and (Get-Source $rs) -eq $back -and (Test-Clean)) 'all that was moved away is back, with all rows'
        Test-After
    }

    # --- A start over: the old source until _new\complete is there, the new one from then on, never a mix
    $checkStartOver = {
        $complete = Test-Path "$t\Stopped\_new\complete"
        [void](Invoke-Forge 'status', $rs)
        Assert (-not $code -and $out -notlike '*WARNING*') 'status after the stop'
        # The swap renames complete, and after its last rename only _new is left to delete
        $isNew = $complete -or (Test-Path "$t\Stopped\_new\swapping") -or (Test-Path "$t\Stopped\WinSxS_old")
        if ($isNew) { Assert ((Get-Source $rs) -eq $done.startover -and (Get-Source $rs -Old) -eq $oldNow) 'the complete new source is in place, and the complete old one beside it' }
        else { Assert ((Get-Source $rs) -eq $oldNow) 'the complete old source is in place' }
        Assert (Test-Clean ($isNew ? $parts.Values : @())) 'nothing else is left'
        Test-After ($isNew ? $parts.Values : @())
    }
    foreach ($from in 'Old', 'FromScript') {              # the script makes no folder builds
        $oldNow = Get-Source "$t\$from"
        $swap = 'swap-started', 'swap-old-1', 'swap-new-1', 'swap-old-2', 'swap-new-2', 'swap-new-3'
        if ($from -eq 'Old') { $swap += 'swap-old-3' }
        Test-Stops "start over ($from)" "$t\$from" $jobs.startover (@('extracted', 'moving', 'moved', 'flushed', 'fresh-loaded', 'fresh-ready') + $swap) $swapping $checkStartOver
    }
    # A list of the old source is open in another program: the renames are undone, and that is stopped
    $oldNow = $old
    $held = $null
    $hold = { $script:held = [IO.File]::Open((Get-ChildItem "$rs\builds")[0].FullName, 'Open', 'Read', 'Read') }
    $checkHeld = { if ($held) { $held.Close(); $script:held = $null }; . $checkStartOver }
    Test-Stops 'start over, putting the old one back' "$t\Old" $jobs.startover 'swap-back' $swapping $checkHeld $hold
    $held.Close()
    # Reads while the swap is tried: nothing changed, and it works once the file is closed
    $where = 'start over in use'
    Reset-Source "$t\Old"
    $file = [IO.File]::OpenRead("$rs\WinSxS\$(Get-Comp 'app' 2000)\app.dll")
    [void](Invoke-Forge $jobs.startover)
    Assert ($code -eq 1 -and (Get-Source $rs) -eq $old -and (Get-Source "$rs\_new") -eq $done.startover -and (Test-Path "$rs\_new\complete") -and (Test-Clean '_new')) 'in use: the old source is unchanged, the new one is kept'
    [void](Invoke-Forge $jobs.patch)
    Assert ($code -eq 1 -and (Get-Source $rs) -eq $old -and $out -like '*still in place*') 'in use: loading is refused'
    $file.Close()
    [void](Invoke-Forge 'status', $rs)
    Assert (-not $code -and (Get-Source $rs) -eq $done.startover -and (Get-Source $rs -Old) -eq $old) 'the new source is put in place once the file is closed'
    Write-Host 'ok   start over while the old source is in use'

    # --- Deleting the old source
    Test-Stops 'deleteold' "$t\Swapped" 'deleteold', $rs, '-Yes' 'old-deleting' @() {
        [void](Invoke-Forge 'deleteold', $rs, '-Yes')
        Assert (-not $code -and (Get-Source $rs) -eq $done.startover -and (Test-Clean)) 'only the old source is gone'
        Test-After
    }

    # --- WinSxS.wim: the one from before stays whole until the new one is checked, and nothing half made is left
    $where = 'preparing WinSxS.wim'
    Copy-Item "$t\Old" "$t\WithWim" -Recurse
    foreach ($arguments in ('wim', "$t\WithWim"), ("$t\400.cab", '-Destination', "$t\WithWim\WinSxS")) { [void](Invoke-Forge $arguments); if ($code) { throw $out } }
    $withWim = Get-Source "$t\WithWim"; $oldWim = (Get-FileHash "$t\WithWim\WinSxS.wim").Hash
    foreach ($way in 'full', 'update') {
        $job = @('wim', $rs) + ($way -eq 'update' ? '-Update' : @())
        # A copied folder is never updated, so the WIM is made where it is updated then
        $before = $way -eq 'full' ? {} : {
            foreach ($step in ('wim', $rs), ("$t\400.cab", '-Destination', "$rs\WinSxS")) { [void](Invoke-Forge $step); if ($code) { throw $out } }
            $script:oldWim = (Get-FileHash "$rs\WinSxS.wim").Hash
        }
        Test-Stops "wim ($way)" ($way -eq 'full' ? "$t\WithWim" : "$t\Old") $job 'wim-written', 'wim-verified', 'wim-renamed' @() {
            [void](Invoke-Forge 'status', $rs)
            Assert (-not $code -and (Get-Source $rs) -eq $withWim) 'the source is unchanged'
            Assert (Test-Clean 'WinSxS.wim') 'nothing half made is left'
            Assert (((Get-FileHash "$rs\WinSxS.wim").Hash -eq $oldWim) -eq ($point -ne 'wim-renamed')) 'the old one stays until the rename'
            $script:out = & $wimlib verify "$rs\WinSxS.wim" 2>&1 | Out-String
            Assert (-not $LASTEXITCODE) 'the one that is there is whole'
            [void](Invoke-Forge $job)
            Assert (-not $code -and (Test-Clean 'WinSxS.wim') -and (Get-FileHash "$rs\WinSxS.wim").Hash -ne $oldWim) 'it can be made again'
            Assert (($out -like '*Updating*' -and $out -notlike '*did not work*') -eq ($way -eq 'update')) 'made in the way that was asked for'
            Test-After 'WinSxS.wim'
        } $before
    }
    Write-Host "ALL PASSED: $points stops, and $second second stops in a recovery (PowerShell $($PSVersionTable.PSVersion))" -ForegroundColor Green
}
finally {
    if ($held) { $held.Close() }
    if (Test-Path $t) { Remove-Item $t -Recurse -Force }
}
