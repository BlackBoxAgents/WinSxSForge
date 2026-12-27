# Update-RepairSource.ps1's own checks (Test-UpdateRepairSource.ps1), run against forge_cli.exe. Uses tiny fake images and
# updates in TEMP; never touches the real repair source. Needs a build first: Source\build.ps1
param([ValidateSet('Image', 'All')][string]$Part = 'All')
$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot 'Invoke-Forge.ps1'
$wimlib = Join-Path $PSScriptRoot '..\..\Tools\wimlib-imagex.exe'
$t = Join-Path $env:TEMP "ForgeTest_$PID"
$rs = "$t\RS\WinSxS"
$ntdll = 'amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.26100.{0}_none_0000000000000000'
$shared = 'amd64_shared_31bf3856ad364e35_10.0.26100.1_none_0000000000000000'

function New-FakeImage([string]$Name, [int]$Build, [int]$Ubr, [hashtable]$Files, [string]$Compress = '--compress=fast') {
    $root = "$t\$Name.src"
    foreach ($f in $Files.Keys) {
        $p = "$root\Windows\WinSxS\$f"
        New-Item -ItemType Directory (Split-Path $p) -Force | Out-Null
        [IO.File]::WriteAllText($p, $Files[$f])
    }
    $wim = "$t\$Name\install.wim"
    New-Item -ItemType Directory (Split-Path $wim) -Force | Out-Null
    & $wimlib capture $root $wim 'Test' $Compress --image-property WINDOWS/ARCH=9 --image-property WINDOWS/EDITIONID=Professional --image-property "WINDOWS/VERSION/BUILD=$Build" --image-property "WINDOWS/VERSION/SPBUILD=$Ubr" | Out-Null
    if ($LASTEXITCODE) { throw "wimlib capture failed: $LASTEXITCODE" }
    $wim
}
function Assert([bool]$Ok, [string]$What) { if (-not $Ok) { throw "FAILED: $What" }; Write-Host "ok   $What" }
function Read-Rs([string]$Rel) { [IO.File]::ReadAllText("$rs\$Rel") }
function Assert-Refuses([string]$Image, [string]$Like, [string]$What) {
    $msg = ''
    try { & $script $Image -Destination $rs | Out-Null } catch { $msg = "$_" }
    Assert ($msg -like $Like) "$What ($msg)"
}

