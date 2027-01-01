<div align="center">

<img src="assets/logo.png" alt="WinSxSForge logo" width="96">

# WinSxSForge

**Turn a Windows ISO and its updates into one repair file that DISM can fix your PCs from.**

For IT admins and repair technicians. Repairs Windows 10 and 11, runs on Windows 11 24H2 or newer.

[![Latest release](https://img.shields.io/github/v/release/BlackBoxAgents/WinSxSForge?label=release)](https://github.com/BlackBoxAgents/WinSxSForge/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/BlackBoxAgents/WinSxSForge/total)](https://github.com/BlackBoxAgents/WinSxSForge/releases)
[![Licence: MIT](https://img.shields.io/github/license/BlackBoxAgents/WinSxSForge)](LICENSE)
![Repairs Windows 10 and 11](https://img.shields.io/badge/repairs-Windows%2010%20%7C%2011%20x64-0078D4)
![Status: test build](https://img.shields.io/badge/status-test%20build-orange)

[**Download**](https://github.com/BlackBoxAgents/WinSxSForge/releases/latest) · [Quick start](#quick-start) · [Full guide](docs/guide.md) · [Report a problem](https://github.com/BlackBoxAgents/WinSxSForge/issues/new/choose)

<img src="assets/home.png" alt="Home page of WinSxSForge: a list of Windows images, with Windows 11 24H2 Pro loaded" width="850">

</div>

| Pick the updates | Copy the WIM and get the DISM command |
| :---: | :---: |
| <img src="assets/download-updates.png" alt="Download window: monthly and .NET updates from the Microsoft Update Catalog, with check marks" width="420"> | <img src="assets/copy.png" alt="Copy page: network share, folder or USB drive, with the DISM repair command below" width="420"> |

<div align="center"><sub>Screenshots are from versions 0.05 to 0.07. Some buttons have changed since.</sub></div>

## What it does

`DISM /RestoreHealth` can stop with `0x800f081f`, "the source files could not be found", for example because a plain Windows ISO is older than the PC it should repair. WinSxSForge makes a source that has the newer files too.

- **One file to repair from.** It packs the `WinSxS` of one Windows edition, with Microsoft's updates added, into a single WIM.
- **Finds the updates for you.** It searches the Microsoft Update Catalog, downloads the monthly and .NET updates, and verifies them.
- **Puts the WIM where your PCs can reach it.** It copies to a network share, folder or USB drive, and compares the copy with the original.
- **Gives you the command.** The DISM line for your file is ready to copy.
- **Checks a repair log.** It shows whether the components that a `CBS.log` or DISM log names are in your WIM.

## Who this is for / not for

| ✅ For you if | ❌ Not for you if |
| --- | --- |
| You look after several Windows PCs, as an admin, in a help desk or as a repair technician | You have one PC with internet access. Try `DISM /Online /Cleanup-Image /RestoreHealth` first: it needs no source |
| Your PCs cannot get repair files from Windows Update, because they are offline or blocked from it | You want to customise, slim down or install Windows. This only makes a repair source |
| You repair **Windows 11 22H2 or newer**, or **Windows 10 2004 to 22H2**, x64 | You repair ARM64, 32-bit, Windows Server or older versions of Windows |
| You have a **Windows 11 24H2 or newer** x64 PC to run it on, with about 32 GB free | You can only run it on Windows 10 or an older Windows 11 |
| You can test a new tool before you rely on it | You need a signed program that is proven in production |

> [!WARNING]
> **This is a test build.** WIMs for Windows 11 and Windows 10 were made from real images and checked with earlier versions. DISM has repaired one file on one PC from a WIM with the same layout, but not yet from a WIM of version 0.09. Keep the repair source you use now until your own PCs have been repaired from the new one.

## Quick start

1. **Install.** Download `WinSxSForge_Setup.exe` from the [latest release](https://github.com/BlackBoxAgents/WinSxSForge/releases/latest), [check it](#trust-and-verification), and run it.
2. **Load.** On **Home**, press **File**, choose a Windows ISO, WIM, ESD or SWM, select the edition, and press **Load**.
3. **Add updates.** On **Updates**, press **Download**, check the builds that your PCs have, and press **Enqueue**.
4. **Build.** On **Apply**, press **Process**. One monthly update and the WIM took 20 to 60 minutes in tests.
5. **Copy.** On **Copy**, choose a share, folder or USB drive.
6. **Repair.** On the broken PC, run the line from the **Copy** page as administrator, then `sfc /scannow`:

```bat
DISM /Online /Cleanup-Image /RestoreHealth /Source:"wim:\\server\share\WinSxS_Win11-25H2_Pro_12-26.wim:1" /LimitAccess
sfc /scannow
```

Add the monthly update of **each build your PCs have**, not only the newest: a PC is repaired with the files of the build it is on. The [full guide](docs/guide.md) explains this and every page of the program.

## Trust and verification

**The setup is not code-signed yet.** Windows SmartScreen may warn about it, and some antivirus programs run a new version in a sandbox first. Download it only from [this repository's releases](https://github.com/BlackBoxAgents/WinSxSForge/releases), and compare its checksum before you run it:

```powershell
# In the folder with both downloaded files: WinSxSForge_Setup.exe and WinSxSForge_Setup.exe.sha256
$expected = (Get-Content .\WinSxSForge_Setup.exe.sha256).Split(' ')[0]
(Get-FileHash .\WinSxSForge_Setup.exe -Algorithm SHA256).Hash -eq $expected
```

`True` means that the download is the file that was published. It does not prove who made it; only a signature could do that.

What the program does on your PC:

- **No telemetry.** It goes online only when you search for or download updates. See [PRIVACY.md](PRIVACY.md).
- **No administrator rights** to run. The setup asks for them only to install for all users.
- **Your images are only read**, never changed.
- **Updates are checked** for Microsoft's digital signature, and downloads against the checksum in the catalog.
- **The source is all here.** You can [build it yourself](docs/guide.md#for-developers).

## Help and feedback

Did a repair work, or fail? Both are useful: [open an issue](https://github.com/BlackBoxAgents/WinSxSForge/issues/new/choose). In the program, **Make a report...** makes a zip file with the logs. Look into it before you attach it, and never post crash dumps (`.dmp`) in public.

## Licence

[MIT](LICENSE). WinSxSForge uses [wimlib](https://wimlib.net) by Eric Biggers, unchanged, under the LGPL 3 or later; its licence texts are in [`Licenses/wimlib`](Licenses/wimlib). It passes on no Microsoft files. WinSxSForge is not made or endorsed by Microsoft.
