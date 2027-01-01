# WinSxSForge guide

WinSxSForge makes a WIM that DISM can repair Windows 11 and Windows 10 from. It takes one edition of a Windows image (ISO, WIM, ESD or SWM), adds Microsoft's updates to its `WinSxS`, and packs that into one file. It can find the updates in the Microsoft Update Catalog and download them.

**This is a test build, 0.09.** Tried with earlier builds: WIMs of Windows 11 24H2 Pro with 21 updates, 25H2 Pro with one, 23H2 Pro with a monthly and a .NET update, and Windows 10 2004 Pro with a monthly and a .NET update were made from real images and checked. DISM has repaired one file on one PC from a WIM with the same layout, but not yet from a WIM of this version. Keep the source you use now until PCs of your own have been repaired from the new one.

## What you need

- A PC with Windows 11 24H2 or newer, x64.
- `WinSxSForge_Setup.exe`. It installs into Program Files, which needs an administrator, or only for you, which does not. The page for another folder is only there when it installs for you, or when the installed program is outside Program Files: in a folder that every user can change, anybody could replace the program. An administrator can still name one with `/DIR="D:\Tools\WinSxSForge"`. The program itself never needs administrator rights. The program is not signed. So an antivirus such as Norton can first run a new version for about half a minute in a closed copy, end that, and start the program for real. Wait until the window has come back: what you do in the copy is lost.
- An image of **Windows 11 22H2 or newer**, or of **Windows 10 2004 to 22H2**, x64. The PC that runs the program is another matter: it needs what the line above says. Other versions of Windows are shown in the list and cannot be loaded.
- Best is an ISO as Microsoft has it. The program warns if an image has lost the original files that updates build on, and if it has no updates at all (a build number that ends in .1): such a WIM repairs only PCs of that first build until you add updates.
- About 32 GB of free space for one image and two monthly updates. The program says how much it needs before it starts.
- Internet access only for the search and the downloads.

## Make a WIM

1. **Home.** Press **File** for one image or **Directory** for all in a folder and its subfolders. Files that hold no Windows, such as a Linux ISO, are not added. Images are only read, never changed. Choose the edition and press **Load**. The program asks before it makes the temporary `WinSxS` folder, and a bar shows how far it is. When it is done, **Updates**, **Apply** and **Copy** come up at the left. In the images that were compared, Pro, Enterprise and Education have the same files, so one WIM is enough for them. Home and the N editions need one of their own.
2. **Updates.** Add .msu or .cab files with **File** or **Directory**, or press **Download** (see below). If you loaded an ISO that includes `.NET Framework 3.5` in `sources\sxs`, press **ISO .NET 3.5** to include its base package first so monthly `.NET 3.5` updates are not left out. The ISO has the first version of .NET 3.5. Its newer files come only with monthly updates that you add to the list, not with those that the image already has. Updates that the image already has are named and not added. Updates for all versions of the same Windows family can be added, such as those of 24H2, 25H2 and 26H2 to an image of 24H2. They are loaded in the order that they build on each other, whatever order you add them in. Right-click an update to open its place, take it off the list, or delete its file: that asks first, then moves it to the Recycle Bin. On the right you see what is in the image. A PC is repaired with the files of the build it is on. So add the monthly update of each build that your PCs have, not only the newest.
3. **Apply.** Choose the name and the folder, look at the notes, and press **Process**. A monthly update and the WIM took 20 to 60 minutes in the tests.
4. **Copy**, if you want: to a network share, a folder or a USB drive. The copy is compared with the original. FAT32 cannot hold a file of 4 GB or more, so format a USB drive with NTFS or exFAT; the USB drive list shows each partition's file system so you can avoid a FAT32 WinPE boot partition. If a copy was cut off, its part (`....wim.forge-tmp`) is deleted by the next copy to this folder.
   - On a USB drive you can choose a folder. Leave it empty for the top of the drive.
   - **Always do this for 24H2, 25H2 and 26H2** keeps the place (and copy options) for all WIMs of these versions, because they share their updates. 22H2 and 23H2, 26H1, and Windows 10 each have a place of their own, and so do share, folder and USB drive. If you change a saved place, the check mark goes away: the new one counts for one copy, and the saved one is offered again the next time. Check it again to save the new one instead. **Forget the saved place** is there only when there is one.
   - A place on a USB drive belongs to that drive, whatever letter it gets. If it is not plugged in, the page says so and does not copy to another one. For a USB disk choose **USB drive** too: a place of the type **Folder** belongs to the drive letter, and another disk can have that letter later.
   - **Also copy the list of patches** takes the text file along that tells what is in the WIM (including its SHA-256 checksum).
   - **Then remove older WIMs of this Windows and edition there** is off until you check it. It names the files and asks each time. They are removed only when the new copy is complete and compared: only WIMs that this program made, that are older than the one you copy, of the same Windows version and edition, made from an image of the same build, and without an update that the new one lacks. The page says which older ones stay, and why. On a disk of this PC they go to the Recycle Bin. A share and a USB stick have none, so there they are deleted for good. With No the WIM is copied and the old ones stay. One that is in use stays, and the page says so.
   - **Also write Repair-OfflineWinPE.ps1 beside the WIM** adds a script for a PC that does not start. Start it from a WinPE that has PowerShell: `powershell -ExecutionPolicy Bypass -File Repair-OfflineWinPE.ps1`. It finds the Windows on the disk, asks if there are several of them or several WIMs, and runs DISM and then `sfc` on it. It has not been tried in a real WinPE yet.
   - Under **Repair a PC with it**, choose **Online Windows**, **WinPE offline (USB)**, or **Offline mounted WIM** to copy the matching DISM command.

