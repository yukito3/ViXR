#pragma once

#include <windows.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

// CameraKeyboard / USBSmartphone 準拠ダークテーマパレット
namespace Theme {
constexpr uint32_t kBg       = 0x0D0F15;
constexpr uint32_t kBar      = 0x11131A;
constexpr uint32_t kStageBg  = 0x06070A;
constexpr uint32_t kPanel    = 0x151822;
constexpr uint32_t kCard     = 0x181C28;
constexpr uint32_t kBorder   = 0x2C3140;
constexpr uint32_t kText     = 0xECEEF5;
constexpr uint32_t kText2    = 0x9AA3B8;
constexpr uint32_t kText3    = 0x626B80;
constexpr uint32_t kAccent1  = 0x8B5CF6; // Violet
constexpr uint32_t kAccent2  = 0x22D3EE; // Cyan
constexpr uint32_t kRed      = 0xFF4D6A;
constexpr uint32_t kGreen    = 0x34D399;
constexpr uint32_t kAmber    = 0xFBBF24;
} // namespace Theme

// カスタムウィンドウメッセージ
constexpr UINT WM_APP_SCAN_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_SCAN_DONE     = WM_APP + 2;
constexpr UINT WM_APP_THUMB_READY   = WM_APP + 3;
constexpr UINT WM_APP_IMAGE_READY   = WM_APP + 4;

enum class SortField : int {
    Name = 0,
    Modified = 1,
    FileSize = 2,
    Resolution = 3,
};

struct ImageEntry {
    std::wstring path;
    std::wstring name;
    std::wstring ext;       // 小文字 (例: L".webp")
    uint64_t     fileSize = 0;
    uint64_t     mtime = 0; // FILETIME 64bit
    int          width = 0;
    int          height = 0;
    bool         dimsKnown = false;
    bool         isSvg = false;
    bool         isGif = false;
    bool         excluded = false; // 除外フィルタ該当フラグ
    uint64_t     cacheKey = 0;     // パス+mtime+size の FNV-1a ハッシュ
};

struct ExifRow {
    std::wstring label;
    std::wstring value;
};

struct ExifInfo {
    uint64_t             cacheKey = 0;
    std::wstring         path;
    bool                 hasExif = false;
    std::vector<ExifRow> fileRows;
    std::vector<ExifRow> cameraRows;
    std::wstring         summaryText;
};

struct DecodedBitmap {
    int                  width = 0;
    int                  height = 0;
    std::vector<uint8_t> pixels; // 32bpp PBGRA (Premultiplied)
    int                  delayMs = 0;
};

struct DecodedImage {
    int                        width = 0;
    int                        height = 0;
    bool                       isSvg = false;
    std::vector<uint8_t>       svgBytes; // SVG 生データ
    std::vector<DecodedBitmap> frames;   // 静止画なら 1 枚、アニメ GIF なら複数枚
    bool                       failed = false;
    std::wstring               error;

    size_t memoryBytes() const {
        size_t sum = svgBytes.size();
        for (const auto& f : frames) sum += f.pixels.size();
        return sum;
    }
};

using DecodedImagePtr = std::shared_ptr<DecodedImage>;
using DecodedBitmapPtr = std::shared_ptr<DecodedBitmap>;

inline double NowSec() {
    static const double freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / freq;
}

inline uint64_t HashKey(const std::wstring& path, uint64_t mtime, uint64_t size) {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](const void* data, size_t len) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < len; ++i) {
            h ^= p[i];
            h *= 1099511628211ULL;
        }
    };
    mix(path.data(), path.size() * sizeof(wchar_t));
    mix(&mtime, sizeof(mtime));
    mix(&size, sizeof(size));
    return h ? h : 1ULL;
}

inline std::wstring FormatFileSize(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes < 1024ULL) {
        swprintf_s(buf, L"%llu B", bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        swprintf_s(buf, L"%.1f KB", bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        swprintf_s(buf, L"%.2f MB", bytes / (1024.0 * 1024.0));
    } else {
        swprintf_s(buf, L"%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

inline std::wstring ToLowerW(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

inline std::wstring NormalizeDirPath(std::wstring p) {
    for (auto& c : p) {
        if (c == L'/') c = L'\\';
    }
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    if (p.size() == 2 && p[1] == L':') p.push_back(L'\\');
    return p;
}

inline std::wstring ParentDirPath(const std::wstring& dir) {
    std::wstring p = NormalizeDirPath(dir);
    if (p.size() <= 3) return L"";
    size_t pos = p.find_last_of(L'\\');
    if (pos == std::wstring::npos) return L"";
    if (pos <= 2 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

inline std::wstring FileNamePart(const std::wstring& path) {
    std::wstring p = NormalizeDirPath(path);
    if (p.size() <= 3) return p;
    size_t pos = p.find_last_of(L'\\');
    return (pos == std::wstring::npos) ? p : p.substr(pos + 1);
}

inline bool IsDirectoryPath(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

inline bool IsFilePath(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}