try {
    $old = New-FakeImage 'old' 26200 100 @{
        (($ntdll -f 100) + '\ntdll.dll') = 'ntdll 100'
        "$shared\packed.dll"             = "DCS$([char]1)tiny"
        "$shared\same.dll"               = 'same'
        "$shared\r\delta.dll"            = 'delta from old'
        'Manifests\old.manifest'         = 'm'
        'Backup\junk.bin'                = 'junk'
        'pending.xml'                    = 'junk'
    }
    $new = New-FakeImage 'new' 26300 200 @{
        (($ntdll -f 200) + '\ntdll.dll') = 'ntdll 200'
        "$shared\packed.dll"             = 'the whole uncompressed file'
        "$shared\same.dll"               = 'same'
        "$shared\r\delta.dll"            = 'a different delta from new'
        "$shared\empty.txt"              = ''
    }

    & $script $old -Destination $rs | Out-Null
    Assert ((Read-Rs (($ntdll -f 100) + '\ntdll.dll')) -eq 'ntdll 100') 'first load copies files'
    Assert ((Read-Rs "$shared\packed.dll").StartsWith('DCS')) 'compressed file is kept when it is the only copy'
    Assert (-not (Test-Path "$rs\Backup") -and -not (Test-Path "$rs\pending.xml")) 'Backup and pending.xml are skipped'

    & $script $new -Destination $rs | Out-Null
    Assert ((Read-Rs (($ntdll -f 100) + '\ntdll.dll')) -eq 'ntdll 100') 'older build is kept'
    Assert ((Read-Rs (($ntdll -f 200) + '\ntdll.dll')) -eq 'ntdll 200') 'newer build is added beside it'
    Assert ((Read-Rs "$shared\packed.dll") -eq 'the whole uncompressed file') 'whole file replaces compressed file'
    Assert ((Read-Rs "$shared\r\delta.dll") -eq 'delta from old') 'other existing files are not overwritten'
    Assert ((Get-Item "$rs\$shared\empty.txt").Length -eq 0) 'empty files are copied'

    $before = (Get-ChildItem $rs -Recurse -File).Count
    Remove-Item "$t\RS\builds.csv"    # otherwise the images are skipped before the merge rules run
    & $script $old -Destination $rs | Out-Null
    & $script $new -Destination $rs | Out-Null
    Assert ((Get-ChildItem $rs -Recurse -File).Count -eq $before) 'running an image again adds nothing'
    Assert ((Read-Rs "$shared\packed.dll") -eq 'the whole uncompressed file') 'compressed file never replaces whole file'

    $rows = @(Import-Csv "$t\RS\builds.csv")
    Assert ($rows.Count -eq 2 -and $rows.Build -contains '26200.100' -and $rows.Build -contains '26300.200') 'builds.csv has one row per build'
    Assert (-not (Test-Path "$t\RS\_staging")) 'staging folder is removed'
    Assert (-not (Test-Path "$t\RS\_running.lock")) 'lock file is removed'

    # A folder of oddly named WIMs; one bad WIM must not stop the rest
    $more = New-FakeImage 'more' 26200 300 @{ (($ntdll -f 300) + '\ntdll.dll') = 'ntdll 300' }
    $bad = New-FakeImage 'bad' 26100 1 @{ (($ntdll -f 1) + '\ntdll.dll') = 'x' }
    $wims = New-Item -ItemType Directory "$t\My Wims"
    Copy-Item $old "$wims\100.wim"; Copy-Item $bad "$wims\200.wim"; Copy-Item $more "$wims\300.wim"
    $out = (& { try { & $script "$t\My Wims" -Destination $rs } catch { "$_" } } | Out-String) -replace '\s+', ' '
    Assert ($out -like '*3 file(s)*') 'a folder: any WIM name'
    Assert ($out -like '*Already loaded, skipped*') 'image already in builds.csv is skipped, even under another name'
    Assert ($out -like '*1 of 3 file(s) not loaded*200.wim*') 'bad WIM is reported'
    Assert ((Read-Rs (($ntdll -f 300) + '\ntdll.dll')) -eq 'ntdll 300') 'good WIM after the bad one is still loaded'

    $hold = [IO.File]::Open("$t\RS\_running.lock", 'OpenOrCreate', 'ReadWrite', 'None')
    $late = New-FakeImage 'late' 26200 350 @{ (($ntdll -f 350) + '\ntdll.dll') = 'ntdll 350' }
    try {
        $second = Start-Process "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe" "`"$late`" -Destination `"$rs`"" -PassThru -WindowStyle Hidden -RedirectStandardOutput "$t\second.txt"
        $null = $second.Handle    # keeps ExitCode readable
        Assert (-not $second.WaitForExit(12000)) 'second run waits while the first is busy'
        Assert (-not (Test-Path ("$rs\" + ($ntdll -f 350)))) 'second run copies nothing while waiting'
    }
    finally { $hold.Dispose() }
    Assert ($second.WaitForExit(60000) -and $second.ExitCode -eq 0) 'second run starts by itself when the first finishes'
    Assert ((Read-Rs (($ntdll -f 350) + '\ntdll.dll')) -eq 'ntdll 350') 'second run loads its image after waiting'
    Assert ((Get-Content "$t\second.txt" -Raw) -like '*Waiting for it to finish*Starting.*') 'second run says that it is waiting'

    $dmg = New-FakeImage 'dmg' 26200 400 @{ (($ntdll -f 400) + '\ntdll.dll') = 'ntdll 400 GOODGOOD' } '--compress=none'
    $b = [IO.File]::ReadAllBytes($dmg)
    $at = [Text.Encoding]::ASCII.GetString($b).IndexOf('GOODGOOD')
    Assert ($at -gt 0) 'damage test found the file content'
    $b[$at] = 0x58; [IO.File]::WriteAllBytes($dmg, $b)
    Assert-Refuses $dmg '*wimlib extract failed*' 'damaged WIM is refused'
    Assert (-not (Test-Path ("$rs\" + ($ntdll -f 400)))) 'nothing is copied from a damaged WIM'

    $rtm = New-FakeImage 'rtm' 26100 1 @{ (($ntdll -f 1) + '\ntdll.dll') = 'x' }
    Assert-Refuses $rtm '*updates were not applied*' 'unpatched image is refused'
    $other = New-FakeImage 'other' 28000 500 @{ 'amd64_microsoft-windows-ntdll_31bf3856ad364e35_10.0.28000.500_none_0000000000000000\ntdll.dll' = 'x' }
    Assert-Refuses $other '*different Windows family*' 'different Windows family is refused'

    if ($Part -eq 'Image') { Write-Host "ALL PASSED, image part (PowerShell $($PSVersionTable.PSVersion))" -ForegroundColor Green; return }

    # ---------------------------------------------------------------- MSU and CAB
    Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class MakeDelta {
    [StructLayout(LayoutKind.Sequential)] struct In { public IntPtr p; public UIntPtr n; public int e; }
    [StructLayout(LayoutKind.Sequential)] struct Out { public IntPtr p; public UIntPtr n; }
    [DllImport("msdelta.dll", SetLastError = true)] static extern bool CreateDeltaB(long types, long set, long reset, In src, In tgt, In so, In to, In g, IntPtr time, uint hash, out Out d);
    [DllImport("msdelta.dll")] static extern bool DeltaFree(IntPtr p);
    public static byte[] Create(byte[] a, byte[] b) {
        GCHandle ha = GCHandle.Alloc(a, GCHandleType.Pinned), hb = GCHandle.Alloc(b, GCHandleType.Pinned);
        try {
            In s = new In(), t = new In(), z = new In(); Out o;
            if (a.Length > 0) { s.p = ha.AddrOfPinnedObject(); s.n = (UIntPtr)a.Length; }
            t.p = hb.AddrOfPinnedObject(); t.n = (UIntPtr)b.Length;
            if (!CreateDeltaB(1, 0, 0, s, t, z, z, z, IntPtr.Zero, 0x8003, out o)) throw new Exception("CreateDelta " + Marshal.GetLastWin32Error());
            byte[] r = new byte[(int)o.n]; Marshal.Copy(o.p, r, 0, r.Length); DeltaFree(o.p); return r;
        } finally { ha.Free(); hb.Free(); }
    }
}
'@
    function Get-Bytes([string]$Text) { , [Text.Encoding]::ASCII.GetBytes($Text) }
    function Get-Sha([byte[]]$b) { [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b)).Replace('-', '') }
    function New-Delta([string]$From, [string]$To) { $a = if ($From) { Get-Bytes $From } else { , (New-Object byte[] 0) }; , ([byte[]]((1, 2, 3, 4) + [MakeDelta]::Create($a, (Get-Bytes $To)))) }
    function Get-Mum([string]$Name, [string]$Version, [string]$Arch = 'amd64') { "<?xml version=`"1.0`"?><assembly><assemblyIdentity name=`"$Name`" version=`"$Version`" processorArchitecture=`"$Arch`" language=`"neutral`" /><package identifier=`"KB$($Version.Split('.')[1])`" /></assembly>" }
    function New-Cab([string]$Dir, [string]$Cab) {
        $ddf = @('.OPTION EXPLICIT', '.Set Cabinet=on', '.Set Compress=on', '.Set MaxDiskSize=0', ".Set DiskDirectory1=`"$(Split-Path $Cab)`"", ".Set CabinetNameTemplate=`"$(Split-Path $Cab -Leaf)`"", ".Set RptFileName=`"$t\rpt`"", ".Set InfFileName=`"$t\inf`"")
        $ddf += Get-ChildItem $Dir -Recurse -File | ForEach-Object { "`"$($_.FullName)`" `"$($_.FullName.Substring($Dir.Length + 1))`"" }
        [IO.File]::WriteAllLines("$t\x.ddf", [string[]]$ddf)
        makecab.exe /F "$t\x.ddf" | Out-Null
        if ($LASTEXITCODE) { throw "makecab failed: $LASTEXITCODE" }
    }
    # $Pieces: path in the update -> byte[] stored as is, or @{ Packed = text or byte[] } to store it packed
    function New-FakeMsu([string]$Msu, [int]$Ubr, [hashtable]$Pieces, [string[]]$Manifests, [string]$Version = "26100.$Ubr.1.1") {
        $d = "$t\msu_$([IO.Path]::GetFileNameWithoutExtension($Msu))"; New-Item -ItemType Directory "$d\inner", "$d\outer", "$d\ssu" | Out-Null
        $xml = New-Object Text.StringBuilder '<?xml version="1.0" encoding="utf-8"?><Container type="PSF" xmlns="urn:ContainerIndex"><Files>'
        $psf = New-Object IO.MemoryStream; $psf.Write((New-Object byte[] 64), 0, 64); $i = 0
        foreach ($k in $Pieces.Keys) {
            $i++; $v = $Pieces[$k]
            if ($v -is [hashtable]) { $whole = if ($v.Packed -is [byte[]]) { $v.Packed } else { Get-Bytes $v.Packed }; $store = [MakeDelta]::Create((New-Object byte[] 0), $whole); $type = 'PA30' } else { $whole = $v; $store = $v; $type = 'RAW' }
            [void]$xml.Append("<File id=`"$i`" name=`"$k`" length=`"$($whole.Length)`" time=`"1`" attr=`"128`">`r`n<Hash alg=`"SHA256`" value=`"$(Get-Sha $whole)`" />`r`n<Delta>`r`n<Source type=`"$type`" offset=`"$($psf.Position)`" length=`"$($store.Length)`">`r`n<Hash alg=`"SHA256`" value=`"$(Get-Sha $store)`" />`r`n</Source></Delta></File>")
            $psf.Write($store, 0, $store.Length)
        }
        [void]$xml.Append('</Files></Container>')
        [IO.File]::WriteAllText("$d\inner\express.psf.cix.xml", $xml.ToString())
        [IO.File]::WriteAllText("$d\inner\update.mum", (Get-Mum 'Package_for_RollupFix' $Version))
        foreach ($m in $Manifests) { [IO.File]::WriteAllText("$d\inner\$m.manifest", $(if ($lists[$m]) { $lists[$m] } else { "manifest $m" })) }
        foreach ($l in '', 'en-US', 'fr-FR') { [IO.File]::WriteAllText("$d\inner\Some-Package~31bf3856ad364e35~amd64~$l~10.0.26100.$Ubr.cat", "catalog $Ubr [$l]") }
        [IO.File]::WriteAllBytes("$d\outer\Windows11.0-KB$Ubr-x64.psf", $psf.ToArray())
        [IO.File]::WriteAllText("$d\outer\Big.AI.model.msix", 'not for a repair source')
        & $wimlib capture "$d\inner" "$d\outer\Windows11.0-KB$Ubr-x64.wim" 'x' | Out-Null
        $ssu = "amd64_stack_31bf3856ad364e35_10.0.26100.${Ubr}_none_00000000000000aa"
        New-Item -ItemType Directory "$d\ssu\$ssu" | Out-Null
        [IO.File]::WriteAllText("$d\ssu\$ssu\stack.dll", "stack $Ubr"); [IO.File]::WriteAllText("$d\ssu\$ssu.manifest", (Get-List @{ 'stack.dll' = "stack $Ubr" }))
        [IO.File]::WriteAllText("$d\ssu\update.mum", (Get-Mum "Package_for_ServicingStack_$Ubr" "26100.$Ubr.1.1"))
        New-Cab "$d\ssu" "$d\outer\SSU-26100.$Ubr-x64.cab"
        & $wimlib capture "$d\outer" $Msu 'x' --compress=none | Out-Null
        if ($LASTEXITCODE) { throw 'capture failed' }
    }
    function Get-Comp([string]$Name, [int]$Ubr, [string]$Lang = 'none') { "amd64_${Name}_31bf3856ad364e35_10.0.26100.${Ubr}_${Lang}_00000000000000ff" }

    # Manifest text for components whose file list matters: name -> the content it must have
    function Get-List([hashtable]$Files) { '<assembly>' + (($Files.Keys | ForEach-Object { "<file name=`"$_`" destinationPath=`"x`"><hash><dsig:DigestValue>$([Convert]::ToBase64String([Security.Cryptography.SHA256]::Create().ComputeHash((Get-Bytes $Files[$_]))))</dsig:DigestValue></hash></file>" }) -join '') + '</assembly>' }
    $lists = @{}

    $filler = 'The quick brown fox jumps over the lazy dog. ' * 40
    $base = New-FakeImage 'base' 26200 600 @{
        (($ntdll -f 600) + '\ntdll.dll')                  = 'ntdll 600'
        ((Get-Comp 'app' 1) + '\app.dll')                 = "app 1 $filler"
        ('Manifests\' + (Get-Comp 'app' 1) + '.manifest')       = 'm'
        ('Manifests\' + (Get-Comp 'whole' 1) + '.manifest')     = 'm'
        ((Get-Comp 'whole' 1) + '\same.mof')               = 'did not change'
        ((Get-Comp 'gap' 1) + '\gap.mof')                  = 'old text'
        ('Manifests\' + (Get-Comp 'regonly' 1) + '.manifest')   = 'm'
        ('SettingsManifests\' + (Get-Comp 'regonly' 1) + '.manifest') = 'm'
        ('Manifests\' + (Get-Comp 'stack' 1) + '.manifest')     = 'm'
        ('Manifests\' + (Get-Comp 'packed' 3000) + '.manifest') = 'm'
        ((Get-Comp 'packed' 3000) + '\p.dll')             = "DCS$([char]1)tiny"
    }
    $checkpoint = @{ ((Get-Comp 'app' 1742) + '\f\app.dll') = @{ Packed = (New-Delta "app 1 $filler" "app 1742 $filler") } }    # KB5043080 packs its deltas again
    $month = @{
        ((Get-Comp 'app' 3000) + '\f\app.dll')            = (New-Delta "app 1742 $filler" "app 3000 $filler")
        ((Get-Comp 'app' 3000) + '\n\sub\extra.dll')      = (New-Delta '' 'app extra')
        ((Get-Comp 'whole' 3000) + '\raw.txt')            = (Get-Bytes 'stored whole')
        ((Get-Comp 'whole' 3000) + '\packed.txt')         = @{ Packed = "stored packed $filler" }
        ((Get-Comp 'brandnew' 3000) + '\n\new.dll')       = (New-Delta '' 'brand new')
        ((Get-Comp 'french' 3000 'fr-fr') + '\n\fr.dll')  = (New-Delta '' 'bonjour')
        ((Get-Comp 'serveronly' 3000) + '\f\srv.dll')     = (New-Delta "srv 1 $filler" "srv 3000 $filler")
        ((Get-Comp 'packed' 3000) + '\n\p.dll')           = (New-Delta '' 'the whole packed file')
    }
    $monthManifests = @('app', 'whole', 'brandnew', 'serveronly', 'packed', 'regonly', 'gap' | ForEach-Object { Get-Comp $_ 3000 }) + (Get-Comp 'french' 3000 'fr-fr')
    $lists[(Get-Comp 'whole' 3000)] = Get-List @{ 'raw.txt' = 'stored whole'; 'packed.txt' = "stored packed $filler"; 'same.mof' = 'did not change' }
    $lists[(Get-Comp 'app' 1742)] = Get-List @{ 'app.dll' = "app 1742 $filler" }
    $lists[(Get-Comp 'app' 3000)] = Get-List @{ 'app.dll' = "app 3000 $filler"; 'sub\extra.dll' = 'app extra' }
    $lists[(Get-Comp 'brandnew' 3000)] = Get-List @{ 'new.dll' = 'brand new' }
    $lists[(Get-Comp 'french' 3000 'fr-fr')] = Get-List @{ 'fr.dll' = 'bonjour' }
    $lists[(Get-Comp 'serveronly' 3000)] = Get-List @{ 'srv.dll' = "srv 3000 $filler" }
    $lists[(Get-Comp 'packed' 3000)] = Get-List @{ 'p.dll' = 'the whole packed file' }
    foreach ($n in 3100, 3200) { $lists[(Get-Comp 'whole' $n)] = Get-List @{ 'mark.txt' = 'FINDME-FINDME' } }
    $lists[(Get-Comp 'gap' 3000)] = Get-List @{ 'gap.mof' = 'changed, but not in the update' }
    $kit = "$t\Kit"; $patches = "$kit\26200\Patches"; New-Item -ItemType Directory $patches | Out-Null
    New-FakeMsu "$patches\a-month.msu" 3000 $month $monthManifests

    # Monthly MSU without KB5043080
    $rs = "$t\RS2\WinSxS"
    & $script $base -Destination $rs | Out-Null
    $out = (& $script $patches -Destination $rs *>&1 | Out-String) -replace '\s+', ' '
    Assert ($out -like '*KB5043080*') 'missing older file: says to add KB5043080'
    Assert (-not (Test-Path ("$rs\" + (Get-Comp 'app' 3000))) -and -not (Test-Path ("$rs\Manifests\" + (Get-Comp 'app' 3000) + '.manifest'))) 'a component that cannot be completed is left out whole'
    Assert ((Read-Rs ((Get-Comp 'whole' 3000) + '\raw.txt')) -eq 'stored whole') 'whole file added'
    Assert ((Read-Rs ((Get-Comp 'whole' 3000) + '\packed.txt')) -eq "stored packed $filler") 'packed whole file added'
    Assert ((Read-Rs ((Get-Comp 'whole' 3000) + '\same.mof')) -eq 'did not change') 'unchanged file that the MSU leaves out is taken from the older version'
    Assert (-not (Test-Path ("$rs\" + (Get-Comp 'gap' 3000))) -and -not (Test-Path ("$rs\Manifests\" + (Get-Comp 'gap' 3000) + '.manifest'))) 'an older version with another hash is not used'
    Assert ((Read-Rs ((Get-Comp 'brandnew' 3000) + '\new.dll')) -eq 'brand new') 'brand new component is added (n delta)'
    Assert (Test-Path ("$rs\Manifests\" + (Get-Comp 'brandnew' 3000) + '.manifest')) 'its manifest is added'
    Assert (Test-Path ("$rs\Manifests\" + (Get-Comp 'regonly' 3000) + '.manifest')) 'component with no files still gets its manifest'
    Assert ((Read-Rs ('SettingsManifests\' + (Get-Comp 'regonly' 3000) + '.manifest')) -eq "manifest $(Get-Comp 'regonly' 3000)" -and -not (Test-Path ("$rs\SettingsManifests\" + (Get-Comp 'whole' 3000) + '.manifest'))) 'settings manifest is added where the component has one'
    $cats = @(Get-ChildItem "$rs\Catalogs" | ForEach-Object { [IO.File]::ReadAllText($_.FullName) } | Sort-Object)
    Assert (($cats -join ',') -eq 'catalog 3000 [],catalog 3000 [en-US]') 'catalogs are added, but not those of other languages'
    Assert ((Get-ChildItem "$rs\Catalogs" | Where-Object { (Get-FileHash $_.FullName).Hash -ne $_.BaseName }).Count -eq 0) 'catalogs are named after their hash'
    Assert (-not (Get-ChildItem $rs -Recurse | Where-Object Name -match 'french|fr\.dll')) 'other languages are left out'
    Assert (-not (Get-ChildItem $rs -Recurse | Where-Object Name -match 'serveronly')) 'unknown component that needs an older file is left out'
    Assert ((Read-Rs ((Get-Comp 'packed' 3000) + '\p.dll')) -eq 'the whole packed file') 'compressed file is replaced by the rebuilt whole one'
    Assert ((Read-Rs 'amd64_stack_31bf3856ad364e35_10.0.26100.3000_none_00000000000000aa\stack.dll') -eq 'stack 3000') 'servicing stack CAB inside the MSU is loaded'
    Assert (-not (Get-ChildItem $rs -Recurse | Where-Object { $_.FullName -match '\\[nf]\\' })) 'no delta folders end up in the repair source'

    # Add KB5043080 (newer file date, so sorting by date would put it last)
    New-FakeMsu "$patches\z-checkpoint.msu" 1742 $checkpoint @((Get-Comp 'app' 1742))
    (Get-Item "$patches\z-checkpoint.msu").LastWriteTime = (Get-Date).AddDays(1)
    & $script $patches -Destination $rs *>&1 | Out-Null
    Assert ((Read-Rs ((Get-Comp 'app' 1742) + '\app.dll')) -eq "app 1742 $filler") 'f delta, itself packed, rebuilt from the original file'
    Assert ((Read-Rs ((Get-Comp 'app' 3000) + '\app.dll')) -eq "app 3000 $filler") 'KB5043080 goes first and the skipped component is completed'
    Assert ((Read-Rs ((Get-Comp 'app' 3000) + '\sub\extra.dll')) -eq 'app extra') 'subfolders are kept'
    $rows = @(Import-Csv "$t\RS2\builds.csv")
    Assert ($rows.Count -eq 3 -and ($rows | Measure-Object FilesSkipped -Sum).Sum -eq 1) 'builds.csv has one row per update and counts the one file that could not be completed'
    $before = (Get-ChildItem $rs -Recurse -File).Count
    $out = & $script $patches -Destination $rs *>&1 | Out-String
    Assert (([regex]::Matches($out, 'Already loaded')).Count -eq 2 -and (Get-ChildItem $rs -Recurse -File).Count -eq $before) 'running again skips both updates, as nothing new could complete them'
    Assert ((Get-ChildItem $patches).Count -eq 2) 'the updates are left in Patches'

    # CABs, loose and inside a small MSU
    $c = "$t\netcab"; $net = Get-Comp 'whole' 4000; New-Item -ItemType Directory "$c\$net" | Out-Null
    [IO.File]::WriteAllText("$c\$net\net.dll", 'net 4000'); [IO.File]::WriteAllText("$c\$net.manifest", (Get-List @{ 'net.dll' = 'net 4000' })); [IO.File]::WriteAllText("$c\update.mum", (Get-Mum 'Package_for_DotNetRollup_481' '10.0.9999.1'))
    New-Item -ItemType Directory "$t\smallmsu" | Out-Null
    New-Cab $c "$t\smallmsu\net.cab"; [IO.File]::WriteAllText("$t\smallmsu\info.txt", 'x')
    New-Cab "$t\smallmsu" "$t\net.msu"
    $out = & { $ErrorActionPreference = 'Continue'; & "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe" "$t\net.msu" -Destination $rs 2>&1 | Out-String }
    Assert ($LASTEXITCODE -and ($out -replace '\s+', ' ') -like '*no valid signature of Microsoft*' -and -not (Test-Path "$rs\$net")) 'an update that Microsoft did not sign is refused'
    & $script "$t\net.msu" -Destination $rs *>&1 | Out-Null
    Assert ((Read-Rs "$net\net.dll") -eq 'net 4000') 'CAB inside a small MSU is loaded'

    # Microsoft's own CABs: files under numbers, some as a delta on another file of the same CAB. Only the index in the CAB has the names
    $c = "$t\numbered"; $num = Get-Comp 'whole' 4100; New-Item -ItemType Directory $c | Out-Null
    $files = @(
        @{ Name = 'update.mum'; Stored = 'update.mum'; Text = (Get-Mum 'Package_for_DotNetRollup_481' '10.0.9999.2') }
        @{ Name = "$num.manifest"; Stored = "$num.manifest"; Text = (Get-List @{ 'raw.dll' = 'numbered raw'; 'sub\one.dll' = "one $filler"; 'two.dll' = "two $filler" }) }
        @{ Name = "$num\raw.dll"; Stored = '0'; Text = 'numbered raw' }
        @{ Name = "$num\sub\one.dll"; Stored = '1'; Text = "one $filler"; From = '' }
        @{ Name = "$num\two.dll"; Stored = '2'; Text = "two $filler"; From = "one $filler"; Basis = 4 })
    $xml = '<?xml version="1.0" encoding="UTF-8"?><Container name="x.cab" type="CAB" length="1" version="1" xmlns="urn:ContainerIndex"><Description/><Files>'; $i = 0
    foreach ($x in $files) {
        $i++; $whole = Get-Bytes $x.Text; $store = $whole; $type = 'RAW'; $basis = ''
        if ($null -ne $x.From) { $type = 'PA30'; $store = [MakeDelta]::Create([Text.Encoding]::ASCII.GetBytes($x.From), $whole) }
        if ($x.Basis) { $basis = "<Basis file=`"$($x.Basis)`"/>" }
        [IO.File]::WriteAllBytes("$c\$($x.Stored)", $store)
        $xml += "<File id=`"$i`" name=`"$($x.Name)`" length=`"$($whole.Length)`" time=`"134408837720000000`" attr=`"32`"><Hash alg=`"SHA256`" value=`"$((Get-Sha $whole).ToLower())`"/><Delta><Source type=`"$type`" name=`"$($x.Stored)`"><Hash alg=`"SHA256`" value=`"$((Get-Sha $store).ToLower())`"/></Source>$basis</Delta></File>"
    }
    [IO.File]::WriteAllText("$c\_manifest_.cix.xml", "$xml</Files></Container>")
    New-Cab $c "$t\numbered.cab"
    & $script "$t\numbered.cab" -Destination $rs *>&1 | Out-Null
    Assert ((Test-Path "$rs\$num\raw.dll") -and (Read-Rs "$num\raw.dll") -eq 'numbered raw') 'CAB with numbered files: they get their real names'
    Assert ((Read-Rs "$num\sub\one.dll") -eq "one $filler" -and (Read-Rs "$num\two.dll") -eq "two $filler") 'CAB with numbered files: deltas inside it are rebuilt'
    [IO.File]::WriteAllText("$c\update.mum", (Get-Mum 'Package_for_SafeOSDU' '26100.5000.1.1')); New-Cab $c "$t\safeos.cab"
    $out = & $script "$t\safeos.cab" -Destination $rs *>&1 | Out-String
    Assert ($out -like '*not needed*') 'SafeOS update is skipped without an error'

    # .NET numbers its components 10.0.27000.x; what counts is the Windows version the update says it is for
    $n27 = (Get-Comp 'whole' 5) -replace '26100', '27000'; $c27 = "$t\net27"; New-Item -ItemType Directory "$c27\$n27" | Out-Null
    [IO.File]::WriteAllText("$c27\$n27\net.dll", 'net 27000'); [IO.File]::WriteAllText("$c27\$n27.manifest", (Get-List @{ 'net.dll' = 'net 27000' }))
    $mum27 = Get-Mum 'Package_for_DotNetRollup_481' '10.0.9998.1'
    [IO.File]::WriteAllText("$c27\update.mum", $mum27); New-Cab $c27 "$t\net27other.cab"
    Assert-Refuses "$t\net27other.cab" '*different Windows family*' '.NET update that does not name this Windows version is refused'
    [IO.File]::WriteAllText("$c27\update.mum", $mum27.Replace(' /></assembly>', '><parent><assemblyIdentity name="Microsoft-Windows-ProfessionalEdition" version="10.0.26100.1" /></parent></package></assembly>')); New-Cab $c27 "$t\net27.cab"
    try { & $script "$t\net27.cab" -Destination $rs *>&1 | Out-Null } catch { Write-Host "$_" }
    Assert (Test-Path "$rs\$n27\net.dll") '.NET update for this Windows version is loaded'

    # Things that must be refused
    $month[((Get-Comp 'whole' 3100) + '\mark.txt')] = (Get-Bytes 'FINDME-FINDME')
    New-FakeMsu "$t\damaged.msu" 3100 $month ($monthManifests + (Get-Comp 'whole' 3100))
    $b = [IO.File]::ReadAllBytes("$t\damaged.msu"); $at = [Text.Encoding]::ASCII.GetString($b).IndexOf('FINDME-FINDME'); Assert ($at -gt 0) 'damage test found the piece'
    $b[$at] = 0x58; [IO.File]::WriteAllBytes("$t\damaged.msu", $b)
    $before = (Get-ChildItem $rs -Recurse -File).Count
    Assert-Refuses "$t\damaged.msu" '*not loaded*' 'damaged MSU is refused'
    Assert ((Get-ChildItem $rs -Recurse -File).Count -eq $before) 'nothing is copied from a damaged MSU'
    $psf = "$t\msu_badpiece\outer\Windows11.0-KB3200-x64.psf"
    $month.Remove((Get-Comp 'whole' 3100) + '\mark.txt')
    $month[((Get-Comp 'whole' 3200) + '\mark.txt')] = (Get-Bytes 'FINDME-FINDME')
    New-FakeMsu "$t\badpiece.msu" 3200 $month ($monthManifests + (Get-Comp 'whole' 3200))
    $b = [IO.File]::ReadAllBytes($psf); $b[[Text.Encoding]::ASCII.GetString($b).IndexOf('FINDME-FINDME')] = 0x58; [IO.File]::WriteAllBytes($psf, $b)
    Remove-Item "$t\badpiece.msu"; & $wimlib capture "$t\msu_badpiece\outer" "$t\badpiece.msu" 'x' --compress=none | Out-Null
    Assert-Refuses "$t\badpiece.msu" "*does not match Microsoft's hash*" 'piece that fails the hash check is refused'
    Assert ((Get-ChildItem $rs -Recurse -File).Count -eq $before) 'nothing is copied when one piece is bad'
    $lists[(Get-Comp 'whole' 3300)] = Get-List @{ 'x.txt' = 'what the manifest wants' }
    New-FakeMsu "$t\wrong.msu" 3300 @{ ((Get-Comp 'whole' 3300) + '\x.txt') = (Get-Bytes 'something else') } @((Get-Comp 'whole' 3300))
    Assert-Refuses "$t\wrong.msu" '*does not match the hash in its manifest*' 'finished file that does not match its manifest is refused'
    New-FakeMsu "$t\w22631.msu" 7376 @{ ((Get-Comp 'whole' 7376) + '\x.txt') = (Get-Bytes 'x') } @((Get-Comp 'whole' 7376)) '22621.7376.1.1'
    Assert-Refuses "$t\w22631.msu" '*different Windows family*' 'update for another Windows family is refused'
    # Clean-up: not in the script, so forge_cli directly
    $keep = { $ErrorActionPreference = 'Continue'; & "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe" keep @args 2>&1 | Out-String }
    # No times of folders: Windows shows those late
    $listing = { Get-ChildItem "$t\RS2" -Recurse -Force | ForEach-Object { "$($_.FullName) $(if (-not $_.PSIsContainer) { "$($_.Length) $($_.LastWriteTimeUtc.Ticks)" })" } | Out-String }
    $before = & $listing
    $out = & $keep "$t\RS2" 600
    Assert ($out -match '(?s)[1-9]\d* components to remove.*Nothing was changed' -and (& $listing) -eq $before) 'keep without -Yes shows the plan and changes nothing'
    foreach ($bad in @('999'), @('600', '-Maybe'), @('600x', '-Yes'), @('600', '3000', '-Yes')) { & $keep "$t\RS2" @bad | Out-Null; Assert ($LASTEXITCODE -and (& $listing) -eq $before) "keep $bad is refused" }
    $out = & $keep "$t\typo" 600 -Yes
    Assert ($out -like '*no repair source*' -and -not (Test-Path "$t\typo")) 'keep does not create a source'
    # A list that names something that is not there
    $list = (Get-ChildItem "$t\RS2\builds\0x*.txt").FullName; $was = [IO.File]::ReadAllText($list)
    [IO.File]::WriteAllText($list, (Get-Comp 'gone' 600) + "`n" + $was)
    $out = & $keep "$t\RS2" 600
    [IO.File]::WriteAllText($list, $was)
    $at = $out.IndexOf('WARNING: Build 600 is not complete')
    Assert ($at -ge 0 -and $at -lt $out.IndexOf((Get-Comp 'whole' 4000))) 'keep names an incomplete build before the list'
    # Interrupted, because a file is in use; then another build is added
    $inUse = [IO.File]::OpenRead("$rs\$(Get-Comp 'whole' 4000)\net.dll")
    $out = & $keep "$t\RS2" 600 -Yes
    Assert ($LASTEXITCODE -and $out -match 'whole.*again to finish it') 'keep stops at a folder in use and says how to go on'
    $inUse.Close()
    $out = & $keep "$t\RS2" '600,3000' -Yes
    Assert ($LASTEXITCODE -and $out -like '*Finishing an earlier clean-up. It keeps 600 *Build 3000 is not in builds.csv*') 'the unfinished clean-up is finished first, and a build it removed cannot be kept'
    & $keep "$t\RS2" 600 -Yes | Out-Null
    $builds = (Import-Csv "$t\RS2\builds.csv").Build
    Assert (-not $LASTEXITCODE -and ($builds -join ' ') -eq '26200.600 26100.1742 10.0.9999.1 10.0.9999.2 10.0.9998.1') 'keep -Yes drops the rows of the other builds, not of KB5043080 and .NET'
    Assert (-not (Test-Path "$rs\$(Get-Comp 'whole' 4000)") -and (Test-Path "$rs\$(Get-Comp 'app' 1742)") -and (Test-Path "$rs\$n27") -and -not (Test-Path "$t\RS2\_removed")) 'keep -Yes removes newer components and nothing else'
    # The script loads something between two runs of a clean-up: the plan is out of date
    & $script $patches -Destination $rs *>&1 | Out-Null
    $before = (Get-ChildItem $rs -Recurse -File).Count
    $env:FORGE_STOP_AT = 'clean-moved'; & $keep "$t\RS2" 600 -Yes | Out-Null; $env:FORGE_STOP_AT = $null
    Assert ($LASTEXITCODE -eq 99 -and (Test-Path "$t\RS2\_removed\plan.txt") -and (Get-ChildItem $rs -Recurse -File).Count -lt $before) 'FORGE_STOP_AT ends the program in the middle of a clean-up'
    $row = (Import-Csv "$t\RS2\builds.csv")[0]; $row.Build = '26200.700'; $row.ImageId = '0x7/1'; $row | Export-Csv "$t\RS2\builds.csv" -Append -NoTypeInformation 3>$null
    $rows = (Import-Csv "$t\RS2\builds.csv").Count
    $out = & $keep "$t\RS2" 600 -Yes
    Assert ($LASTEXITCODE -eq 1 -and $out -like '*is undone*was undone*run it again*') 'keep -Yes stops after it undid an earlier clean-up'
    Assert (-not (Test-Path "$t\RS2\_removed") -and (Get-ChildItem $rs -Recurse -File).Count -eq $before -and (Import-Csv "$t\RS2\builds.csv").Count -eq $rows) 'and removes nothing'
    & $keep "$t\RS2" 600 -Yes | Out-Null
    Assert (-not $LASTEXITCODE -and (Get-ChildItem $rs -Recurse -File).Count -lt $before) 'the next run cleans up'

    # Starting over
    $forge = { $ErrorActionPreference = 'Continue'; & "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe" @args -AllowUnsigned 2>&1 | Out-String }
    $before = & $listing
    $out = & $forge startover "$t\RS2" $base "$t\net.msu"
    Assert (-not $LASTEXITCODE -and $out -like "*$base*net.msu*Nothing was changed*" -and (& $listing) -eq $before) 'startover without -Yes says what it would do and changes nothing'
    $out = & $forge startover "$t\RS2" "$t\rtm\install.wim" -Yes
    Assert ($LASTEXITCODE -and $out -like '*updates were not applied*' -and (& $listing) -eq $before) 'startover with an image that fails changes nothing'
    foreach ($arguments in @('startover', "$t\typo", $base, '-Yes'), @('status', "$t\typo"), @('deleteold', "$t\typo", '-Yes')) { $out = & $forge @arguments; Assert ($LASTEXITCODE -and $out -like '*no repair source*' -and -not (Test-Path "$t\typo")) "$($arguments[0]) does not create a source" }
    $out = & $forge startover "$t\RS2" $base "$t\damaged.msu" "$t\net.msu" -Yes
    Assert ($LASTEXITCODE -eq 1 -and $out -like '*patches are not in the new source:*damaged.msu*not with all patches*') 'startover names the patch that failed'
    Assert (((Import-Csv "$t\RS2\builds.csv").Build -join ' ') -eq '26200.600 10.0.9999.1' -and (Read-Rs "$net\net.dll") -eq 'net 4000' -and -not (Test-Path "$rs\$n27")) 'the new source has the image and the other patch, and nothing of the old one'
    Assert ((Test-Path "$t\RS2\WinSxS_old\$n27") -and (Test-Path "$t\RS2\builds_old.csv") -and (Test-Path "$t\RS2\builds_old") -and -not (Test-Path "$t\RS2\_new")) 'the old source is kept beside it'
    $before = & $listing
    $out = & $forge startover "$t\RS2" $base -Yes
    Assert ($LASTEXITCODE -and $out -like '*WinSxS_old is left from an earlier start over. Delete it first.*' -and (& $listing) -eq $before) 'startover wants the last old source deleted first'
    & $forge deleteold "$t\RS2" | Out-Null
    Assert (-not $LASTEXITCODE -and (& $listing) -eq $before) 'deleteold without -Yes deletes nothing'
    & $forge deleteold "$t\RS2" -Yes | Out-Null
    Assert (-not $LASTEXITCODE -and ((Get-ChildItem "$t\RS2" -Force).Name -join ' ') -eq 'builds WinSxS builds.csv') 'deleteold -Yes deletes the old source only'
    $inUse = [IO.File]::OpenRead("$rs\$net\net.dll")
    $out = & $forge startover "$t\RS2" $base -Yes
    Assert ($LASTEXITCODE -eq 1 -and $out -like '*still in place*forge_cli status*' -and (Read-Rs "$net\net.dll") -eq 'net 4000') 'startover says when the old source is in use, and leaves it in place'
    $out = & $forge "$t\net.msu" -Destination $rs
    Assert ($LASTEXITCODE -and $out -like '*still in place*nothing in this repair source can be changed*') 'nothing is loaded while the new source waits'
    $out = & $forge status "$t\RS2"
    Assert ($LASTEXITCODE -eq 1 -and $out -like '*WARNING: *26200.600  Professional*10.0.9999.1*') 'status shows the builds and the warning'
    $inUse.Close()
    $out = & $forge status "$t\RS2"
    Assert (-not $LASTEXITCODE -and $out -like '*26200.600  Professional*' -and $out -notlike '*10.0.9999.1*' -and $out -notlike '*WARNING*' -and -not (Test-Path "$rs\$net")) 'status puts the new source in place once the old one is free'
    Move-Item $rs "$t\elsewhere"
    $before = (Get-ChildItem "$t\RS2" -Recurse).Count
    $out = & $forge status "$t\RS2"
    Assert ($LASTEXITCODE -eq 1 -and $out -like '*WinSxS is missing or empty*rename WinSxS_old to WinSxS, builds_old.csv to builds.csv, builds_old to builds.*' -and (Get-ChildItem "$t\RS2" -Recurse).Count -eq $before) 'status names the old source if the new one is gone'
    Write-Host "ALL PASSED (PowerShell $($PSVersionTable.PSVersion))" -ForegroundColor Green
}
finally { if (Test-Path $t) { Remove-Item $t -Recurse -Force } }
