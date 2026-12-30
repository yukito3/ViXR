#include "TempCache.h"

#include <cstdio>
#include <cstring>

namespace {

bool IsProcessAlive(DWORD pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

void RemoveDirectoryRecursive(const std::wstring& dir) {
    if (dir.empty()) return;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveDirectoryRecursive(full);
            } else {
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

struct DiskHeader {
    uint32_t magic;
    uint32_t width;
    uint32_t height;
};

constexpr uint32_t kDiskMagic = 0x52584956; // "VIXR"

} // namespace

TempThumbCache::~TempThumbCache() {
    Shutdown();
}

void TempThumbCache::Init(size_t memLimitBytes, bool enableDiskTemp) {
    std::lock_guard lock(mutex_);
    memLimit_ = std::max<size_t>(16ULL * 1024 * 1024, memLimitBytes);
    diskEnabled_ = enableDiskTemp;

    wchar_t tmp[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(tmp, n) : L".\\";
    while (!base.empty() && base.back() == L'\\') base.pop_back();

    tempDir_ = base + L"\\ViXR_" + std::to_wstring(GetCurrentProcessId());
    SweepStaleSessionDirs();
}

void TempThumbCache::Configure(size_t memLimitBytes, bool enableDiskTemp) {
    std::lock_guard lock(mutex_);
    memLimit_ = std::max<size_t>(16ULL * 1024 * 1024, memLimitBytes);
    const bool wasDisk = diskEnabled_;
    diskEnabled_ = enableDiskTemp;
    if (wasDisk && !diskEnabled_) {
        DeleteTempDirLocked();
    }
    EvictMemLocked();
}

void TempThumbCache::Shutdown() {
    std::lock_guard lock(mutex_);
    memMap_.clear();
    memLru_.clear();
    memBytes_ = 0;
    DeleteTempDirLocked();
}

void TempThumbCache::Clear() {
    std::lock_guard lock(mutex_);
    memMap_.clear();
    memLru_.clear();
    memBytes_ = 0;
    DeleteTempDirLocked();
}

size_t TempThumbCache::MemoryBytes() const {
    std::lock_guard lock(mutex_);
    return memBytes_;
}

size_t TempThumbCache::DiskBytes() const {
    std::lock_guard lock(mutex_);
    return diskBytes_;
}

void TempThumbCache::SweepStaleSessionDirs() {
    wchar_t tmp[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (n == 0 || n >= MAX_PATH) return;
    std::wstring base(tmp, n);
    while (!base.empty() && base.back() == L'\\') base.pop_back();

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((base + L"\\ViXR_*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    const DWORD myPid = GetCurrentProcessId();
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const wchar_t* num = fd.cFileName + 5; // after "ViXR_"
        wchar_t* end = nullptr;
        unsigned long pid = wcstoul(num, &end, 10);
        if (end && *end == L'\0' && pid != myPid && !IsProcessAlive(static_cast<DWORD>(pid))) {
            RemoveDirectoryRecursive(base + L"\\" + fd.cFileName);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool TempThumbCache::EnsureTempDirLocked() {
    if (!diskEnabled_ || tempDir_.empty()) return false;
    if (tempDirCreated_) return true;
    if (CreateDirectoryW(tempDir_.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) {
        tempDirCreated_ = true;
        return true;
    }
    return false;
}

std::wstring TempThumbCache::TempFilePathLocked(uint64_t key) const {
    wchar_t hex[32];
    swprintf_s(hex, L"%016llx.tmp", static_cast<unsigned long long>(key));
    return tempDir_ + L"\\" + hex;
}

void TempThumbCache::DeleteTempDirLocked() {
    diskMap_.clear();
    diskLru_.clear();
    diskBytes_ = 0;
    if (tempDirCreated_ && !tempDir_.empty()) {
        RemoveDirectoryRecursive(tempDir_);
        tempDirCreated_ = false;
    }
}

void TempThumbCache::SpillToDiskLocked(uint64_t key, const DecodedBitmapPtr& bmp) {
    if (!diskEnabled_ || !bmp || bmp->pixels.empty()) return;
    if (!EnsureTempDirLocked()) return;

    const std::wstring path = TempFilePathLocked(key);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    DiskHeader hdr{kDiskMagic, static_cast<uint32_t>(bmp->width), static_cast<uint32_t>(bmp->height)};
    DWORD written = 0;
    BOOL ok = WriteFile(h, &hdr, sizeof(hdr), &written, nullptr) && written == sizeof(hdr);
    if (ok) {
        ok = WriteFile(h, bmp->pixels.data(), static_cast<DWORD>(bmp->pixels.size()), &written, nullptr) &&
             written == bmp->pixels.size();
    }
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(path.c_str());
        return;
    }

    const size_t totalBytes = sizeof(hdr) + bmp->pixels.size();
    auto it = diskMap_.find(key);
    if (it != diskMap_.end()) {
        diskBytes_ -= it->second.bytes;
        diskLru_.erase(it->second.lruIt);
        diskMap_.erase(it);
    }
    diskLru_.push_front(key);
    diskMap_[key] = DiskItem{totalBytes, diskLru_.begin()};
    diskBytes_ += totalBytes;
    EvictDiskLocked();
}

DecodedBitmapPtr TempThumbCache::LoadFromDiskLocked(uint64_t key) {
    auto it = diskMap_.find(key);
    if (it == diskMap_.end()) return nullptr;

    const std::wstring path = TempFilePathLocked(key);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        diskBytes_ -= it->second.bytes;
        diskLru_.erase(it->second.lruIt);
        diskMap_.erase(it);
        return nullptr;
    }

    DiskHeader hdr{};
    DWORD got = 0;
    BOOL ok = ReadFile(h, &hdr, sizeof(hdr), &got, nullptr) && got == sizeof(hdr) &&
              hdr.magic == kDiskMagic && hdr.width > 0 && hdr.height > 0 &&
              hdr.width <= 2048 && hdr.height <= 2048;
    DecodedBitmapPtr bmp;
    if (ok) {
        const size_t pxBytes = static_cast<size_t>(hdr.width) * hdr.height * 4;
        bmp = std::make_shared<DecodedBitmap>();
        bmp->width = static_cast<int>(hdr.width);
        bmp->height = static_cast<int>(hdr.height);
        bmp->pixels.resize(pxBytes);
        ok = ReadFile(h, bmp->pixels.data(), static_cast<DWORD>(pxBytes), &got, nullptr) && got == pxBytes;
        if (!ok) bmp.reset();
    }
    CloseHandle(h);
    if (bmp) {
        diskLru_.splice(diskLru_.begin(), diskLru_, it->second.lruIt);
    }
    return bmp;
}

void TempThumbCache::EvictMemLocked() {
    while (memBytes_ > memLimit_ && !memLru_.empty()) {
        const uint64_t victim = memLru_.back();
        memLru_.pop_back();
        auto it = memMap_.find(victim);
        if (it != memMap_.end()) {
            auto bmp = std::move(it->second.bmp);
            memBytes_ -= it->second.bytes;
            memMap_.erase(it);
            if (diskEnabled_ && diskMap_.find(victim) == diskMap_.end()) {
                SpillToDiskLocked(victim, bmp);
            }
        }
    }
}

void TempThumbCache::EvictDiskLocked() {
    while (diskBytes_ > diskLimit_ && !diskLru_.empty()) {
        const uint64_t victim = diskLru_.back();
        diskLru_.pop_back();
        auto it = diskMap_.find(victim);
        if (it != diskMap_.end()) {
            diskBytes_ -= it->second.bytes;
            diskMap_.erase(it);
            DeleteFileW(TempFilePathLocked(victim).c_str());
        }
    }
}

DecodedBitmapPtr TempThumbCache::Get(uint64_t key) {
    std::lock_guard lock(mutex_);
    auto it = memMap_.find(key);
    if (it != memMap_.end()) {
        memLru_.splice(memLru_.begin(), memLru_, it->second.lruIt);
        return it->second.bmp;
    }
    if (!diskEnabled_) return nullptr;
    auto bmp = LoadFromDiskLocked(key);
    if (!bmp) return nullptr;

    const size_t bytes = bmp->pixels.size();
    memLru_.push_front(key);
    memMap_[key] = MemItem{bmp, bytes, memLru_.begin()};
    memBytes_ += bytes;
    EvictMemLocked();
    return bmp;
}

void TempThumbCache::Put(uint64_t key, DecodedBitmapPtr bmp) {
    if (!bmp || bmp->pixels.empty()) return;
    std::lock_guard lock(mutex_);
    const size_t bytes = bmp->pixels.size();
    auto it = memMap_.find(key);
    if (it != memMap_.end()) {
        memBytes_ -= it->second.bytes;
        it->second.bmp = std::move(bmp);
        it->second.bytes = bytes;
        memBytes_ += bytes;
        memLru_.splice(memLru_.begin(), memLru_, it->second.lruIt);
    } else {
        memLru_.push_front(key);
        memMap_[key] = MemItem{std::move(bmp), bytes, memLru_.begin()};
        memBytes_ += bytes;
    }
    EvictMemLocked();
}
