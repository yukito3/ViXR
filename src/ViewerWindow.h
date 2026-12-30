#pragma once

#include "Common.h"
#include "FolderNav.h"
#include "PreloadEngine.h"
#include "Settings.h"
#include "TempCache.h"

#include <shellapi.h>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

struct ViewerSharedResources {
    HINSTANCE                  hInst = nullptr;
    HWND                       mainHwnd = nullptr;
    ID3D11Device*              d3dDevice = nullptr;
    ID3D11DeviceContext*       d3dCtx = nullptr;
    ID2D1Device5*              d2dDevice = nullptr;
    IDWriteFactory*            dw = nullptr;
    IDWriteTextFormat*         fBodyB = nullptr;
    IDWriteTextFormat*         fSmall = nullptr;
    IDWriteTextFormat*         fSmallB = nullptr;
    IDWriteTextFormat*         fTiny = nullptr;
    IDWriteTextFormat*         fIcon = nullptr;
    IDWriteTextFormat*         fIconS = nullptr;
    IDWriteTextFormat*         fIconL = nullptr;
    IWICImagingFactory*        wicFactory = nullptr;
    Settings*                  settings = nullptr;
    TempThumbCache*            thumbCache = nullptr;

    // 親アプリへのコールバック
    std::function<void(const std::wstring& folder, const std::wstring& filePath, HWND fromViewer, bool bringUp)> onSyncCatalog;
    std::function<void(class ViewerWindow*)>                                      onCatalogSyncEnabled;
    std::function<void()>                                                         onOpenSettings;
    std::function<void(const std::wstring& folder, int visIdx, bool startSlide)>  onSpawnNewWindow;
    std::function<void(bool rapidActive)>                                         onRapidActivity;
    std::function<void(class ViewerWindow*)>                                      onClosed;
};

// 複数同時起動できる独立ビューア／スライドショーウィンドウ
// それぞれ独自のフォルダ・画像リスト・先読みエンジン・スライドショータイマー・ズーム/回転/全画面/Pin を持つ
LRESULT CALLBACK MultiViewerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

class ViewerWindow {
public:
    explicit ViewerWindow(ViewerSharedResources res);
    ~ViewerWindow();

    static bool RegisterWindowClass(HINSTANCE hi);

    // ウィンドウを作成して初期フォルダ・画像リストで表示
    bool Create(int winIndex,
                const std::wstring& folder,
                std::vector<ImageEntry> allEntries,
                std::vector<int> visibleIndices,
                int startVisIdx,
                bool startSlideshow,
                int cascadeIndex,
                bool startCatalogSync = false);

    // 既存ウィンドウの画像リストや表示インデックスを外部（カタログ）から更新
    void SetImageList(const std::wstring& folder,
                      std::vector<ImageEntry> allEntries,
                      std::vector<int> visibleIndices,
                      int startVisIdx,
                      bool keepCurrentIfSame);
    void ShowIndex(int visIdx, int travelDir = 1, bool isRapidRepeat = false);
    void StartSlideshow();
    void FocusWindow();
    void CloseWindow();

    // 親アプリから 16ms タイマーで呼ばれる更新
    void Tick(double now, float dt);

    // 親アプリの D3D11 デバイスロスト復旧時に SwapChain を作り直す
    void RecreateSwapChain(ID3D11Device* d3dDevice, ID3D11DeviceContext* d3dCtx, ID2D1Device5* d2dDevice);
    void DiscardSwapChain();
    void RefreshAfterSettingsChange();
    void SaveGeometryIfPrimary();

    // テスト・検証用
    void ShowOsd();
    void SetExifOpen(bool open);
    bool SaveScreenshotBmp(const std::wstring& path);
    bool HasLoadedContent() const { return viewerBmp_ != nullptr || viewerSvg_ != nullptr; }

    HWND                hwnd() const { return hwnd_; }
    const std::wstring& folder() const { return folder_; }
    bool                isPlaying() const { return slideshowPlaying_; }
    bool                isCatalogSynced() const { return catalogSync_; }
    bool                isClosed() const { return closed_; }
    int                 winIndex() const { return winIndex_; }
    void                SetCatalogSync(bool enabled, bool silent = false);

private:
    friend LRESULT CALLBACK MultiViewerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    struct HotRect {
        D2D1_RECT_F rc{};
        int         id = 0;
    };

    bool CreateSwapChainResources();
    void ApplyWindowIcons();
    void UpdateDwmAttributes();
    void UpdateTitle();

    void OpenFolderInternal(const std::wstring& dir, const std::wstring& selectFile = L"", bool keepSlideshow = false);
    void OnScanUpdate(bool isDone);
    void MoveFolder(int delta);

    void Step(int delta, bool isRapidRepeat = false);
    void Jump(int dir, bool isRapidRepeat = false);
    void ToggleSlideshow();
    void ToggleFullscreen();
    void ToggleTopMost();
    void ResetTransform();
    void RequestPreloadAround(int centerIdx, int travelDir);
    void SyncCurrentImage();
    bool UploadFrame(const DecodedBitmap& bmp);
    bool LoadSvg(const std::vector<uint8_t>& bytes, int w, int h);

    // ファイル操作
    void DeleteCurrent();
    void CopyCurrentImage();
    void CopyCurrentPath();
    void RevealCurrentInExplorer();
    void ToggleCatalogSync();
    void PushCatalogSync(bool bringCatalogUp);
    void RefreshExifIfNeeded();
    void CopyExifSummary();
    void ShowContextMenu(POINT screenPt);

