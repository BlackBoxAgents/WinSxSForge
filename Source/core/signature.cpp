#include "signature.h"
#include "util.h"
#include <windows.h>
#include <softpub.h>
#include <wintrust.h>
#include <algorithm>
#include <cstdio>

namespace forge {

bool allowUnsigned = false;

namespace {

bool endsInMicrosoftRoot(PCCERT_CHAIN_CONTEXT chain) {
    // The flag asks for the newer root, 2011, in place of the older ones
    return std::ranges::any_of(std::initializer_list<DWORD>{0, MICROSOFT_ROOT_CERT_CHAIN_POLICY_CHECK_APPLICATION_ROOT_FLAG}, [&](DWORD flags) {
        CERT_CHAIN_POLICY_PARA ask{sizeof ask, flags};
        CERT_CHAIN_POLICY_STATUS answer{sizeof answer};
        return CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_MICROSOFT_ROOT, chain, &ask, &answer) && !answer.dwError;
    });
}

}

HeldFile::HeldFile(const std::wstring& path) : path_(path), file_(CreateFileW(longPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {
    if (file_ == INVALID_HANDLE_VALUE) throw Error(errorText("Cannot open", path, GetLastError()));
}

HeldFile::~HeldFile() { CloseHandle(file_); }

std::wstring HeldFile::realPath() const {
    std::wstring real(32768, L'\0');
    // The second is for volumes without a drive letter
    for (auto [kind, before] : {std::pair(VOLUME_NAME_DOS, L""), std::pair(VOLUME_NAME_NT, L"\\\\?\\GLOBALROOT")})
        if (const DWORD n = GetFinalPathNameByHandleW(file_, real.data(), (DWORD)real.size(), kind); n && n < real.size()) return before + real.substr(0, n);
    throw Error(errorText("Windows does not tell where this file really is, so it is not used:", path_, GetLastError()));
}

void HeldFile::requireMicrosoft() const {
    if (allowUnsigned) return;
    const auto path = realPath();
    WINTRUST_FILE_INFO file{sizeof file, path.c_str(), file_};
    WINTRUST_DATA data{sizeof data};
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_REVOCATION_CHECK_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto none = static_cast<HWND>(INVALID_HANDLE_VALUE);                 // nobody to ask
    const LONG result = WinVerifyTrust(none, &action, &data);
    struct Close { HWND none; GUID& action; WINTRUST_DATA& data; ~Close() { data.dwStateAction = WTD_STATEACTION_CLOSE; WinVerifyTrust(none, &action, &data); } } close{none, action, data};
    if (result) {
        char code[16];
        snprintf(code, sizeof code, "0x%08lX", (unsigned long)result);
        throw Error("Windows finds no valid signature of Microsoft on this file (" + std::string(code) + "), so nothing of it was used. It is damaged, was changed, or does not come from Microsoft. Download it again.");
    }
    auto provider = WTHelperProvDataFromStateData(data.hWVTStateData);
    auto signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
    std::wstring name;
    if (signer && signer->csCertChain && signer->pChainContext) {
        auto cert = signer->pasCertChain[0].pCert;
        wchar_t text[256] = L"";
        CertGetNameStringW(cert, CERT_NAME_ATTR_TYPE, 0, const_cast<char*>(szOID_COMMON_NAME), text, (DWORD)std::size(text));
        name = text;
        // The same roots also stand behind names such as "Microsoft Windows Hardware Compatibility Publisher", who signs what others made
        if ((name == L"Microsoft Corporation" || name == L"Microsoft Windows") && endsInMicrosoftRoot(signer->pChainContext)) return;
    }
    throw Error("This file is signed, but not by Microsoft" + (name.empty() ? "" : ": the signature says \"" + utf8(name) + "\"") + ". Nothing of it was used.");
}

}
