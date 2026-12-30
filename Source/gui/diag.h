// Debug mode: more in log.txt, a dump when the program crashes, and a report that a user can send
#pragma once
#include <string>
#include <vector>
#include "history.h"

namespace forge {

bool debugOn();
bool setDebug(bool);                                      // false if it cannot be remembered
std::wstring systemText();                                // the program and the PC, without names
std::wstring folderText(const std::wstring& folder);      // which kind of disk it is on

void watchForCrashes(void (*tell)());                     // in debug mode, a crash writes crash-<time>.dmp beside log.txt, then calls tell. Not for a damaged heap: Windows ends the program at once
void keepStackForCrash();                                 // for each thread that may run out of stack
std::vector<std::wstring> dumps();                        // those that are there

// Without names of people, PCs, servers and shares. words: more that must go, wherever they stand
std::wstring withoutNames(const std::wstring& text, std::vector<std::wstring> words = {});
std::vector<std::wstring> namesToHide();                  // the words for it: this user, this PC, and the servers and shares of the settings
std::wstring reportText(const std::wstring& folder, const std::vector<Row>& rows, bool forAi = false);         // settings, system and what is loaded. With names. forAi: of a folder on a USB drive only the last part, it has no drive letter by which fileNamesOnly knows a path
// Throws Error. Settings, logs and what is loaded, without names; the dumps as they are, if wanted
void makeReport(const std::wstring& zip, const std::wstring& folder, const std::vector<Row>& rows, bool withDumps);

}
