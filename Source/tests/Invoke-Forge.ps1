# Runs forge_cli.exe with the arguments of Update-RepairSource.ps1 and behaves like it: output is passed on, a failure is thrown.
# -AllowUnsigned: the updates of the tests are fakes, which Microsoft did not sign.
param([Parameter(Position = 0)][string]$Path, [string]$Destination)
$ErrorActionPreference = 'Continue'    # 5.1 turns the program's stderr into a terminating error under Stop
$errors = New-Object 'Collections.Generic.List[string]'
& "$PSScriptRoot\..\..\build\bin\Release\forge_cli.exe" $Path -Destination $Destination -AllowUnsigned 2>&1 |
    ForEach-Object { if ($_ -is [Management.Automation.ErrorRecord]) { $errors.Add("$_") } else { $_ } }
if ($LASTEXITCODE) { throw ($errors -join "`n") }