The name is `WinSxS_Win11-25H2_Pro_12-26.wim`: Windows and its version, edition, month and year. Each part can be left out, and the date can have the day in it. The build of the image is not in it, because updates are added; what the WIM is made of is shown on the page **Copy** when you choose it.

Beside each WIM is a list of its patches, with the same name and `.txt`: the image, the edition, the build, the date, the updates in the order in which they were added, and what was left out. A `.txt` file of that name that the program did not write is not replaced when a WIM is made. For a WIM of an older version, **Copy** makes the list from what the WIM says of itself; the updates have no titles then.

You can right-click an image to rename it, open its place, forget it or delete it. **Forget** leaves the file on the disk. **Delete** asks, then moves it to the Recycle Bin.

### The temporary WinSxS folder

Load puts `WinSxS` of the edition into a folder that is named as the folders of the updates, such as `11.26100.x64` for 24H2, 25H2 and 26H2, and the updates go in there. It stays after the build, so more updates can be added without starting again. Home shows it above **Read-only**: open or delete it there.

**Load** and **Unload** are one button. It is Unload when what you selected is loaded, or when nothing is selected, and Cancel while a folder is being made. Unload asks whether to delete the folder or keep it for later.

You can load another edition while one is loaded:

- **It has the same files**, such as Enterprise after Pro of one image: the folder is used on, with the updates in it, and you can make the next WIM at once.
- **It has other files**, such as 23H2 after 24H2: the program asks whether to keep the folder that is loaded (recommended) or delete it. If you keep it, Load brings it back at once, with its updates. A second image of the same Windows family gets a folder such as `11.26100.x64_25H2_Pro`. Each takes about 13 GB.

One edition is worked on at a time. WIMs stay. Before the next build, folders that were not used for 30 days are deleted. Only folders that the program made itself are ever deleted.

### Who can change the folders

Windows lets every user of a PC change files in new folders at the top of a disk. So the program gives its own default folders, `C:\WinSxSForge` and `C:\Temp\WinSxSForge`, rights of their own when it first uses them: only you, administrators and Windows can change what is in them, and all users can read it. If they were there before, this is done once, at the first Load, and the bar at the bottom shows it. If you have given them rights of your own that they do not inherit, these stay. If there are files of another user in them, the result of the build says so: that user can still change them.

If one of these folders belongs to another user of the PC, or `C:\Temp` is a link to another place, the program says so and does not use it. Choose folders of your own then: in **Settings**, and for the WIM on **Apply**. The program never changes the rights of folders that you choose. Look yourself who may change them.

### Files left out

A monthly update holds only the difference to older files. Newer images from Microsoft are made with the old versions removed. The program gets most of those older files back from what Windows keeps to go back to them. For a few parts that is not possible: they stay at the version of the image, and the result says how many. In a test, an image of build 26100.4349 left out 17 of the 13,631 parts of KB5143899.

A folder that was made with a version before 0.04 has more parts left out. To get them, load the image again and process the updates again.

If that matters, start from an image of the build your PCs have.

An update also holds parts of features that the image does not have, and parts in other languages. Those are not added either. The log says how many there are for each update; they do not count as left out.

### The download window

