# WinSxSForge design

Date: 2026-12-16. Status: built. Corrected on 2026-12-17 where the program differs.

Items marked **(my call)** were not discussed with the owner. They can be changed.

## What it is and why

A C++ Windows program that builds and maintains a WinSxS repair source in a folder the user picks. It downloads Microsoft patches itself. PCs then repair from that folder, usually over a network share:

```
DISM /Online /Cleanup-Image /RestoreHealth /Source:"<folder>\WinSxS" /LimitAccess
```

It takes over from `C:\Users\owner\RepairSource\Update-RepairSource.ps1` ("the script"), which has fixed folder locations, cannot download, and never removes anything. The owner's current source is 94 GB. The newest version of each component is about 10 GB of that.

## The jobs it does

1. **New.** The folder is empty. The user picks a WIM, ESD or ISO. The program builds the source from it, then adds patches.
2. **Monthly.** The source exists. The user adds patches, downloaded or already on disk, once or several times a month.
3. **Clean up.** The source has grown. The user picks one of two ways, and can add patches in the same run:
   - **Keep only the builds I tick.**
   - **Start over from an ISO or WIM.**

## Not included

- Windows older than 24H2. Arm64. Languages other than English and neutral. Editions other than Pro and Enterprise. (The last three are the script's limits today.)
- Downloading ISOs or WIMs. The user supplies them.
- Running DISM on PCs, schedules, running without a window.

## What would make it a failure

- A bad file reaches the repair source.
- A clean-up removes a file that a kept build needs, or leaves the user with no working source.
- It loads something differently from the script without anyone noticing.

## What the user sees

One window **(my call)**:

```
 Folder:  [ D:\RepairSource\26200                   ] [Browse] [Open]
          Windows 24H2/25H2/26H2 - 94 GB - newest build 10251

 Start from / clean up
  (•) Leave what is there, only add patches (recommended)
  ( ) Keep only the builds I tick
        [x] 10251  [x] 10248  [x] 9974  [ ] 9818  [ ] 9711 ...
        Size after clean-up: about 43 GB
  ( ) Start over from an ISO or WIM   [                    ] [Browse]

 Patches                         Month [ last 3 v ]  KB [        ] [Find]
  [x] 2026-12 Cumulative Update   KB5143899  10253   5057 MB
  [ ] 2026-12 Cumulative Update   KB5143579  10251   loaded 12/15
  [ ] 2026-12 .NET 25H2           KB5137282           loaded 12/15
  [ ] 2026-11 Preview             KB5132057  10075   5044 MB
  [x] KB5043080 (needed by the patches above)         509 MB
  [Add files...]           Save downloads in [ ...\Patches ] [Browse]

 WinSxS.wim: [ Full rebuild (recommended) v ]  made 2026-12-22 12:55, up to date   [ ] Make it after each Start   [Make it now]

 Downloading KB5143899   [#########-----------]  41%   2.1 of 5.1 GB
 [log of steps and warnings]
          [Delete the old source...] [Copy DISM command] [Start] [Cancel]
```

A folder must be opened before anything can be started. "Delete the old source..." is there only while an old source from a start over is left.

- In an empty folder, only "Start with an ISO or WIM" is available.
- "Add files" takes MSU and CAB, and also WIM, ESD and ISO, because the script can add further images to an existing source **(my call)**.
- The folder is remembered. So is the download folder, which starts as `Patches` inside the chosen folder.
- Every step shows real progress. Cancel leaves the repair source as it was before the current file. A clean-up that has begun to move files, and the deleting of an old source, cannot be cancelled.
- Before Start, the window shows how many patches it will download and their total size.
- At the end it says what was added, what was left out and why, in the same terms as the script. A log file is kept **(my call)**.

## The folder

Same layout as the script's `26200` folder, so the two can be used on the same source:

| Item | Use |
|---|---|
| `WinSxS\` | the repair source |
| `builds.csv` | what is loaded; same columns as the script |
| `builds\` | new: one file per loaded image or patch, listing the component folders it uses. The last line is a checksum |
| `WinSxS.wim` | the whole source as one file, if the user wants it. `WinSxS.wim.tmp`: the new one, until it has been checked |
| `Patches\` | downloaded patches; never deleted by the program |
| `_staging\`, `_running.lock` | same names and meaning as in the script |
| `_new\`, `_removed\` | only while cleaning up |
| `WinSxS_old\`, `builds_old.csv`, `builds_old\` | the old source after a start over, until the user has it deleted |

If the user picks a folder that is itself named `WinSxS`, its parent is used. A folder inside this PC's Windows folder is refused.

## Windows versions

The script only accepts family `26100`. The program reads the family from the ISO or WIM a folder was started with, and refuses images and patches of another family. For a source that already exists, it reads the family from the versions of its `amd64_microsoft-windows-ntdll_*` folders. One folder holds one family.

Known today: 24H2, 25H2 and 26H2 share family 26100. 26H1 is family 28000 and needs its own folder. Version names per family sit in one table in the code. For a family not in the table, KB search and adding files still work.

## Finding and downloading patches

There is no official API. These were checked on 2026-12-16:

- `https://www.catalog.update.microsoft.com/Search.aspx?q=...` returns a table with title, date and size. Searching `Cumulative Update Windows 11 version 25H2 x64 2026-12` gives exactly the five patches of that month. Searches without "Cumulative Update" return hundreds of drivers.
- A POST to `DownloadDialog.aspx` with the update ID returns direct links, file names, SHA-1 and SHA-256 (Base64) for every file the patch needs. For KB5143579 it returns KB5043080 as well.
- That SHA-256 equals the `ImageId` the script wrote in `builds.csv` for the same file. So loaded patches can be recognised before downloading.
- The download server reports file size and accepts partial requests.

Rules:

- One search per version name and month. The default is the last three months **(my call)**.
- Leave out Safe OS, Setup and arm64 entries. Show previews, labelled and not ticked **(my call)**.
- The same patch listed under several Windows versions is one row.
- Other files in the download dialog, such as KB5043080, are ticked automatically unless already loaded.
- Download with BITS, so a 5 GB download continues after an interruption. Tested with KB5043080 on 2026-12-16, including stopping and going on.
- Only download over HTTPS, from Microsoft's download hosts. Check SHA-256 before use; a file that fails is deleted and reported.
- If the page cannot be read, say so plainly, and offer the catalog website and "Add files". Nothing else stops working.

## Loading images and patches

A C++ version of what the script does, with the same results. The script is the specification: every check and refusal in it stays. In particular:

- Component choice, build order (images first, then patches by servicing version), and the rule that a component is added whole or not at all.
- All hash checks: packed piece, unpacked piece, finished file against its manifest.
- Prepare in `_staging`, then move in by rename. Whole files replace compressed ones, never the reverse.
- The lock file, so the script and the program wait for each other.
- Skipping what `builds.csv` lists, including the retry rule for patches that left files out.

Parts used: `libwim-15.dll` for WIM, ESD and large MSU files (it reports progress and can be cancelled), `UpdateCompression.dll` for deltas, Windows' own functions for CAB, ISO mounting and hashing. No PowerShell, `wimlib-imagex.exe` or `expand.exe`. No administrator rights.

Free space is checked before each file is loaded, on the source drive, and for patches also on the temp drive (the user's `%TEMP%`, as in the script).

## Clean up: keep only the builds I tick

Builds 26100.N, 26200.N and 26300.N share files, so the list shows N once. At least one must be ticked.

A component folder is kept if any of these is true:

1. It is listed in `builds\` for a ticked build. For an image the program loaded, this list is exact.
2. For a ticked build that came from a patch, or that the script loaded, or whose list is damaged or names components that are missing: it is also one of the two newest versions of that component, not newer than the build.
3. It is the oldest version of that component, the oldest one with an `r` folder (its files can be turned back into the original), or one of the two newest not above 1742 (the KB5043080 level). Patches build on these.
4. The third number of its version is not the family (.NET and others). They cannot be matched to a build. About 7 GB today.
5. Its manifest cannot be read, so its full name is not known.

"Same component" means same full name from the manifest, same architecture, same language, and the same first two numbers of the version. Folder names alone are not enough: Windows shortens long names, so different components can look the same. The version counts because common controls 5.82 and 6.0 share a name and are used side by side.

Why two versions in rule 2: tested against the real 9974 and 10248 WIMs. Keeping one version missed 1 of 14,423 components in 10248. Keeping two missed none in either.

| Ticked today | Size |
|---|---|
| newest image build (10248) | 31 GB |
| newest 2 | 36 GB |
| newest 3 | 43 GB |
| newest 4 | 48 GB |

The manifests of removed components go too. Catalogs all stay (0.5 GB). Rows of unticked builds leave `builds.csv`, so they can be loaded again later.

A patch only lists what changed, so its list alone is not enough; rules 2 and 3 cover the rest.

Order: download the chosen patches, show what goes and the size, ask, move to `_removed`, update `builds.csv`, delete. If interrupted, the next opening of the folder finishes it, or puts everything back if something was loaded in between. The chosen patches are added after the clean-up.

## Clean up: start over from an ISO or WIM

1. Build a complete source in `_new` from the image, then add the chosen patches to it. PCs can keep using the old one meanwhile.
2. If the image fails, stop; the old source is untouched. If only a patch fails, report it and carry on; a failed patch adds nothing.
3. Rename the old source to `WinSxS_old` and move the new one in, with its `builds.csv` and `builds\`. If a PC is reading the old one and the rename fails, say so and offer to retry.
4. Ask before deleting the old one. After a No, the button "Delete the old source..." asks again. Until it is deleted, starting over is not possible.
5. If interrupted during the swap, the next opening of the folder finishes it or puts the old one back. There is always one complete source.

The window reminds the user that PCs older than the chosen image may no longer be repairable from the new source. Picking an image of the oldest build still in use, then adding later patches, covers them.

## WinSxS.wim: the source as one file

Added on 2026-12-22, after the owner had repaired a PC with DISM from such a WIM. It held only `Windows\WinSxS`, nothing else of Windows.

- Image 1, named "WinSxSForge repair source", LZX, without ACLs. `WinSxS` is at `Windows\WinSxS`, where DISM looks for it.
- **When:** at the end of each Start if the box is ticked and the WIM is not up to date, or with the button. Under the lock of the folder, and not while a clean-up or a start over is unfinished.
- **Up to date** is exact, not a comparison of dates: the description of the image ends with a SHA-256 of `builds.csv` and of the name and size of every file in `WinSxS`. Also, it must be the same folder, and no file may have been written since the WIM was begun. The files are in it because a clean-up can keep all rows, and a load that was stopped changes files without a row. Listing them takes 5 seconds for 148,000 files, and is only done if there is a WIM.
- **Safe:** written as `WinSxS.wim.tmp`, then all data is verified, and folders, paths and sizes are compared with the folder as it is then. Only then it is renamed over the old one. If that is in use: Retry, or keep the old one. Cancel, an error, or the next opening after a crash deletes the `.tmp`.
- A `WinSxS.wim` with another image name, or one that cannot be read, is never replaced.
- If it cannot be made, the Start before it still counts as done, and the message says both.
- **Speed:** the virus scanner checks each file when it is first opened, and libwim opens them one by one (34 files a second). So eight threads open every file first (400 a second).
- **Measured:** 24.35 GB (1024³) in 148,623 files became a WIM of 9.9 GB in 21 minutes, on a laptop that was building and testing meanwhile. Every file was the same by SHA-1.
- **Two ways**, asked for by the owner: "Full rebuild (recommended)" and "Update what changed (faster)". Where the window offers several ways to the same thing, it says which one is recommended.
- **Update** does not change the old WIM. It writes a new one beside it, takes the compressed data of what has not changed from the old one, and leaves out what is gone. So the file does not grow with time, PCs can go on reading the old one, and the same checks follow as after a full rebuild. If there is no old WIM, or updating fails, it becomes a full rebuild.
- **What an update takes from the old WIM:** only files with the same name, size and date that were not written since that WIM was begun, and only if it was made from this same folder. Name, size and date are not enough: a power cut damages files at their full size, and an image brings them back with their own old dates. So NTFS is asked when a file was last changed. Copying and unpacking always renew that time. The description of the image holds the ID of the folder and the time (`Taken:`). Only on NTFS; elsewhere it becomes a full rebuild.
- **Measured:** an update after one monthly patch (18,124 files, 4.77 GB) of the same source took 4 to 5 minutes, and gave a WIM of the same size. Every file was the same by SHA-1.

## Approaches considered

- **A. C++ window that runs the script for loading.** Least new code, and the proven part stays untouched. Needs PowerShell; progress only in steps.
- **B. Everything in C++. Chosen by the owner.** Exact progress, clean cancel, no PowerShell. More work, and the rebuilding of files is written anew, so it must be proven equal to the script.

## How we know it works

1. **Same checks as the script.** The loading code is also built as a small test program that takes the script's arguments. The checks in `Test-UpdateRepairSource.ps1` run against it, minus those about the script itself (PowerShell ISE, default paths).
2. **Same result as the script.** Both load the same WIM and the same patches, including KB5043080, into two empty folders. Every path and SHA-256 must match. This must pass before the program is used on a real source.
3. **Clean-up.** On a copy: after keeping 10248, every component version in the 10248 WIM that is newest there is still present, and loading the December patch again leaves out no more files than before.
4. **Interruptions.** Stop the program during a download, a load, a swap and a removal. The next start recovers.
5. **Catalog pages.** Saved copies of real pages are used to test reading them.
6. **The real thing.** The owner runs DISM on a test PC against a source made by the program. Done on 2026-12-22 with a WIM made by hand of a source that was started over from the ISO of build 10248: one damaged file, which DISM could not repair without a source (0x800f0915) and did repair with the WIM. The copy in `System32` needed `sfc /scannow` afterwards.

Tests never touch `C:\Users\owner\RepairSource\26200\WinSxS`.

## Constraints and choices

- C++ with standard Windows controls, x64, Visual Studio 2026 (installed). One EXE plus `Tools`.
- Code goes in `Source\`. The existing script stays as it is.
- Building against libwim needs its header for version 1.14.1, which is not in `Tools`. It comes from wimlib.net; ask the owner before downloading.
- If the program is ever given to others: wimlib is GPLv3 or later, its library libwim for Windows also LGPLv3 or later, and `UpdateCompression.dll` is Microsoft's file and may not be redistributable.

## Left to the builder

How the code is split into files, XML and HTML reading, threading, exact wording, icons, where settings are stored, and control layout within the sketch above.
