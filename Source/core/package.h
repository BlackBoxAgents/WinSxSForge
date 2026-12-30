#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "delta.h"
#include "util.h"

namespace forge {

struct Mum { std::wstring name, version, arch, kb, type, date; };                 // from update.mum. type: "Security Update", date: "2026-12-09"
Mum readMum(std::string_view xml);

struct Package {                                          // one update.mum and what comes with it
    std::wstring name, build, kb;
    Mum mum;
    bool needed = false;                                  // false: for the recovery or setup files, not the running Windows
    bool namesFamily = false;                             // it says it is for the family of the repair source
    std::wstring dir;                                     // where it is unpacked
    std::wstring wim, psf;                                // monthly MSUs: manifests and catalogs are still in wim, the pieces in psf
    std::vector<std::wstring> files;                      // other updates: all files, relative to dir
    std::vector<std::wstring> manifests, catalogs;        // file names, the manifests without .manifest; no catalogs of other languages
};

struct Piece { std::wstring component, path; Job job; };  // job: how it is stored; target, bases and final hash are still open

// Unpacks an MSU or CAB into dir and returns the packages in it, at least one, else throws Error. Script Expand-Package and New-Package.
std::vector<Package> openPackages(const std::wstring& file, const std::wstring& dir, uint32_t family, Progress&);
// Only what update.mum says, and unpacks as little as it can for that: files and lists are empty. family: 0 for any
std::vector<Package> peekPackages(const std::wstring& file, const std::wstring& dir, uint32_t family, Progress&);
std::vector<Package>::iterator mainOf(std::vector<Package>&);                  // the one that an update is named after: not the servicing stack, if there is another
// Every file of a package. Script Get-Pieces.
std::vector<Piece> piecesOf(const Package&, const Progress&);

Job wholeFile(const std::wstring& path);                  // a job that copies this file
const std::wstring& checkedPath(const std::wstring&);     // a relative path from an update; throws Error if it could leave its folder
[[noreturn]] void otherFamily(const std::wstring& found, uint32_t family);

}
