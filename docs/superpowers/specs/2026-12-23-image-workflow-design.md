# WinSxSForge 0.01: the image workflow

Approved by the owner on 2026-12-23 from the clickable mockup `docs/mockups/workflow-1.html`. Where this text and the mockup differ in looks, the mockup counts.
It replaces the window of 0.9.2. `2026-12-16-winsxsforge-design.md` stays the authority on how a repair source is filled.

## Why

The owner works with NTLite and wants the same way of working: add Windows images, pick an edition, add updates, press Process, get a WIM that DISM can repair from, copy it to a share, folder or USB drive.

## Goals

- **Home.** `File` (ISO, WIM, ESD, SWM) and `Directory` (every such file below a folder). List "Read-only": Windows > display version > folder > file > install image > editions. Files added with a folder stand under that folder. Columns Build, Status, Size (MB), Last change. Filter field. Boot, WinPE, WinRE and setup images are never shown. An ISO without Windows is refused by name, a Linux one is called that.
- **Actions on a file:** Rename, Open file location, Forget (off the list), Delete (asks, then Recycle Bin). On a folder: Explore directory, Forget (lists what goes). Right-click menu and toolbar do the same.
- **Load** an edition: its WinSxS goes at once into a temporary folder. The sidebar then shows Updates, Apply and Copy. Updates can be added meanwhile.
- **Temporary WinSxS:** list on Home above Read-only, with Delete (asks, for good) and Explore. Kept after a build. One that is 30 days old (setting: 30, 60, only by hand) is deleted when the next Process begins.
- **Updates:** File (MSU, CAB), Directory (all below it), Download (a window of its own). Columns Name, Article, Build date, Version, Path, Size (MB). Right: Existing packages with Updates, Languages (open) and Features (closed). An update the image already has, or has a newer one of, is not added, and a message says so.
- **Apply:** Name (default `WinSxS`), and check boxes Display version, OS build, Edition, Date MM-YY, Date MM-DD-YY. Defaults: display version, edition, MM-YY, so `WinSxS_26H2_Pro_12-26.wim`. OS build and display version exclude each other, so do the two dates; all can be off. Remembered. "Save in" folder. The steps are listed, each with its own progress: stage, delete old folders, one per update, check the folder, build the WIM, check the WIM.
- **Copy:** the new WIM to a network share, folder or USB drive, compared afterwards. The DISM command for it.
- **Hamburger menu:** Settings, Make a report, Open the log folder, About. Settings: work folder, days for temporary folders, downloads folder, days for unused downloads (default Never), months to search, proxy, debug mode.
- One edition for each WIM. Always a full build.
- Version 0.01, then +0.01 for each build that the owner gets; after 0.99 comes 1.00.

## Not in 0.01

- Loading Windows older than 11 24H2: such images are listed, with the status "Not supported yet", and Load is off. Planned next: 23H2 and Windows 10 22H2.
- Updating, cleaning up or starting over an existing source. The code stays in `core`, `gui/model` and `gui/jobs`, with its tests.
- x86 and ARM64.

## Safety

- The program deletes a temporary folder only if it lies directly in the work folder and holds the marker file this program wrote. A link is never followed. `C:\Users\owner\RepairSource` has no marker and can never match.
- An image or update file is changed only by Rename and Delete.
- The WIM is written as `<name>.tmp` beside its place, all data verified and its list compared with the folder, then renamed. An existing file of that name is replaced only after a yes. The same for a copy.
- Stop, an error or a crash leave no half WIM under the final name. Process can be pressed again and goes on: updates that are in are skipped.
- An update that fails: the rest is still tried, then the program asks whether to build without it. Parts that cannot be added are listed in the result (approved: build anyway and say what is missing).

## Facts found on real files (2026-12-23)

- File names lie: `Windows11_26H2_Pro.iso` holds 26200.10251, which is 25H2. The version comes from the image.
- `RegLoadAppKey` refuses the SOFTWARE hive of an image (1009). `offreg.dll` from System32 reads it without administrator rights in a second: `Microsoft\Windows\CurrentVersion\Component Based Servicing\Packages\<name>`, `CurrentState` 112 = installed, 64 = staged, 80 = superseded; `\Updates` holds the features as values, 255 = as Windows has it.
- `update.mum` of the `.wim` inside an MSU has name, version, KB (`package identifier`), `releaseType` and `creationTimeStamp`. Getting it takes 1.3 s.
- FAT32 cannot hold a file of 4 GB or more, so such a USB drive has to be refused with a reason.

## Decisions made for the owner, and what they cost if wrong

| Decision | If wrong |
|---|---|
| Default folders `C:\WinSxSForge\Work`, `\Downloads`, `\WIM` on the system drive | Change in Settings; a constant |
| Loading the same edition again uses the staged folder if no update went into it, else starts fresh | A stale folder: delete it on Home |
| KB5043080 is never "already installed", because later updates build on it | Some minutes more for one build |
| Icons are glyphs of Windows' own icon font in the mockup's colours | Looks only |
| Features are listed; "As Windows has it" when the image does not say on or off | Text only |
| The proxy setting is an address without user and password | Users behind such a proxy cannot download |
