#pragma once

#include "Common.h"
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>

// サムネイル用 2 層一時キャッシュ（恒久キャッシュは一切持たない）
//   L1: メモリ LRU キャッシュ（既定 256MB）
//   L2: セッション限定一時ディレクトリ (%TEMP%\ViXR_<pid>\) への退避（任意・終了時完全削除）
class TempThumbCache {
public:
    TempThumbCache() = default;
    ~TempThumbCache();

    void Init(size_t memLimitBytes, bool enableDiskTemp);
    void Configure(size_t memLimitBytes, bool enableDiskTemp);
    void Shutdown();

    // メモリまたは一時ファイルから取得（ヒット時は L1 へ昇格）
    DecodedBitmapPtr Get(uint64_t key);

    // メモリに格納（上限超過時は古い項目を一時ファイルへ退避または破棄）
    void Put(uint64_t key, DecodedBitmapPtr bmp);

    void Clear();

    size_t MemoryBytes() const;
    size_t DiskBytes() const;

private:
    struct MemItem {
        DecodedBitmapPtr          bmp;
        size_t                    bytes = 0;
        std::list<uint64_t>::iterator lruIt;
    };

    struct DiskItem {
        size_t                    bytes = 0;
        std::list<uint64_t>::iterator lruIt;
    };

    void SweepStaleSessionDirs();
    bool EnsureTempDirLocked();
    std::wstring TempFilePathLocked(uint64_t key) const;
    void EvictMemLocked();
    void EvictDiskLocked();
    void SpillToDiskLocked(uint64_t key, const DecodedBitmapPtr& bmp);
    DecodedBitmapPtr LoadFromDiskLocked(uint64_t key);
    void DeleteTempDirLocked();

    mutable std::mutex mutex_;
    size_t             memLimit_ = 256ULL * 1024 * 1024;
    size_t             diskLimit_ = 512ULL * 1024 * 1024;
    bool               diskEnabled_ = true;
    bool               tempDirCreated_ = false;
    std::wstring       tempDir_;

    std::list<uint64_t>                      memLru_;
    std::unordered_map<uint64_t, MemItem>    memMap_;
    size_t                                   memBytes_ = 0;

    std::list<uint64_t>                      diskLru_;
    std::unordered_map<uint64_t, DiskItem>   diskMap_;
    size_t                                   diskBytes_ = 0;
};