    // 描画
    float ComputeStageWidth(float W) const;
    void Paint();
    void DrawImage(float W, float H);
    void DrawOsd(float W, float H);
    void DrawExifPanel(float W, float H, float stageW);
    void DrawToast(float W, float H);
    void DrawCheckerboard(const D2D1_RECT_F& rc, float cellSize = 12.f);
    void DrawSpinner(float cx, float cy, float r, D2D1_COLOR_F col);
    ID2D1SolidColorBrush* B(D2D1_COLOR_F c);
    void FillAccent(const D2D1_ROUNDED_RECT& rr, float opacity = 1.f);
    void Txt(const std::wstring& s, const D2D1_RECT_F& rc, IDWriteTextFormat* f,
             D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    void Ico(const wchar_t* glyph, const D2D1_RECT_F& rc, IDWriteTextFormat* f, D2D1_COLOR_F col);
    float TextW(const std::wstring& s, IDWriteTextFormat* f);
    float DrawChip(float x, float y, const wchar_t* icon, D2D1_COLOR_F iconCol,
                   const std::wstring& bold, const std::wstring& text, int hotId, bool alignRight,
                   bool accentBg = false);
    void AddHot(const D2D1_RECT_F& rc, int id);
    float Hov(int id) const;
    int HitTestHot(float x, float y) const;
    void HandleHotClick(int id);
    void Toast(const std::wstring& msg, int kind = 0);

    // 入力
    void OnMouseMove(float x, float y);
    void OnLButtonDown(float x, float y, bool dblClick);
    void OnLButtonUp();
    void OnRButtonUp(float x, float y);
    void OnMouseWheel(int delta, WPARAM keys);
    void OnKeyDown(WPARAM vk, LPARAM lParam);
    void OnDropFiles(HDROP drop);

    ViewerSharedResources res_;
    HWND                  hwnd_ = nullptr;
    HICON                 iconBig_ = nullptr;
    HICON                 iconSmall_ = nullptr;
    float                 dpi_ = 96.f;
    int                   winIndex_ = 1;
    bool                  closed_ = false;
    bool                  fullscreen_ = false;
    bool                  topMost_ = false;
    bool                  catalogSync_ = false;
    WINDOWPLACEMENT       preFsPlacement_{sizeof(WINDOWPLACEMENT)};
    DWORD                 preFsStyle_ = 0;

    // D2D / SwapChain（D3D11/D2Dデバイスは親アプリと共有）
    ComPtr<IDXGISwapChain1>          swapChain_;
    ComPtr<ID2D1DeviceContext5>      dc_;
    ComPtr<ID2D1Bitmap1>             targetBmp_;
    ComPtr<ID2D1SolidColorBrush>     brush_;
    ComPtr<ID2D1LinearGradientBrush> accent_;

    // このウィンドウ固有のフォルダ・画像・先読みエンジン
    std::wstring            folder_;
    std::vector<ImageEntry> allEntries_;
    std::vector<int>        visibleIndices_;
    int                     curIdx_ = -1;
    int                     lastTravelDir_ = 1;
    uint64_t                scanGen_ = 0;
    bool                    hasFirstPartialScan_ = false;
    std::wstring            pendingSelectFile_;
    FolderScanner           scanner_;
    PreloadEngine           preload_;

    // 表示中画像
    uint64_t                 viewerGen_ = 0;
    uint64_t                 loadedKey_ = 0;
    DecodedImagePtr          viewerImg_;
    ComPtr<ID2D1Bitmap1>     viewerBmp_;
    ComPtr<ID2D1SvgDocument> viewerSvg_;
    ComPtr<ID2D1Bitmap1>     placeholderBmp_;
    uint64_t                 placeholderKey_ = 0;
    size_t                   gifFrameIdx_ = 0;
    double                   gifNextFrameAt_ = 0.0;

    // 表示変換・スライドショー
    float        zoom_ = 1.f;
    bool         customZoom_ = false;
    float        panX_ = 0.f;
    float        panY_ = 0.f;
    int          rotDeg_ = 0;
    bool         flipH_ = false;
    bool         slideshowPlaying_ = false;
    double       slideshowNextAt_ = 0.0;
    std::mt19937 rng_{std::random_device{}()};

    // タイミング・OSD・デバウンス
    double now_ = 0.0;
    double lastOsdActivity_ = 0.0;
    float  osdAlpha_ = 1.f;
    double lastFlipAt_ = -10.0;
    double pendingPreloadAt_ = 0.0;
    double waitSince_ = 0.0;
    bool   needsRepaint_ = true;

    // マウス・ドラッグ・ホバー
    std::vector<HotRect>           hots_;
    int                            hoverId_ = 0;
    int                            pressedId_ = 0;
    std::unordered_map<int, float> hovAnim_;
    enum class DragKind { None, Pan, WinPending };
    DragKind dragKind_ = DragKind::None;
    float    dragStartX_ = 0.f;
    float    dragStartY_ = 0.f;
    float    dragOrigX_ = 0.f;
    float    dragOrigY_ = 0.f;
    bool     clickPendingToggleOsd_ = false;
    bool     osdWasVisibleAtDown_ = false;
    bool     trackingMouseLeave_ = false;

    // EXIF 詳細情報パネル
    bool        exifOpen_ = false;
    float       exifScroll_ = 0.f;
    float       exifContentH_ = 0.f;
    float       exifViewH_ = 0.f;
    D2D1_RECT_F exifPanelRc_{};
    ExifInfo    exifInfo_;

    // トースト
    std::wstring toastMsg_;
    int          toastKind_ = 0;
    double       toastAt_ = -10.0;
};
