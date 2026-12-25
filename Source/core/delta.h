#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "util.h"

namespace forge {

// What to do with one file of an update, after unpacking it (script lines 204-211)
enum class Kind { Whole = 0, NoBase = 2, NeedsBase = 3, Unchanged = 4 };
// A file that an update may build on. reverse: a delta that turns it back into the original release, "" if there is none
struct Base { std::wstring file, reverse; };
// One file to take out of an update. unpack: it is stored packed, fileHash is for the unpacked form.
// Unchanged: not in the update because it did not change; copy it from the base that has finalHash.
struct Job {
    std::wstring source; uint64_t offset = 0; uint32_t length = 0; std::string packedHash, fileHash; bool unpack = false;
    Kind kind = Kind::Whole; std::vector<Base> bases; std::wstring target; std::string finalHash;
    std::string error;                                    // set when the job failed; the target is not there then
    bool baseMissing = false;                             // no base fits: not an error, the caller looks in another version
    uint64_t size = 0;                                    // of the file written
};

// Applies a delta (without the 4 bytes that precede it in an update). Empty if it does not fit this base or is damaged.
std::optional<std::vector<uint8_t>> applyDelta(std::span<const uint8_t> base, std::span<const uint8_t> delta);
// The content of a file of the store. "DCS" files are unpacked, empty if that fails; all others are returned as they are.
std::optional<std::vector<uint8_t>> unpackStored(std::vector<uint8_t> stored);
// Script RepairDelta.Run: one thread per core. A failed job gets its error text; Cancelled is thrown once the threads have stopped.
void runJobs(std::vector<Job>&, Progress&);
// Calls work(0) to work(count - 1), one thread per core. The first exception stops it and is thrown again.
void forEachParallel(size_t count, const wchar_t* step, Progress&, const std::function<void(size_t)>& work);

std::wstring wcpDll(const std::wstring& winsxs, const std::vector<std::wstring>& components);      // the newest one in the repair source, else the one of this PC
// Stored manifests are deltas against one fixed manifest kept inside wcp.dll. Reads the file as data: no code of it runs.
std::vector<uint8_t> manifestBase(const std::wstring& wcpDll);
struct Manifest { std::wstring name; std::unordered_map<std::wstring, std::string, NoCaseHash, NoCaseEqual> files; std::wstring language; };   // name -> SHA-256 hex or ""
// Empty if the manifest cannot be read, or has a file digest that is not valid Base64
std::optional<Manifest> readManifest(const std::wstring& path, std::span<const uint8_t> base);

// Small scans for the XML in updates, not std::regex: that is slow on big files and can run out of stack
bool isSpace(char);
size_t findTag(std::string_view xml, std::string_view tag, size_t from);       // start of the attributes of the next "<tag " at or after from, or npos
std::string attribute(std::string_view tag, std::string_view name);            // the text between the quotes of name="...", "" if it is not there

}
