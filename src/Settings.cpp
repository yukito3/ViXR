#include "Settings.h"

#include <shlobj.h>
#include <algorithm>
#include <cwchar>

namespace {

constexpr const wchar_t* kSecApp = L"ViXR";
constexpr const wchar_t* kSecFav = L"Favorites";

std::wstring IniPath() {
    std::wstring dir;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) {
        dir = p;
        CoTaskMemFree(p);
    } else {
        dir = L".";
    }
    dir += L"\\ViXR";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

void EnsureUnicodeFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const WORD bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(h, &bom, sizeof(bom), &written, nullptr);
    CloseHandle(h);
}

std::wstring ReadStr(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, const wchar_t* def = L"") {
    wchar_t buf[2048]{};
    GetPrivateProfileStringW(sec, key, def, buf, 2048, ini.c_str());
    return buf;
}

int ReadInt(const std::wstring& ini, const wchar_t* key, int def) {
    return static_cast<int>(GetPrivateProfileIntW(kSecApp, key, def, ini.c_str()));
}

void WriteStr(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(sec, key, v.c_str(), ini.c_str());
}

void WriteInt(const std::wstring& ini, const wchar_t* key, int v) {
    WriteStr(ini, kSecApp, key, std::to_wstring(v));
}

} // namespace

void Settings::Load() {
    const std::wstring ini = IniPath();

    winX = ReadInt(ini, L"WinX", CW_USEDEFAULT);
    winY = ReadInt(ini, L"WinY", CW_USEDEFAULT);
    winW = std::clamp(ReadInt(ini, L"WinW", 1280), 640, 7680);
    winH = std::clamp(ReadInt(ini, L"WinH", 820), 480, 4320);
    winMaximized = ReadInt(ini, L"WinMaximized", 0) != 0;
    showTree = ReadInt(ini, L"ShowTree", 1) != 0;
    treeWidth = std::clamp(ReadInt(ini, L"TreeWidth", 248), 150, 520);

    viewerSeparateWindow = ReadInt(ini, L"ViewerSeparateWindow", 1) != 0;
    viewerWinX = ReadInt(ini, L"ViewerWinX", CW_USEDEFAULT);
    viewerWinY = ReadInt(ini, L"ViewerWinY", CW_USEDEFAULT);
    viewerWinW = std::clamp(ReadInt(ini, L"ViewerWinW", 1120), 480, 7680);
    viewerWinH = std::clamp(ReadInt(ini, L"ViewerWinH", 760), 360, 4320);
    viewerWinMaximized = ReadInt(ini, L"ViewerWinMaximized", 0) != 0;
    viewerTopMost = ReadInt(ini, L"ViewerTopMost", 0) != 0;

    thumbSize = std::clamp(ReadInt(ini, L"ThumbSize", 180), 80, 360);
    sortField = static_cast<SortField>(std::clamp(ReadInt(ini, L"SortField", 0), 0, 3));
    sortDesc = ReadInt(ini, L"SortDesc", 0) != 0;
    includeSubfolders = ReadInt(ini, L"IncludeSubfolders", 0) != 0;

    filterEnabled = ReadInt(ini, L"FilterEnabled", 1) != 0;
    minWidth = std::clamp(ReadInt(ini, L"MinWidth", 200), 0, 10000);
    minHeight = std::clamp(ReadInt(ini, L"MinHeight", 200), 0, 10000);
    minFileKB = std::clamp(ReadInt(ini, L"MinFileKB", 10), 0, 1048576);

    jumpStep = std::clamp(ReadInt(ini, L"JumpStep", 10), 1, 500);
    catalogUpDownJump = ReadInt(ini, L"CatalogUpDownJump", 0) != 0;
    skipEmptyFolders = ReadInt(ini, L"SkipEmptyFolders", 1) != 0;
    wheelNavInViewer = ReadInt(ini, L"WheelNavInViewer", 1) != 0;

    int intervalTenths = std::clamp(ReadInt(ini, L"SlideshowIntervalTenths", 30), 5, 600);
    slideshowIntervalSec = intervalTenths / 10.0f;
    slideshowLoop = ReadInt(ini, L"SlideshowLoop", 1) != 0;
    slideshowShuffle = ReadInt(ini, L"SlideshowShuffle", 0) != 0;
    checkerboardBg = ReadInt(ini, L"CheckerboardBg", 0) != 0;
    confirmDelete = ReadInt(ini, L"ConfirmDelete", 0) != 0;

    tempDiskCache = ReadInt(ini, L"TempDiskCache", 1) != 0;
    memCacheMB = std::clamp(ReadInt(ini, L"MemCacheMB", 256), 32, 2048);

    lastFolder = ReadStr(ini, kSecApp, L"LastFolder", L"");

    favorites.clear();
    int favCount = std::clamp(static_cast<int>(GetPrivateProfileIntW(kSecFav, L"Count", 0, ini.c_str())), 0, 64);
    for (int i = 0; i < favCount; ++i) {
        std::wstring k = L"Dir" + std::to_wstring(i);
        std::wstring d = ReadStr(ini, kSecFav, k.c_str(), L"");
        if (!d.empty()) favorites.push_back(NormalizeDirPath(d));
    }
}

