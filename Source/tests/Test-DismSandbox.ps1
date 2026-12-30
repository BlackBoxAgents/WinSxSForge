# Runs a zero-risk, offline DISM RestoreHealth verification of a WinSxSForge WIM inside Windows Sandbox.
# Never modifies the host PC and requires no host admin rights. Requires Windows Sandbox feature enabled.
param(
    [Parameter(Mandatory = $true)][string]$Wim,
    [string]$OutDir = (Join-Path $env:TEMP ("WinSxSForge_Sandbox_" + (Get-Date -Format 'yyyyMMdd_HHmmss')))
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Wim -PathType Leaf)) { throw "WIM not found: $Wim" }
$sandbox = Get-Command WindowsSandbox.exe -ErrorAction SilentlyContinue
if (-not $sandbox) { throw 'WindowsSandbox.exe not found. Enable the "Windows Sandbox" Windows feature first.' }

$wimFull = (Resolve-Path -LiteralPath $Wim).Path
$wimDir = Split-Path -Parent $wimFull
$wimName = Split-Path -Leaf $wimFull
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$outFull = (Resolve-Path -LiteralPath $OutDir).Path

$innerScript = @'
param([string]$WimName)
$ErrorActionPreference = 'Continue'
$out = 'C:\SandboxOut'
$log = Join-Path $out 'result.txt'
function Write-Step([string]$msg) { $line = "$(Get-Date -Format 'HH:mm:ss') $msg"; Add-Content -Path $log -Value $line; Write-Host $line }

$wim = "C:\RepairWim\$WimName"
Write-Step "Starting isolated DISM verification against $wim"
$cv = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
Write-Step "Sandbox OS: $($cv.DisplayVersion) ($($cv.CurrentBuildNumber).$($cv.UBR))"

# Pick a real non-critical executable in WinSxS (charmap.exe) to corrupt inside this disposable sandbox
$sxsTarget = Get-ChildItem 'C:\Windows\WinSxS' -Filter 'charmap.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $sxsTarget) { Write-Step 'FAIL: Could not locate charmap.exe in sandbox WinSxS'; exit 2 }
Write-Step "Target payload: $($sxsTarget.FullName)"
$origHash = (Get-FileHash $sxsTarget.FullName -Algorithm SHA256).Hash

# Take ownership and damage the file inside the disposable sandbox only
& takeown.exe /f $sxsTarget.FullName | Out-Null
& icacls.exe $sxsTarget.FullName /grant Administrators:F | Out-Null
[System.IO.File]::WriteAllBytes($sxsTarget.FullName, [byte[]](0..255))
Write-Step "Damaged payload hash: $((Get-FileHash $sxsTarget.FullName -Algorithm SHA256).Hash)"

# Step 1: Prove DISM /LimitAccess fails without a source
Write-Step 'Running DISM /RestoreHealth /LimitAccess WITHOUT source (expecting failure)...'
& DISM.exe /Online /Cleanup-Image /RestoreHealth /LimitAccess "/LogPath:$out\dism_without_wim.log"
$withoutRc = $LASTEXITCODE
Write-Step "Without-source exit code: $withoutRc"

# Step 2: Prove DISM /LimitAccess SUCCEEDS with the WinSxSForge WIM
Write-Step "Running DISM /RestoreHealth /Source:wim:$($wim):1 /LimitAccess ..."
& DISM.exe /Online /Cleanup-Image /RestoreHealth "/Source:wim:$($wim):1" /LimitAccess "/LogPath:$out\dism_with_wim.log"
$withRc = $LASTEXITCODE
Write-Step "With-WIM exit code: $withRc"

# Step 3: Run SFC /scannow and check restored hash
Write-Step 'Running sfc /scannow...'
& sfc.exe /scannow | Out-File "$out\sfc.txt"
$sfcRc = $LASTEXITCODE
$afterHash = (Get-FileHash $sxsTarget.FullName -Algorithm SHA256).Hash
Write-Step "SFC exit code: $sfcRc | Restored hash matches original: $($afterHash -eq $origHash)"

if ($withoutRc -ne 0 -and ($withRc -eq 0 -or $withRc -eq 3010) -and $afterHash -eq $origHash) {
    Write-Step 'PASS: WinSxSForge WIM repaired the corrupted WinSxS payload offline.'
} else {
    Write-Step 'FAIL: Verification did not meet all pass criteria. Check logs in this folder.'
}
'@

$scriptPath = Join-Path $outFull 'Verify-InSandbox.ps1'
Set-Content -Path $scriptPath -Value $innerScript -Encoding UTF8

$esc = { param($s) [System.Security.SecurityElement]::Escape($s) }
$wsb = @"
<Configuration>
  <Networking>Disable</Networking>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>$(& $esc $wimDir)</HostFolder>
      <SandboxFolder>C:\RepairWim</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
    <MappedFolder>
      <HostFolder>$(& $esc $outFull)</HostFolder>
      <SandboxFolder>C:\SandboxOut</SandboxFolder>
      <ReadOnly>false</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>powershell.exe -ExecutionPolicy Bypass -NoExit -File C:\SandboxOut\Verify-InSandbox.ps1 -WimName "$(& $esc $wimName)"</Command>
  </LogonCommand>
</Configuration>
"@

$wsbPath = Join-Path $outFull 'WinSxSForge-Test.wsb'
Set-Content -Path $wsbPath -Value $wsb -Encoding UTF8
Write-Host "Sandbox config written to: $wsbPath" -ForegroundColor Cyan
Write-Host "Launching Windows Sandbox (networking disabled, WIM mapped read-only)..." -ForegroundColor Green
Write-Host "Results and DISM logs will be written to: $outFull" -ForegroundColor Yellow
Start-Process -FilePath $wsbPath
