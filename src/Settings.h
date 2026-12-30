#pragma once

#include "Common.h"
#include <string>
#include <vector>

struct Settings {
    // ウィンドウ位置・レイアウト
    int  winX = CW_USEDEFAULT;
    int  winY = CW_USEDEFAULT;
    int  winW = 1280;
    int  winH = 820;
    bool winMaximized = false;
    bool showTree = true;
    int  treeWidth = 248;

    // 別ウィンドウ ビューア／スライドショー設定
    bool viewerSeparateWindow = true; // true: 昔のViX風に別ウィンドウで開く（既定ON）
    int  viewerWinX = CW_USEDEFAULT;
    int  viewerWinY = CW_USEDEFAULT;
    int  viewerWinW = 1120;
    int  viewerWinH = 760;
    bool viewerWinMaximized = false;
    bool viewerTopMost = false;       // ビューアを常に手前に表示

    // カタログ表示
    int       thumbSize = 180; // 80..360
    SortField sortField = SortField::Name;
    bool      sortDesc = false;
    bool      includeSubfolders = false;

    // 小さい画像の除外フィルタ（ViX 継承機能）
    bool filterEnabled = true;
    int  minWidth = 200;    // px (0 = 指定なし)
    int  minHeight = 200;   // px (0 = 指定なし)
    int  minFileKB = 10;    // KB (0 = 指定なし)

    // 操作・ナビゲーション
    int  jumpStep = 10;            // 上下キーのジャンプ件数（デフォルト10件）
    bool catalogUpDownJump = false;// false: グリッド行移動（推奨）, true: カタログでも±N件ジャンプ
    bool skipEmptyFolders = true;  // PageUp/PageDown で画像なしフォルダをスキップ
    bool wheelNavInViewer = true;  // ビューアでホイール単体めくり

    // スライドショー・ビューア
    float slideshowIntervalSec = 3.0f;
    bool  slideshowLoop = true;
    bool  slideshowShuffle = false;
    bool  checkerboardBg = false;  // 透過画像の市松模様背景
    bool  confirmDelete = false;   // Del ゴミ箱削除時に確認ダイアログ

    // 一時キャッシュ（恒久キャッシュは持たない）
    bool tempDiskCache = true;     // メモリ溢れ時に %TEMP%\ViXR_<pid> へ一時退避（終了時削除）
    int  memCacheMB = 256;         // メモリサムネイルキャッシュ上限 (MB)

    // 最後に開いたフォルダ & お気に入り
    std::wstring              lastFolder;
    std::vector<std::wstring> favorites;

    void Load();
    void Save() const;
    bool IsFavorite(const std::wstring& dir) const;
    bool ToggleFavorite(const std::wstring& dir);
};
