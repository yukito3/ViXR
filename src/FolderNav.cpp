#include "FolderNav.h"
#include "ImageDecoder.h"

#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <cwchar>

namespace {

bool IsHiddenOrSystem(DWORD attrs) {
    return (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
}

void EnumImagesRecursive(const std::wstring& dir, bool recursive,
                         const std::atomic<bool>& cancel,
                         std::atomic<int>& scannedCount,
                         std::vector<ImageEntry>& out) {
    if (cancel.load(std::memory_order_relaxed)) return;
    std::wstring clean = NormalizeDirPath(dir);
    std::wstring pattern = (clean.back() == L'\\') ? (clean + L"*") : (clean + L"\\*");

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;

    std::vector<std::wstring> subdirs;
    do {
        if (cancel.load(std::memory_order_relaxed)) break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;

        const std::wstring full = (clean.back() == L'\\') ? (clean + fd.cFileName) : (clean + L"\\" + fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recursive && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                subdirs.push_back(full);
            }
        } else {
            const std::wstring ext = ImageDecoder::ExtractExtLower(fd.cFileName);
            if (!ImageDecoder::IsSupportedExtension(ext)) continue;

            ImageEntry e;
            e.path = full;
            e.name = fd.cFileName;
            e.ext = ext;
            e.fileSize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            e.mtime = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            e.isSvg = ImageDecoder::IsSvgExtension(ext);
            e.isGif = ImageDecoder::IsGifExtension(ext);
            e.cacheKey = HashKey(e.path, e.mtime, e.fileSize);
            out.push_back(std::move(e));
            scannedCount.fetch_add(1, std::memory_order_relaxed);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    if (recursive && !cancel.load(std::memory_order_relaxed)) {
        std::sort(subdirs.begin(), subdirs.end(), [](const std::wstring& a, const std::wstring& b) {
            return StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
        });
        for (const auto& s : subdirs) {
            if (cancel.load(std::memory_order_relaxed)) break;
            EnumImagesRecursive(s, true, cancel, scannedCount, out);
        }
    }
}

bool IsSystemOrSkippedDirName(const std::wstring& nameLower) {
    return nameLower == L"windows" || nameLower == L"program files" ||
           nameLower == L"program files (x86)" || nameLower == L"programdata" ||
           nameLower == L"$recycle.bin" || nameLower == L"system volume information" ||
           nameLower == L"recovery" || nameLower == L"msocache" ||
           nameLower == L"node_modules" || nameLower == L".git";
}

bool HasVisibleImageFast(const std::wstring& dir, const Settings& settings,
                         WicThreadContext*& wicCtx, int depth) {
    if (depth > 8) return false;
    std::wstring clean = NormalizeDirPath(dir);
    std::wstring pattern = (clean.back() == L'\\') ? (clean + L"*") : (clean + L"\\*");

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return false;

    const uint64_t minBytes = settings.filterEnabled ? static_cast<uint64_t>(settings.minFileKB) * 1024ULL : 0ULL;
    const bool checkDims = settings.filterEnabled && (settings.minWidth > 0 || settings.minHeight > 0);

    std::vector<std::wstring> subdirs;
    bool found = false;
    int dimChecks = 0;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (settings.includeSubfolders && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                !IsHiddenOrSystem(fd.dwFileAttributes)) {
                subdirs.push_back((clean.back() == L'\\') ? (clean + fd.cFileName) : (clean + L"\\" + fd.cFileName));
            }
        } else {
            const std::wstring ext = ImageDecoder::ExtractExtLower(fd.cFileName);
            if (!ImageDecoder::IsSupportedExtension(ext)) continue;

            const uint64_t fsize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            if (minBytes > 0 && fsize < minBytes) continue;

            if (checkDims) {
                if (!wicCtx) wicCtx = new WicThreadContext();
                const std::wstring full = (clean.back() == L'\\') ? (clean + fd.cFileName) : (clean + L"\\" + fd.cFileName);
                int w = 0, h2 = 0;
                if (ImageDecoder::ReadImageDimensions(wicCtx->factory(), full, w, h2)) {
                    if ((settings.minWidth > 0 && w < settings.minWidth) ||
                        (settings.minHeight > 0 && h2 < settings.minHeight)) {
                        if (++dimChecks >= 64) {
                            // 極端に大量の小アイコンだけのフォルダで止まらないよう打ち切り
                            break;
                        }
                        continue;
                    }
                }
            }
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    if (found) return true;
    if (settings.includeSubfolders) {
        for (const auto& s : subdirs) {
            if (HasVisibleImageFast(s, settings, wicCtx, depth + 1)) return true;
        }
    }
    return false;
}

struct NavBudget {
    int    dirsVisited = 0;
    double deadlineSec = 0.0;
    WicThreadContext* wic = nullptr;
    ~NavBudget() { delete wic; }
    bool Exhausted() const { return dirsVisited >= 800 || NowSec() > deadlineSec; }
};

bool FolderMatchesNav(const std::wstring& dir, const Settings& settings, NavBudget& budget) {
    ++budget.dirsVisited;
    if (!settings.skipEmptyFolders) return true;
    return HasVisibleImageFast(dir, settings, budget.wic, 0);
}

// 前順 DFS（dir の子孫から最初の対象フォルダを探す）
std::wstring FindFirstInSubtree(const std::wstring& dir, bool includeSelf,
                                const Settings& settings, NavBudget& budget, int depth) {
    if (budget.Exhausted() || depth > 12) return L"";
    if (includeSelf && FolderMatchesNav(dir, settings, budget)) return dir;
    if (settings.includeSubfolders && includeSelf) return L""; // サブフォルダ込み時は子へ潜らない

    auto subs = FolderNav::ListSubdirectories(dir);
    for (const auto& s : subs) {
        if (budget.Exhausted()) break;
        if (IsSystemOrSkippedDirName(ToLowerW(FileNamePart(s)))) continue;
        std::wstring hit = FindFirstInSubtree(s, true, settings, budget, depth + 1);
        if (!hit.empty()) return hit;
    }
    return L"";
}

// 逆前順 DFS（dir の部分木から最後の対象フォルダを探す: 最深末尾の子 → 自身）
std::wstring FindLastInSubtree(const std::wstring& dir, const Settings& settings,
                               NavBudget& budget, int depth) {
    if (budget.Exhausted() || depth > 12) return L"";
    if (!settings.includeSubfolders) {
        auto subs = FolderNav::ListSubdirectories(dir);
        for (int i = static_cast<int>(subs.size()) - 1; i >= 0; --i) {
            if (budget.Exhausted()) break;
            if (IsSystemOrSkippedDirName(ToLowerW(FileNamePart(subs[i])))) continue;
            std::wstring hit = FindLastInSubtree(subs[i], settings, budget, depth + 1);
            if (!hit.empty()) return hit;
        }
    }
    if (FolderMatchesNav(dir, settings, budget)) return dir;
    return L"";
}

} // namespace

namespace FolderNav {

std::vector<std::wstring> ListLogicalDrives() {
    std::vector<std::wstring> drives;
    wchar_t buf[512]{};
    DWORD n = GetLogicalDriveStringsW(511, buf);
    if (n == 0 || n > 511) return drives;
    for (const wchar_t* p = buf; *p; p += wcslen(p) + 1) {
        UINT t = GetDriveTypeW(p);
        if (t == DRIVE_FIXED || t == DRIVE_REMOVABLE || t == DRIVE_REMOTE || t == DRIVE_RAMDISK) {
            drives.emplace_back(p);
        }
    }
    return drives;
}

std::vector<std::wstring> ListSubdirectories(const std::wstring& dir) {
    std::vector<std::wstring> out;
    std::wstring clean = NormalizeDirPath(dir);
    if (clean.empty()) return out;
    std::wstring pattern = (clean.back() == L'\\') ? (clean + L"*") : (clean + L"\\*");

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                FindExSearchLimitToDirectories, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return out;

    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (IsHiddenOrSystem(fd.dwFileAttributes)) continue;
        out.push_back((clean.back() == L'\\') ? (clean + fd.cFileName) : (clean + L"\\" + fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) {
        return StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
    });
    return out;
}

std::vector<SubfolderCard> BuildSubfolderCards(const std::wstring& dir,
                                               const Settings& settings,
                                               const std::atomic<bool>* cancel,
                                               double budgetSec) {
    std::vector<SubfolderCard> cards;
    auto subs = ListSubdirectories(dir);
    if (subs.empty()) return cards;

    cards.reserve(subs.size());
    const uint64_t minBytes = settings.filterEnabled ? static_cast<uint64_t>(settings.minFileKB) * 1024ULL : 0ULL;
    const double deadline = NowSec() + budgetSec;

    for (const auto& sub : subs) {
        if (cancel && cancel->load(std::memory_order_relaxed)) break;
        SubfolderCard c;
        c.path = sub;
        c.name = FileNamePart(sub);

        if (NowSec() <= deadline) {
            std::wstring clean = NormalizeDirPath(sub);
            std::wstring pattern = (clean.back() == L'\\') ? (clean + L"*") : (clean + L"\\*");
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                        FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (h != INVALID_HANDLE_VALUE) {
                c.imageCount = 0;
                c.subDirCount = 0;
                std::wstring fallbackCover;
                uint64_t fallbackKey = 0;
                bool fallbackSvg = false;
                int visited = 0;
                do {
                    if (cancel && cancel->load(std::memory_order_relaxed)) break;
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                        if (!IsHiddenOrSystem(fd.dwFileAttributes)) ++c.subDirCount;
                    } else {
                        const std::wstring ext = ImageDecoder::ExtractExtLower(fd.cFileName);
                        if (!ImageDecoder::IsSupportedExtension(ext)) continue;
                        const uint64_t fsize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                        const uint64_t mtime = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                                               fd.ftLastWriteTime.dwLowDateTime;
                        const std::wstring full = (clean.back() == L'\\') ? (clean + fd.cFileName)
                                                                          : (clean + L"\\" + fd.cFileName);
                        if (minBytes == 0 || fsize >= minBytes) {
                            ++c.imageCount;
                            if (c.coverPath.empty()) {
                                c.coverPath = full;
                                c.coverKey = HashKey(full, mtime, fsize);
                                c.coverIsSvg = ImageDecoder::IsSvgExtension(ext);
                            }
                        } else if (fallbackCover.empty()) {
                            fallbackCover = full;
                            fallbackKey = HashKey(full, mtime, fsize);
                            fallbackSvg = ImageDecoder::IsSvgExtension(ext);
                        }
                    }
                    if (++visited >= 2000) break;
                } while (FindNextFileW(h, &fd));
                FindClose(h);

                if (c.coverPath.empty() && !fallbackCover.empty()) {
                    c.coverPath = std::move(fallbackCover);
                    c.coverKey = fallbackKey;
                    c.coverIsSvg = fallbackSvg;
                }
            }
        }
        cards.push_back(std::move(c));
    }
    return cards;
}

bool HasSubdirectories(const std::wstring& dir) {
    std::wstring clean = NormalizeDirPath(dir);
    if (clean.empty()) return false;
    std::wstring pattern = (clean.back() == L'\\') ? (clean + L"*") : (clean + L"\\*");

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                FindExSearchLimitToDirectories, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool has = false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (IsHiddenOrSystem(fd.dwFileAttributes)) continue;
        has = true;
        break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return has;
}

bool HasAnyVisibleImage(const std::wstring& dir, const Settings& settings) {
    WicThreadContext* wic = nullptr;
    bool ok = HasVisibleImageFast(dir, settings, wic, 0);
    delete wic;
    return ok;
}

std::wstring FindNextImageFolder(const std::wstring& currentDir, int delta,
                                 const Settings& settings) {
    if (delta == 0 || currentDir.empty()) return L"";
    const std::wstring normCur = NormalizeDirPath(currentDir);

    NavBudget budget;
    budget.deadlineSec = NowSec() + 1.2;

    if (delta > 0) {
        // 1) まず現在フォルダの子フォルダ配下を前順 DFS で探索（サブフォルダ込みモード時はスキップ）
        if (!settings.includeSubfolders) {
            std::wstring childHit = FindFirstInSubtree(normCur, false, settings, budget, 0);
            if (!childHit.empty()) return childHit;
        }

        // 2) 兄弟の次フォルダを探索し、末端に達したら親階層へ上がって次の枝を探す
        std::wstring node = normCur;
        while (!budget.Exhausted()) {
            const std::wstring parent = ParentDirPath(node);
            if (parent.empty() || ToLowerW(parent) == ToLowerW(node)) break;

            auto siblings = ListSubdirectories(parent);
            const std::wstring nodeLower = ToLowerW(node);
            int curIdx = -1;
            for (int i = 0; i < static_cast<int>(siblings.size()); ++i) {
                if (ToLowerW(NormalizeDirPath(siblings[i])) == nodeLower) {
                    curIdx = i;
                    break;
                }
            }

            if (curIdx >= 0) {
                for (int i = curIdx + 1; i < static_cast<int>(siblings.size()); ++i) {
                    if (budget.Exhausted()) break;
                    if (IsSystemOrSkippedDirName(ToLowerW(FileNamePart(siblings[i])))) continue;
                    std::wstring hit = FindFirstInSubtree(siblings[i], true, settings, budget, 0);
                    if (!hit.empty()) return hit;
                }
            }

            // 親へ登る（ドライブ直下を越えてシステム全体を延々探索しないよう、親がドライブ根で兄弟探索済みなら終了）
            node = parent;
        }
        return L"";
    } else {
        // 逆方向（PageUp）: 前の兄弟の末尾部分木 → 親自身 → さらに上の前の兄弟へ
        std::wstring node = normCur;
        while (!budget.Exhausted()) {
            const std::wstring parent = ParentDirPath(node);
            if (parent.empty() || ToLowerW(parent) == ToLowerW(node)) break;

            auto siblings = ListSubdirectories(parent);
            const std::wstring nodeLower = ToLowerW(node);
            int curIdx = -1;
            for (int i = 0; i < static_cast<int>(siblings.size()); ++i) {
                if (ToLowerW(NormalizeDirPath(siblings[i])) == nodeLower) {
                    curIdx = i;
                    break;
                }
            }

            if (curIdx > 0) {
                for (int i = curIdx - 1; i >= 0; --i) {
                    if (budget.Exhausted()) break;
                    if (IsSystemOrSkippedDirName(ToLowerW(FileNamePart(siblings[i])))) continue;
                    std::wstring hit = FindLastInSubtree(siblings[i], settings, budget, 0);
                    if (!hit.empty()) return hit;
                }
            }

            // 親フォルダ自体に画像があればそこへ移動（前順 DFS の完全対称）
            if (FolderMatchesNav(parent, settings, budget)) {
                return parent;
            }
            node = parent;
        }
        return L"";
    }
}

void FilterAndSort(std::vector<ImageEntry>& allEntries,
                   const Settings& settings,
                   std::vector<int>& outVisibleIndices,
                   int& outExcludedCount) {
    outVisibleIndices.clear();
    outExcludedCount = 0;

    const uint64_t minBytes = settings.filterEnabled ? static_cast<uint64_t>(settings.minFileKB) * 1024ULL : 0ULL;
    const int minW = settings.filterEnabled ? settings.minWidth : 0;
    const int minH = settings.filterEnabled ? settings.minHeight : 0;

    for (int i = 0; i < static_cast<int>(allEntries.size()); ++i) {
        ImageEntry& e = allEntries[i];
        bool excl = false;
        if (settings.filterEnabled) {
            if (minBytes > 0 && e.fileSize < minBytes) {
                excl = true;
            } else if (e.dimsKnown && ((minW > 0 && e.width < minW) || (minH > 0 && e.height < minH))) {
                excl = true;
            }
        }
        e.excluded = excl;
        if (excl) ++outExcludedCount;
        else outVisibleIndices.push_back(i);
    }

    const SortField field = settings.sortField;
    const bool desc = settings.sortDesc;

    std::sort(outVisibleIndices.begin(), outVisibleIndices.end(), [&](int ia, int ib) {
        const ImageEntry& a = allEntries[ia];
        const ImageEntry& b = allEntries[ib];
        int cmp = 0;
        switch (field) {
        case SortField::Name:
            cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            if (cmp == 0) cmp = StrCmpLogicalW(a.path.c_str(), b.path.c_str());
            break;
        case SortField::Modified:
            if (a.mtime != b.mtime) cmp = (a.mtime < b.mtime) ? -1 : 1;
            else cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            break;
        case SortField::FileSize:
            if (a.fileSize != b.fileSize) cmp = (a.fileSize < b.fileSize) ? -1 : 1;
            else cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            break;
        case SortField::Resolution: {
            const uint64_t pa = static_cast<uint64_t>(a.width) * static_cast<uint64_t>(a.height);
            const uint64_t pb = static_cast<uint64_t>(b.width) * static_cast<uint64_t>(b.height);
            if (pa != pb) cmp = (pa < pb) ? -1 : 1;
            else cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            break;
        }
        }
        return desc ? (cmp > 0) : (cmp < 0);
    });
}

} // namespace FolderNav

FolderScanner::~FolderScanner() {
    Cancel();
}

void FolderScanner::Cancel() {
    cancel_.store(true);
    if (worker_.joinable()) worker_.join();
    running_.store(false);
}

void FolderScanner::Start(HWND notifyWnd, const std::wstring& folder,
                          const Settings& settings, bool needDimensions, uint64_t generation) {
    Cancel();
    cancel_.store(false);
    running_.store(true);
    scannedCount_.store(0);
    {
        std::lock_guard lock(mutex_);
        hasResult_ = false;
    }

    const std::wstring targetDir = NormalizeDirPath(folder);
    const bool includeSubfolders = settings.includeSubfolders;
    const SortField sortField = settings.sortField;
    const bool sortDesc = settings.sortDesc;
    const uint64_t minBytes = settings.filterEnabled ? static_cast<uint64_t>(settings.minFileKB) * 1024ULL : 0ULL;

    const Settings settingsSnap = settings;

    worker_ = std::thread([this, notifyWnd, targetDir, includeSubfolders, needDimensions,
                           sortField, sortDesc, minBytes, generation, settingsSnap]() {
        std::vector<ImageEntry> all;
        EnumImagesRecursive(targetDir, includeSubfolders, cancel_, scannedCount_, all);

        auto publishSnapshot = [&](const std::vector<ImageEntry>& entries,
                                   std::vector<SubfolderCard> subfolders,
                                   bool partial) {
            if (cancel_.load()) return;
            ScanResult snap;
            snap.generation = generation;
            snap.folder = targetDir;
            snap.allEntries = entries;
            snap.subfolders = std::move(subfolders);
            snap.isPartial = partial;
            snap.cancelled = false;
            {
                std::lock_guard lock(mutex_);
                result_ = std::move(snap);
                hasResult_ = true;
            }
            if (notifyWnd) {
                PostMessageW(notifyWnd, partial ? WM_APP_SCAN_PROGRESS : WM_APP_SCAN_DONE,
                             static_cast<WPARAM>(generation), 0);
            }
        };

        // 1ページ目から正しい順で先に出せるよう、解像度ソート以外は先に軽量ソートしておく
        if (!cancel_.load() && !all.empty() && sortField != SortField::Resolution) {
            std::sort(all.begin(), all.end(), [&](const ImageEntry& a, const ImageEntry& b) {
                int cmp = 0;
                if (sortField == SortField::Name) {
                    cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
                    if (cmp == 0) cmp = StrCmpLogicalW(a.path.c_str(), b.path.c_str());
                } else if (sortField == SortField::Modified) {
                    cmp = (a.mtime != b.mtime) ? ((a.mtime < b.mtime) ? -1 : 1)
                                               : StrCmpLogicalW(a.name.c_str(), b.name.c_str());
                } else if (sortField == SortField::FileSize) {
                    cmp = (a.fileSize != b.fileSize) ? ((a.fileSize < b.fileSize) ? -1 : 1)
                                                     : StrCmpLogicalW(a.name.c_str(), b.name.c_str());
                }
                return sortDesc ? (cmp > 0) : (cmp < 0);
            });
        }

        // ピクセルサイズ除外または解像度ソート時は、1ページ目分を最優先で読んですぐサムネイル表示！
        if (needDimensions && !cancel_.load() && !all.empty()) {
            const size_t total = all.size();
            const unsigned int hw = std::thread::hardware_concurrency();
            const unsigned int threads = std::clamp(hw ? hw : 4u, 2u, 8u);

            auto probeRange = [&](size_t startIdx, size_t endIdx) {
                if (startIdx >= endIdx || cancel_.load()) return;
                std::atomic<size_t> cursor{startIdx};
                const unsigned int tCount = std::min<unsigned int>(threads, static_cast<unsigned int>(endIdx - startIdx));
                std::vector<std::thread> pool;
                pool.reserve(tCount);
                for (unsigned int t = 0; t < tCount; ++t) {
                    pool.emplace_back([&]() {
                        WicThreadContext wic;
                        for (;;) {
                            if (cancel_.load(std::memory_order_relaxed)) break;
                            const size_t idx = cursor.fetch_add(1, std::memory_order_relaxed);
                            if (idx >= endIdx) break;
                            // すでにファイルサイズ下限で除外されるものはヘッダ読取をスキップして高速化
                            if (minBytes > 0 && all[idx].fileSize < minBytes) continue;
                            int w = 0, h = 0;
                            if (ImageDecoder::ReadImageDimensions(wic.factory(), all[idx].path, w, h)) {
                                all[idx].width = w;
                                all[idx].height = h;
                                all[idx].dimsKnown = true;
                            }
                        }
                    });
                }
                for (auto& th : pool) th.join();
            };

            // 1) まずカタログ 1 ページ目相当（先頭 48 件）だけ超高速に読んで即表示！
            const size_t firstChunk = std::min<size_t>(total, 48);
            probeRange(0, firstChunk);
            if (!cancel_.load() && firstChunk < total) {
                std::vector<ImageEntry> prefix(all.begin(), all.begin() + static_cast<ptrdiff_t>(firstChunk));
                publishSnapshot(prefix, {}, true);
            }

            // 2) 残りはチャンク単位（240 件ごと）で読み込みながら段階的に UI へ反映
            constexpr size_t kStepChunk = 240;
            for (size_t pos = firstChunk; pos < total && !cancel_.load(); pos += kStepChunk) {
                const size_t end = std::min<size_t>(total, pos + kStepChunk);
                probeRange(pos, end);
                if (!cancel_.load() && end < total) {
                    std::vector<ImageEntry> prefix(all.begin(), all.begin() + static_cast<ptrdiff_t>(end));
                    publishSnapshot(prefix, {}, true);
                }
            }
        }

        // 表示対象画像が 0 枚のときは、直下サブフォルダのカード一覧をバックグラウンドで用意
        std::vector<SubfolderCard> subCards;
        if (!cancel_.load()) {
            bool anyVisible = false;
            for (const auto& e : all) {
                if (settingsSnap.filterEnabled) {
                    if (minBytes > 0 && e.fileSize < minBytes) continue;
                    if (e.dimsKnown) {
                        if (settingsSnap.minWidth > 0 && e.width < settingsSnap.minWidth) continue;
                        if (settingsSnap.minHeight > 0 && e.height < settingsSnap.minHeight) continue;
                    }
                }
                anyVisible = true;
                break;
            }
            if (!anyVisible) {
                subCards = FolderNav::BuildSubfolderCards(targetDir, settingsSnap, &cancel_, 0.45);
            }
        }

        if (cancel_.load()) {
            ScanResult res;
            res.generation = generation;
            res.folder = targetDir;
            res.cancelled = true;
            {
                std::lock_guard lock(mutex_);
                result_ = std::move(res);
                hasResult_ = true;
            }
            running_.store(false);
            return;
        }

        running_.store(false);
        publishSnapshot(all, std::move(subCards), false);
    });
}

bool FolderScanner::TakeResult(ScanResult& out) {
    std::lock_guard lock(mutex_);
    if (!hasResult_) return false;
    out = std::move(result_);
    hasResult_ = false;
    return true;
}
