# Privacy Policy

WinSxSForge runs locally on your PC and does not collect telemetry, analytics, or usage data.

## Network access

WinSxSForge never connects to the internet on its own. It makes outbound HTTPS requests only when you explicitly search for or download updates from the Microsoft Update Catalog (`catalog.update.microsoft.com` and Microsoft's download servers).

## Local data

Settings, update lists, `log.txt`, and crash dumps (when debug mode is enabled) are stored locally in `%LOCALAPPDATA%\WinSxSForge`. None of these files are uploaded automatically.

## Problem reports

When you use **Make a report...**, WinSxSForge creates a local zip file containing logs, settings, and basic system/disk details so you can inspect it before choosing whether to share it. Where recognised, user names, PC names, server names, and share names are replaced in text files; folder and file names remain. Crash dumps (`.dmp`) contain raw process memory and cannot be redacted — they are only included if you explicitly choose to add them, and should never be posted publicly.

## Optional local AI connection

The read-only **AI connection** in Settings is off by default, resets to off on every start, and is only available in debug mode. It listens on a local Windows named pipe restricted to your own user account (no network port). If you enable it and connect an AI client, the text that client reads (redacted status, update list, logs, and settings) is handled according to that AI provider's privacy policy.
