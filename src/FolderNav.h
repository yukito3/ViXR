#pragma once

#include "Common.h"
#include "Settings.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SubfolderCard {
    std::wstring path;
    std::wstring name;
    int          imageCount = -1;  // -1 = 未計測
    int          subDirCount = 0;
    std::wstring coverPath;
    uint64_t     coverKey = 0;
    bool         coverIsSvg = false;
};

struct ScanResult {
    uint64_t                   generation = 0;
    std::wstring               folder;
    std::vector<ImageEntry>    allEntries;
    std::vector<SubfolderCard> subfolders;
    bool                       isPartial = false; // true = 1ページ目先行/途中経過、false = 完了
    bool                       cancelled = false;
};

namespace FolderNav {

// 利用可能なドライブ一覧 (例: L"C:\\", L"D:\\")
std::vector<std::wstring> ListLogicalDrives();

// 指定フォルダ直下のサブフォルダを自然順で列挙
std::vector<std::wstring> ListSubdirectories(const std::wstring& dir);

// 指定フォルダ直下のサブフォルダをカバーサムネイル付きカード一覧として取得（空フォルダ時カタログ用）
std::vector<SubfolderCard> BuildSubfolderCards(const std::wstring& dir,
                                               const Settings& settings,
                                               const std::atomic<bool>* cancel = nullptr,
                                               double budgetSec = 0.35);

// サブフォルダを 1 つでも持つか（高速チェック）
bool HasSubdirectories(const std::wstring& dir);

// 対応画像が 1 枚以上あるか（除外フィルタ反映・空フォルダスキップ用の高速チェック）
bool HasAnyVisibleImage(const std::wstring& dir, const Settings& settings);

// フォルダ階層を前後へ移動（delta = -1 で前、+1 で次）
// 末端に達したら親階層へ上がって次/前の候補を探索し、画像のないフォルダをスキップする
std::wstring FindNextImageFolder(const std::wstring& currentDir, int delta,
                                 const Settings& settings);

// エントリ一覧に除外フィルタを適用し、表示対象インデックス配列を構築してソート
void FilterAndSort(std::vector<ImageEntry>& allEntries,
                   const Settings& settings,
                   std::vector<int>& outVisibleIndices,
                   int& outExcludedCount);

} // namespace FolderNav

// 非同期フォルダスキャナー（1ページ目先行の段階的読み込み＋並列ヘッダ解像度読み取り）
class FolderScanner {
public:
    FolderScanner() = default;
    ~FolderScanner();

    void Start(HWND notifyWnd, const std::wstring& folder,
               const Settings& settings, bool needDimensions, uint64_t generation);
    void Cancel();

    // WM_APP_SCAN_PROGRESS / WM_APP_SCAN_DONE 受信後に最新スナップショットを取り出す
    bool TakeResult(ScanResult& out);
    bool Running() const { return running_.load(); }
    int  ScannedCount() const { return scannedCount_.load(); }

private:
    std::thread       worker_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> running_{false};
    std::atomic<int>  scannedCount_{0};

    std::mutex mutex_;
    bool       hasResult_ = false;
    ScanResult result_;
};
