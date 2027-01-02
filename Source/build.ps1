# Configure, build (Release) and optionally run the unit tests. -Package makes dist\, with only what the program needs. -Setup does that too, and makes release\WinSxSForge_Setup.exe. Run from the project folder.
param([switch]$Test, [switch]$Package, [switch]$Setup)
$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot
$wimlib = "$project\Source\third_party\wimlib"
if (-not (Test-Path "$wimlib\wimlib.h")) { throw "Missing: $wimlib\wimlib.h. Take it from the devel folder of wimlib-1.14.4-windows-x86_64-bin.zip (https://wimlib.net/downloads/)." }
if (-not (Test-Path "$project\Tools\libwim-15.dll")) { throw "Missing: $project\Tools\libwim-15.dll. Take it from wimlib-1.14.4-windows-x86_64-bin.zip (https://wimlib.net/downloads/)." }
# The files that the releases are built with. wimlib.net gives no checksums: these are of the zip from there, 2026-12-26
foreach ($file in @("$project\Tools\libwim-15.dll", '6480B53D4ECD4423AF9E100FE15E3D2C3D114EFF33FBA07977E46C1AB124342E'), @("$wimlib\wimlib.h", 'F72917A31A956B4B3C158477C7595439B97E3E9C90F2CA21A082699D69446901')) {
    if ((Get-FileHash $file[0]).Hash -ne $file[1]) { throw "Not the file of wimlib 1.14.4: $($file[0])" }
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
# -requires skips Build Tools installs that lack the bundled CMake or the C++ compiler
$vs = & $vswhere -latest -products * -property installationPath -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 Microsoft.VisualStudio.Component.VC.CMake.Project
if (-not $vs) { throw 'No Visual Studio with the C++ tools and CMake found.' }
if (-not (Test-Path "$wimlib\libwim.lib")) {
    # The libwim.lib in the wimlib zip is made with MinGW, and /DELAYLOAD does not work with it
    $bin = Get-ChildItem "$vs\VC\Tools\MSVC\*\bin\Hostx64\x64" | Select-Object -Last 1 -ExpandProperty FullName
    $names = & "$bin\dumpbin.exe" /nologo /exports "$project\Tools\libwim-15.dll" | Select-String '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]{8}\s+(wimlib_\w+)' | ForEach-Object { $_.Matches[0].Groups[1].Value }
    Set-Content "$wimlib\libwim.def" (@('LIBRARY libwim-15.dll', 'EXPORTS') + $names)
    & "$bin\lib.exe" /nologo /machine:x64 "/def:$wimlib\libwim.def" "/out:$wimlib\libwim.lib"
    if ($LASTEXITCODE) { throw 'Could not make libwim.lib.' }
}
$cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake -S "$project\Source" -B "$project\build" -G 'Visual Studio 18 2026' -A x64 -DCMAKE_GENERATOR_INSTANCE="$vs"
if ($LASTEXITCODE) { throw 'CMake configure failed.' }
& $cmake --build "$project\build" --config Release --parallel
if ($LASTEXITCODE) { throw 'Build failed.' }
if ($Test) {
    & "$project\build\bin\Release\forge_tests.exe"
    if ($LASTEXITCODE) { throw 'Unit tests failed.' }
}
if ($Package -or $Setup) {
    $dist = "$project\dist"
    if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
    New-Item -ItemType Directory "$dist\Tools" | Out-Null
    Copy-Item "$project\build\bin\Release\WinSxSForge.exe" $dist
    Copy-Item "$project\docs\guide.md" "$dist\README.md"       # the README on GitHub needs its pictures
    Copy-Item "$project\Tools\libwim-15.dll" "$dist\Tools"
    Copy-Item "$project\LICENSE" "$dist\LICENSE.txt"
    Copy-Item "$project\Licenses" $dist -Recurse
    Get-ChildItem $dist -Recurse -File | ForEach-Object { "$($_.FullName)  $($_.Length)" }
}
if ($Setup) {
    $iscc = "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Missing: Inno Setup 6 (https://jrsoftware.org/isinfo.php).' }
    & $iscc /Qp "$project\Source\setup.iss"
    if ($LASTEXITCODE) { throw 'Could not make the setup.' }
    # Reads the dumps of this very build, and no other
    Copy-Item "$project\build\bin\Release\WinSxSForge.pdb" "$project\release"
    Get-ChildItem "$project\release" -File | ForEach-Object { "$($_.FullName)  $($_.Length)" }
}