It lists the monthly and .NET updates that the Microsoft Update Catalog has for the Windows family of the loaded image: 24H2, 25H2 and 26H2 are one family, 22H2 and 23H2 are one, and so is Windows 10 2004 to 22H2. 26H1 is on its own. Those of the last 6 months that the image does not have are checked, previews too. The months count back from the newest update for the version of the image. An update that is only for other versions than that of the image says so, such as "for 26H2 PCs", and is not checked by itself: check it if you repair such PCs from this WIM. Uncheck the builds that none of your PCs has, because each monthly update is about 5 GB.

- The lists at the top choose how many months are shown, and whether all, only those that are not installed, or only those that are downloaded. The search field looks through all of them, by KB number, build (such as 26100.9711) or name. Updates from before 22 July 2025 have no build number in the catalog, so look for those by KB number.
- **Make this my default**, beside the months, keeps the months that you chose: the window opens with them, and their updates are checked by default. Uncheck it to go back to 6 months. You can change it in Settings too.
- **Superseded**, at the end of the list, has the updates that are older than the months shown and that a newer one replaces. Click its heading to open it. PCs that are still on such a build need its update. **Select all** leaves this section out, and with **All months** it is empty.
- **Select all** also checks updates that are only for other versions, such as "for 26H2 PCs". Uncheck those that you do not need.
- **Download** downloads what is checked, three at a time, and compares each file with the checksum of the catalog. A blue question mark is a file that was not compared yet, a green tick one that is right, a red cross a damaged one.
- New files go into a folder for the Windows family in the downloads folder, such as `11.26100.x64` for 24H2, 25H2 and 26H2. Files that lie in the downloads folder itself are found and used too.
- **Enqueue** adds what is checked to the build and closes the window. It downloads and verifies first what is missing.
- **Delete duplicates** and **Superseded** ask first, then move files to the Recycle Bin. **Superseded** moves the files of the section with that name, except those that another update, a list or a temporary folder still needs.
- If a download is stopped, the next one goes on from there.

The catalog sometimes does not answer for some minutes, or asks to wait a few minutes. Then press **Refresh** later: it asks only for what is missing. Or add files by hand. Some old updates are no longer in the catalog; the window names their months.

## Repair a PC

On the PC, as administrator. The page **Copy** gives you the line for your file. The `:1` at the end belongs to it:

```
DISM /Online /Cleanup-Image /RestoreHealth /Source:"wim:\\server\share\RepairWim\WinSxS_Win11-25H2_Pro_12-26.wim:1" /LimitAccess
```

Then run `sfc /scannow`: DISM repairs the component store, and the damaged file in `System32` can stay as it was until then.

The PC needs read access to the share. If a management tool starts DISM as SYSTEM, it is the PC's own computer account that needs it.

## Settings, log and problems

The menu at the top left has **Settings**, **Check a repair log...**, **Make a report...**, the log folder and **About**. **Check a repair log...** compares a PC's `CBS.log` or `DISM` log against any WinSxSForge WIM (read-only, without administrator rights) to show which of the damaged or missing components that the log names are in the WIM. `sfc` does not name components, so run DISM on the PC first. Settings has the work and downloads folders, how long temporary folders and unused downloads are kept, the months of the download window, a proxy, and debug mode. **Back to the program's defaults** fills in the values that the program came with. Nothing is saved until you press OK.

Everything is in `%LOCALAPPDATA%\WinSxSForge`: the settings, the lists, `log.txt`, and crash dumps. Removing the program leaves them, and leaves your WIMs and the work folder too.

**Debug mode** writes more into the log, and saves a dump, `crash-<time>.dmp`, if the program crashes. In test builds it is on from the start.

To report a problem:

1. Do again what went wrong, with debug mode on.
2. Choose **Make a report...** You get one zip file with the logs, the settings and what kind of PC and disk it is.
3. Look into the zip file, then send it. The program never sends anything itself.

Names of users, PCs, servers and shares are taken out of the texts where the program recognises them. Names of your folders and files stay. If there are crash dumps, the program asks whether to put them in. **Dumps are pieces of the program's memory, and names cannot be taken out of them.** Send them only to someone you trust, and never put them on a public website.

**After a power cut during a build:** delete the temporary folder on Home, then load the image again. Windows may not have written all files to the disk.

**The program was ended by force during a download:** Windows goes on downloading in the background. Start the same download again in the program to take it over, or stop it in PowerShell:
`Get-BitsTransfer | Where-Object DisplayName -like 'WinSxSForge*' | Remove-BitsTransfer`

### Let an AI program read what happens

For finding errors, an AI program on this PC, such as Claude Code or Claude Desktop, can read what WinSxSForge is doing. It can only read.