void Settings::Save() const {
    const std::wstring ini = IniPath();
    EnsureUnicodeFile(ini);

    WriteInt(ini, L"WinX", winX);
    WriteInt(ini, L"WinY", winY);
    WriteInt(ini, L"WinW", winW);
    WriteInt(ini, L"WinH", winH);
    WriteInt(ini, L"WinMaximized", winMaximized ? 1 : 0);
    WriteInt(ini, L"ShowTree", showTree ? 1 : 0);
    WriteInt(ini, L"TreeWidth", treeWidth);

    WriteInt(ini, L"ViewerSeparateWindow", viewerSeparateWindow ? 1 : 0);
    WriteInt(ini, L"ViewerWinX", viewerWinX);
    WriteInt(ini, L"ViewerWinY", viewerWinY);
    WriteInt(ini, L"ViewerWinW", viewerWinW);
    WriteInt(ini, L"ViewerWinH", viewerWinH);
    WriteInt(ini, L"ViewerWinMaximized", viewerWinMaximized ? 1 : 0);
    WriteInt(ini, L"ViewerTopMost", viewerTopMost ? 1 : 0);

    WriteInt(ini, L"ThumbSize", thumbSize);
    WriteInt(ini, L"SortField", static_cast<int>(sortField));
    WriteInt(ini, L"SortDesc", sortDesc ? 1 : 0);
    WriteInt(ini, L"IncludeSubfolders", includeSubfolders ? 1 : 0);

    WriteInt(ini, L"FilterEnabled", filterEnabled ? 1 : 0);
    WriteInt(ini, L"MinWidth", minWidth);
    WriteInt(ini, L"MinHeight", minHeight);
    WriteInt(ini, L"MinFileKB", minFileKB);

    WriteInt(ini, L"JumpStep", jumpStep);
    WriteInt(ini, L"CatalogUpDownJump", catalogUpDownJump ? 1 : 0);
    WriteInt(ini, L"SkipEmptyFolders", skipEmptyFolders ? 1 : 0);
    WriteInt(ini, L"WheelNavInViewer", wheelNavInViewer ? 1 : 0);

    WriteInt(ini, L"SlideshowIntervalTenths", static_cast<int>(std::lround(slideshowIntervalSec * 10.0f)));
    WriteInt(ini, L"SlideshowLoop", slideshowLoop ? 1 : 0);
    WriteInt(ini, L"SlideshowShuffle", slideshowShuffle ? 1 : 0);
    WriteInt(ini, L"CheckerboardBg", checkerboardBg ? 1 : 0);
    WriteInt(ini, L"ConfirmDelete", confirmDelete ? 1 : 0);

    WriteInt(ini, L"TempDiskCache", tempDiskCache ? 1 : 0);
    WriteInt(ini, L"MemCacheMB", memCacheMB);

    WriteStr(ini, kSecApp, L"LastFolder", lastFolder);

    WritePrivateProfileStringW(kSecFav, nullptr, nullptr, ini.c_str());
    WriteStr(ini, kSecFav, L"Count", std::to_wstring(favorites.size()));
    for (size_t i = 0; i < favorites.size(); ++i) {
        std::wstring k = L"Dir" + std::to_wstring(i);
        WriteStr(ini, kSecFav, k.c_str(), favorites[i]);
    }
}

bool Settings::IsFavorite(const std::wstring& dir) const {
    const std::wstring norm = ToLowerW(NormalizeDirPath(dir));
    for (const auto& f : favorites) {
        if (ToLowerW(NormalizeDirPath(f)) == norm) return true;
    }
    return false;
}

bool Settings::ToggleFavorite(const std::wstring& dir) {
    const std::wstring clean = NormalizeDirPath(dir);
    const std::wstring norm = ToLowerW(clean);
    for (auto it = favorites.begin(); it != favorites.end(); ++it) {
        if (ToLowerW(NormalizeDirPath(*it)) == norm) {
            favorites.erase(it);
            return false;
        }
    }
    if (favorites.size() >= 32) favorites.pop_back();
    favorites.push_back(clean);
    return true;
}
