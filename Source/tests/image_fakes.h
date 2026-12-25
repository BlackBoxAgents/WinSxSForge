// Images as Windows setup media have them: several in one file, split ones, and ISOs
#pragma once
#include "fakes.h"
#include "wimbuild.h"
#include <objbase.h>
#include <imapi2fs.h>
#include <shlwapi.h>

struct FakeImage { const wchar_t *edition, *name, *arch, *build, *ubr, *installation = L""; };

// All with the same files
inline std::wstring makeImages(const std::wstring& dir, const std::vector<FakeImage>& images, const Files& files = {{L"a\\a.dll", "a"}}) {
    for (auto& [rel, content] : files) putFile(dir + L"\\src\\Windows\\WinSxS\\" + rel, content);
    forge::loadWimlib();
    WIMStruct* wim = nullptr;
    ok(wimlib_create_new_wim(WIMLIB_COMPRESSION_TYPE_XPRESS, &wim));
    int i = 0;
    for (auto& m : images) {
        ok(wimlib_add_image(wim, (dir + L"\\src").c_str(), m.name, nullptr, WIMLIB_ADD_FLAG_NO_ACLS));
        i++;
        const std::pair<const wchar_t*, const wchar_t*> properties[] = {{L"WINDOWS/ARCH", m.arch}, {L"WINDOWS/EDITIONID", m.edition}, {L"WINDOWS/INSTALLATIONTYPE", m.installation},
            {L"WINDOWS/LANGUAGES/DEFAULT", L"en-US"}, {L"WINDOWS/VERSION/BUILD", m.build}, {L"WINDOWS/VERSION/SPBUILD", m.ubr}};
        for (auto& [name, value] : properties) if (*value) ok(wimlib_set_image_property(wim, i, name, value));
    }
    ok(wimlib_write(wim, (dir + L"\\install.wim").c_str(), WIMLIB_ALL_IMAGES, 0, 1));
    wimlib_free(wim);
    return dir + L"\\install.wim";
}

// Parts of about 70 KB, but at least two
inline void splitWim(const std::wstring& wim, const std::wstring& first) {
    forge::loadWimlib();
    WIMStruct* w = nullptr;
    ok(wimlib_open_wim(wim.c_str(), 0, &w));
    ok(wimlib_split(w, first.c_str(), std::filesystem::file_size(wim) > 70000 ? 70000 : 1, 0));
    wimlib_free(w);
}

// An ISO of all that is in dir, made by Windows itself
inline std::wstring makeIso(const std::wstring& dir, const std::wstring& iso) {
    auto must = [](HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("IMAPI failed: " + std::to_string((unsigned long)hr)); };
    HRESULT started = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        struct Release { void operator()(IUnknown* p) const { if (p) p->Release(); } };
        IFileSystemImage* image; must(CoCreateInstance(__uuidof(MsftFileSystemImage), nullptr, CLSCTX_ALL, __uuidof(IFileSystemImage), (void**)&image));
        std::unique_ptr<IUnknown, Release> a(image);
        must(image->put_FileSystemsToCreate((FsiFileSystems)(FsiFileSystemISO9660 | FsiFileSystemJoliet)));
        must(image->put_FreeMediaBlocks(1000000));
        IFsiDirectoryItem* top; must(image->get_Root(&top));
        std::unique_ptr<IUnknown, Release> b(top);
        BSTR from = SysAllocString(dir.c_str());
        HRESULT added = top->AddTree(from, VARIANT_FALSE);
        SysFreeString(from);
        must(added);
        IFileSystemImageResult* result; must(image->CreateResultImage(&result));
        std::unique_ptr<IUnknown, Release> c(result);
        IStream* data; must(result->get_ImageStream(&data));
        std::unique_ptr<IUnknown, Release> d(data);
        IStream* out; must(SHCreateStreamOnFileEx(iso.c_str(), STGM_CREATE | STGM_WRITE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &out));
        std::unique_ptr<IUnknown, Release> e(out);
        STATSTG s; must(data->Stat(&s, STATFLAG_NONAME));
        must(data->CopyTo(out, s.cbSize, nullptr, nullptr));
    }
    if (SUCCEEDED(started)) CoUninitialize();
    return iso;
}