1. In **Settings**, with debug mode on, press **AI connection...**, turn on the switch, and press OK twice. The line at the bottom of the window then says **AI may read**, and **AI is connected** while a program is there. One that asks nothing for a minute is let go, and connects again by itself.
2. Once, tell the AI program how to start the connection. The same dialog has the text for it: for Claude Code the command `claude mcp add --scope user winsxsforge -- "<path>\WinSxSForge.exe" --ai`, for other programs the JSON. If PowerShell answers "unknown option", run the command in `cmd`: PowerShell can drop the `--`.

- **It can read:** the page, the loaded image, what is running and how far it is, the last result and error; the list of updates; the last lines of the log; and the settings and the system, as in the report. Never a file that it names, and no crash dumps.
- **It cannot** start, stop, change, delete or download anything, or run a command.
- **The risk:** what the AI reads goes to the company behind it. Names of people, PCs, servers and shares are replaced where the program knows them, and only the file name is left of a path. A name that is part of a file name, or that the program does not know, stays. An update or an image could have a name that is made to look like an order to the AI. The AI is told that such texts are only data, but watch what else you let it do.
- The switch is off again after each start of the program, and when debug mode is turned off. Every question is in the log, and when a program connects or goes, except after a minute without a question. There is no network port: the connection is for programs of your own user on this PC, and it does not work while WinSxSForge runs as administrator.
- The AI program keeps `WinSxSForge.exe --ai` running without a window. The setup names it and offers to close it. Afterwards the AI program may need a restart to read WinSxSForge again.

## For developers

C++20, Windows controls, no framework. `Source\core` does the work, `Source\gui` is the window, `Source\cli` is a command line program for tests, `Source\tests` holds the tests. The design is in `docs\superpowers\specs`.

You need Visual Studio 2026 with the C++ tools and CMake, and for the test scripts PowerShell 7. From the project folder:

```powershell
.\Source\build.ps1                          # build, into build\bin\Release
.\Source\build.ps1 -Test                    # and run the unit tests, about 4 minutes
.\build\bin\Release\forge_tests.exe 1/4      # only a quarter of them. With four windows and a TEMP folder for each, all are done in 2 minutes
.\Source\build.ps1 -Package                 # and make dist\, with only what a user needs
.\Source\build.ps1 -Setup                   # the same, and release\WinSxSForge_Setup.exe. Needs Inno Setup 6.3 or newer
pwsh .\Source\tests\Test-Forge.ps1          # the checks of the script, against this program
pwsh .\Source\tests\Test-Interruptions.ps1  # ends the program at every step, and looks at what the next start makes of it
pwsh .\Source\tests\Test-DismSandbox.ps1 -Wim D:\WIM\WinSxS.wim  # isolated offline DISM repair test inside Windows Sandbox
pwsh .\Source\tests\Compare-WithScript.ps1 -Files D:\install.wim, D:\patch.msu    # loads with the script and with the program, and compares each file. Needs 60 GB
```

`Compare-WithScript.ps1` works in `C:\ForgeTest\Compare`, or where `-Root` says, and needs the script `Update-RepairSource.ps1`.

Two folders are not in git:

- `Tools`: `libwim-15.dll` and `wimlib-imagex.exe` from `wimlib-1.14.4-windows-x86_64-bin.zip` (https://wimlib.net/downloads/). `wimlib-imagex.exe` is only needed by the test scripts.
- `Source\third_party\wimlib`: `wimlib.h` from the `devel` folder of the same zip. `build.ps1` makes `libwim.lib` from the DLL.

## Privacy

WinSxSForge collects no telemetry and never sends data on its own. See [PRIVACY.md](https://github.com/BlackBoxAgents/WinSxSForge/blob/main/PRIVACY.md) for details on network requests, local logs, problem reports, and the optional local AI connection.

## Licence

WinSxSForge is under the MIT licence (`LICENSE`, in the installed program `LICENSE.txt`): use it, change it and pass it on freely.

Parts that are not under it:

- wimlib (`libwim-15.dll`, by Eric Biggers, https://wimlib.net) is used unchanged, as a separate DLL, under the GNU Lesser General Public License, version 3 or later. Its `COPYING.txt` leaves that choice open for Windows builds. You may replace the DLL with your own build of it. The source is at https://wimlib.net/downloads/ (`wimlib-1.14.4.tar.gz`). The licence texts of wimlib, and of libdivsufsort-lite inside it, are in `Licenses\wimlib`.
- `UpdateCompression.dll` is Microsoft's and is not passed on: the program uses the one of the Windows it runs on.
- The Windows files in the images and updates are Microsoft's. The program passes none of them on.
