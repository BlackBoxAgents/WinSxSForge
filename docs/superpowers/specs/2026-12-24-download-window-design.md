# WinSxSForge 0.02: the download window

Approved by the owner on 2026-12-24 from the clickable mockup `docs/mockups/downloads-1.html`, modeled on NTLite's Update Library. Where this text and the mockup differ in looks, the mockup counts. Adds to `2026-12-23-image-workflow-design.md` and replaces its Download window.

## Decided by the owner

- Only Windows cumulative updates and .NET updates. No Defender, apps or runtimes.
- Months: last 3, 6, 12, all. 6 is chosen when the window opens. The months count back from the newest update that this Windows version has, so that a version without support still shows a full list.
- State: All, Not installed (chosen), Downloaded.
- All months are searched once when the window opens and kept until it closes. A filter never searches. Refresh, or opening the window again, does.
- Search field for a KB number or a part of the name.
- Bar: Default, Select all, Select none, Verify, Explore, Delete duplicates (asks, Recycle Bin), Refresh.
- Downloads run in this window, with a bar, speed and percent in the row. Each file is verified after it. One sign for downloaded, another for verified.
- **Enqueue** adds the checked updates to the build and closes the window. One that is not downloaded or not verified yet is downloaded and verified first.

## Decided in the owner's place (told to them, open to change)

| Decision | Cost if wrong |
| --- | --- |
| Default checks the newest update of each kind that is no preview, if the image does not have it | One click per update |
| Superseded: moves downloads that a newer listed update replaces to the Recycle Bin, after asking with the list | Up to 5 GB to download again, or a restore from the bin |
| Closing the window during a download asks, then stops. The next download goes on from there | A setting later |
| Windows 10 and 23H2 images wait for 0.03 | A later build |
| Three updates at the same time | Speed only |
| Text in the search field looks through all months and states | A KB that is installed would else not be found |
| If one of the checked updates fails at Enqueue, nothing is added and the window stays open, with the reason in the row | One more click: uncheck it, or press Enqueue again |
| The setting "Months to search" goes away | It comes back in Settings |
| A download is a duplicate only if its content is the same (size and SHA-256), directly in the downloads folder | None is deleted by its name |

## Rules

- KB5043080 (build 1742 of family 26100) is needed by newer updates: never "superseded" or "covered". It is known by its KB number, because its title in the catalog has no build number.
- Titles from before 2025-07-22 have no build number. Such an update counts as older than the image if an update that came later has a number that the image has reached. For an image that is itself from that time nobody can tell, so the row stays as "not installed".
- Never binned: a file on the list of updates to add, as that list is when the user answers the question. While files are still being read for that list, nothing can be binned. Of duplicates, the one on that list stays, else the one with the shortest name.
- An update whose catalog titles name display versions, but not the one of the image, is not shown. (0.01 checked the .NET update of 26H2 for a 25H2 image.)
- All pages of a search are read (25 rows each). Each version is searched from the first month that the catalog has updates for it.
- A month that cannot be read is tried five times with pauses, then the search fails as a whole: an update must not be missing without a word. The page asked for must be the page that comes.
- A month that has nothing is tried five times too, the current one included. Then the list is shown, and a note names the empty months of the image's version: "The catalog gave nothing for 25H2 2026-11. Refresh asks again." Not named, only in the log: the current month until Microsoft's day of updates (the second Tuesday) is over, and months from three years after the first month of a version, if nothing came later, because its support has ended. If nothing at all came for the image's version, the window says that the catalog gave nothing, not that there is nothing.
- Only a file of the same type as the one of the catalog is compared with its checksum. A .cab of the user is not shown as the download of an .msu.
- A file that cannot go to the Recycle Bin stays, and that is said. If it is only too large for it, Windows asks, and what it did is said.
- "Verified" is remembered in `verified.txt` of the settings folder with size and time of the file, and counts only while both are the same. Verify itself always reads the file. It deletes nothing: a file with the wrong checksum gets the sign for damaged, and Download replaces it.
- Two updates that need the same file: it is downloaded once.
- Before a download: enough space for the sizes in the catalog, else it is said and nothing begins.

## Progress

No second system beside `Progress`. New is a board with one snapshot per update (stage, bytes done and in all, bytes per second, reason), written by the threads that download and read by the window ten times a second. The list paints only rows that changed. The bar has a blue fill, a thin border, and text that stays readable over both parts; it has a look for failed. Stages: waiting, waiting to try again, downloading, verifying, done, failed, stopped.
