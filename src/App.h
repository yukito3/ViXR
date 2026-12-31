#pragma once

#include "Common.h"
#include "FolderNav.h"
#include "PreloadEngine.h"
#include "Settings.h"
#include "TempCache.h"
#include "ThumbEngine.h"
#include "ViewerWindow.h"

#include <shellapi.h>
#include <list>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

struct LaunchArgs {
    std::wstring initialPath;
    std::wstring dumpUiDir;
    bool         verifyExit = false;
    bool         startSlideshow = false;
};

enum class ViewMode {
    Catalog,
    Viewer,
};

struct TreeNode {
    std::wstring path;
    std::wstring label;
    int          depth = 0;
    bool         expanded = false;
    bool         childrenLoaded = false;
    bool         hasChildren = false;
    bool         isDrive = false;
    bool         isFavoriteHeader = false;
    bool         isFavoriteItem = false;
};

struct HotRect {
    D2D1_RECT_F rc{};
    int         id = 0;
};

enum HotId : int {
    H_NONE = 0,

    // Titlebar
    H_MINIMIZE,
    H_MAXIMIZE,
    H_CLOSE,
    H_SETTINGS,
    H_EXIF_TOGGLE,
    H_EXIF_PANEL,
    H_EXIF_COPY,
    H_EXIF_CLOSE,
    H_TOGGLE_TREE,
    H_TOGGLE_SUBFOLDERS,
    H_FILTER_PILL,
    H_NAV_BACK,
    H_NAV_FWD,
    H_NAV_UP,
    H_FOLDER_PREV,
    H_FOLDER_NEXT,
    H_PATH_EDIT,
    H_FAV_STAR,

    // Catalog toolbar
    H_SORT_NAME,
    H_SORT_MODIFIED,
    H_SORT_SIZE,
    H_SORT_RES,
    H_SORT_DIR,
    H_THUMB_MINUS,
    H_THUMB_PLUS,
    H_THUMB_SLIDER,
    H_START_SLIDE,

    // Splitter & Scrollbars
    H_SPLITTER,
    H_GRID_SCROLLBAR,
    H_TREE_SCROLLBAR,

    // Viewer OSD
    H_V_BACK_CATALOG,
    H_V_CLOSE_VIEWER,
    H_V_PREV,
    H_V_NEXT,
    H_V_JUMP_PREV,
    H_V_JUMP_NEXT,
    H_V_PLAY,
    H_V_ROTATE,
    H_V_FLIP,
    H_V_CHECKER,
    H_V_FIT,
    H_V_ACTUAL,
    H_V_PIN,
    H_V_FULLSCREEN,
    H_V_FOLDER_PREV,
    H_V_FOLDER_NEXT,

    // Settings drawer
    H_SCRIM,
    H_PANEL,
    H_S_SEPARATE_WIN,
    H_S_FILTER_TOG,
    H_S_MINW_DEC,
    H_S_MINW_INC,
    H_S_MINH_DEC,
    H_S_MINH_INC,
    H_S_MINKB_DEC,
    H_S_MINKB_INC,
    H_S_JUMP_DEC5,
    H_S_JUMP_DEC1,
    H_S_JUMP_INC1,
    H_S_JUMP_INC5,
    H_S_CAT_UD_ROW,
    H_S_CAT_UD_JUMP,
    H_S_SKIP_EMPTY,
    H_S_SUBFOLDERS,
    H_S_WHEEL_NAV,
    H_S_SLIDE_DEC,
    H_S_SLIDE_INC,
    H_S_SLIDE_LOOP,
    H_S_SLIDE_SHUFFLE,
    H_S_CHECKER,
    H_S_CONFIRM_DEL,
    H_S_TEMP_DISK,
    H_S_MEM_128,
    H_S_MEM_256,
    H_S_MEM_512,
    H_S_MEM_1024,
    H_S_CLEAR_CACHE,
    H_S_REG_ASSOC,
    H_S_UNREG_ASSOC,

    // Dynamic ranges
    H_TREE_BASE      = 10000,
    H_TREE_CHEVRON   = 20000,
    H_SUBFOLDER_BASE = 50000,
    H_GRID_BASE      = 100000,
};

struct LayoutRects {
    float       W = 0, H = 0;
    D2D1_RECT_F title{};
    D2D1_RECT_F tree{};
    D2D1_RECT_F splitter{};
    D2D1_RECT_F toolbar{};
    D2D1_RECT_F grid{};
    D2D1_RECT_F exif{};
    D2D1_RECT_F status{};
    D2D1_RECT_F stage{}; // Viewer full area
};

struct GridMetrics {
    int   cols = 1;
    int   rows = 1;
    float cellW = 180.f;
    float cellH = 212.f;
    float padX = 14.f;
    float padY = 12.f;
    float gap = 12.f;
    float contentH = 0.f;
    float viewH = 0.f;
};

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

class App {
public:
    App() = default;
    ~App();

    bool Init(HINSTANCE hi, const LaunchArgs& args);
    int  Run();
    void Shutdown();

private:
    friend LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    // Direct3D11 / Direct2D 1.3 / DirectWrite
    bool InitGraphics();
    bool CreateSwapChainResources();
    void DiscardGraphics();
    void CreateTextFormats();
    void ApplyWindowIcons();
    void UpdateDwmAttributes();

    // 複数独立ビューア／スライドショーウィンドウ管理
    ViewerWindow* SpawnViewerWindow(const std::wstring& folder, int visIdx, bool startSlideshow,
                                    bool autoCatalogSync = false);
    ViewerWindow* FindIdleLinkedViewer(const std::wstring& folder);
    void          PruneClosedViewers();
    void          NotifyViewersSettingsChanged();

    // Layout & Geometry
    LayoutRects ComputeLayout() const;
    GridMetrics ComputeGridMetrics(const LayoutRects& L) const;
    void        ClampScrolls(const LayoutRects& L);
    void        EnsureGridItemVisible(int visIdx);

    // Folder Tree
    void RebuildTreeRoot();
    void ExpandTreeToFolder(const std::wstring& dir);
    void ToggleTreeNode(int treeIdx);
    void RefreshFavoritesInTree();

    // Folder Loading, Filtering, Navigation
    void OpenFolder(const std::wstring& dir, bool recordHistory = true,
                    const std::wstring& selectFilePath = L"", bool openInViewer = false);
    void StartScan(const std::wstring& dir);
    void OnScanUpdate(bool isDone);
    void ApplyFilterAndSort(bool keepSelection = true);
    void MoveSiblingFolder(int delta);
    void NavigateHistory(int delta);
    void NavigateUpFolder();
    void PickFolderDialog();
    void BeginPathEdit();
    void EndPathEdit(bool commit);
    void UpdatePathEditLayout();

    // Viewer / Slide / Preload
    void EnterViewer(int visIdx, bool forceNewWindow = false, bool startSlideshow = false);
    void ExitViewer();
    void SetViewerIndex(int newVisIdx, int travelDir = 1, bool isRapidRepeat = false);
    void StepViewer(int delta, bool isRapidRepeat = false);
    void JumpViewer(int dir, bool isRapidRepeat = false); // ±settings_.jumpStep
    void ToggleSlideshow();
    void ToggleFullscreen();
    void RequestPreloadAround(int centerVisIdx, int travelDir);
    void SyncCurrentViewerImage();
    void ResetViewerTransform();
    bool UploadViewerFrame(const DecodedBitmap& bmp);
    bool LoadViewerSvg(const std::vector<uint8_t>& bytes, int w, int h);

    // File operations (Phase 2)
    void DeleteCurrentOrSelected();
    void RenameCurrentOrSelected();
    void CopySelectedImageToClipboard();
    void CopyTextToClipboard(const std::wstring& text);
    void CopySelectedPathToClipboard();
    void RevealSelectedInExplorer();
    void ShowContextMenu(POINT screenPt, int visIdx);
    void ShowFolderContextMenu(POINT screenPt, const std::wstring& folderPath);

    // GPU Thumbnail Cache
    ID2D1Bitmap1* GetOrUploadGpuThumb(uint64_t key, const DecodedBitmapPtr& bmp);
    ID2D1SvgDocument* GetOrCreateThumbSvg(uint64_t key, const std::wstring& path);
    void ClearGpuCaches();

    // Rendering (Render.cpp)
    void Paint();
    void RenderScene(ID2D1DeviceContext5* dc);
    void DrawTitleBar(const LayoutRects& L);
    void DrawCatalog(const LayoutRects& L);
    void DrawFolderTree(const LayoutRects& L);
    void DrawCatalogToolbar(const LayoutRects& L);
    void DrawThumbnailGrid(const LayoutRects& L);
    void DrawStatusBar(const LayoutRects& L);
    void DrawViewer(const LayoutRects& L);
    void DrawViewerOsd(const LayoutRects& L);
    void DrawExifPanel(const LayoutRects& L);
    void DrawSettingsDrawer(const LayoutRects& L);
    void DrawToast(const LayoutRects& L);
    void RefreshExifIfNeeded();
    void DrawCheckerboard(const D2D1_RECT_F& rc, float cellSize = 10.f);
    void DrawAppLogo(const D2D1_RECT_F& rc);
    void DrawSpinner(float cx, float cy, float r, D2D1_COLOR_F col);

    // Drawing helpers
    ID2D1SolidColorBrush* B(D2D1_COLOR_F c);
    void FillAccent(const D2D1_ROUNDED_RECT& rr, float opacity = 1.f);
    void DrawAccentBorder(const D2D1_ROUNDED_RECT& rr, float strokeW = 1.5f, float opacity = 1.f);
    void Txt(const std::wstring& s, const D2D1_RECT_F& rc, IDWriteTextFormat* f,
             D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    void Ico(const wchar_t* glyph, const D2D1_RECT_F& rc, IDWriteTextFormat* f, D2D1_COLOR_F col);
    float TextW(const std::wstring& s, IDWriteTextFormat* f);
    void AddHot(const D2D1_RECT_F& rc, int id);
    float Hov(int id) const;
    float Tog(int id, bool state);
    void DrawSegmented(const D2D1_RECT_F& rc, const std::vector<std::pair<std::wstring, int>>& items, int selId);
    float DrawChip(float x, float y, const wchar_t* icon, D2D1_COLOR_F iconCol, bool spinner,
                   const std::wstring& bold, const std::wstring& text, int hotId, bool alignRight);

    // Input & Events
    int  HitTestHot(float x, float y) const;
    void OnMouseMove(float x, float y, WPARAM keys);
    void OnLButtonDown(float x, float y, bool dblClick);
    void OnLButtonUp(float x, float y);
    void OnRButtonUp(float x, float y);
    void OnMouseWheel(float x, float y, int delta, WPARAM keys);
    void OnKeyDown(WPARAM vk, LPARAM lParam);
    void OnDropFiles(HDROP drop);
    void OnTimerTick();
    void HandleHotClick(int id);
    void Toast(const std::wstring& msg, int kind = 0);
    void EnsureThumbnailHandlerIfAssociated();
    bool RegisterShellAssociation(bool openDefaultApps);
    void UnregisterShellAssociation();
    bool SaveScreenshotBmp(const std::wstring& path);
    void SaveWindowPlacement();

    // Window & OS state
    HINSTANCE  hi_ = nullptr;
    HWND       hwnd_ = nullptr;
    HICON      iconBig_ = nullptr;
    HICON      iconSmall_ = nullptr;
    float      dpi_ = 96.f;
    bool       fullscreen_ = false;
    WINDOWPLACEMENT preFsPlacement_{sizeof(WINDOWPLACEMENT)};
    DWORD      preFsStyle_ = 0;

    // Settings & Engines
    Settings       settings_;
    TempThumbCache thumbCache_;
    FolderScanner  scanner_;
    ThumbEngine    thumbEngine_;
    PreloadEngine  preloadEngine_;

    // 複数独立ビューア／スライドショーウィンドウ
    std::vector<std::unique_ptr<ViewerWindow>> viewers_;
    int                                        nextViewerIndex_ = 1;

    // Direct3D11 / Direct2D 1.3 / DirectWrite
    ComPtr<ID3D11Device>        d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dCtx_;
    ComPtr<IDXGISwapChain1>     swapChain_;
    ComPtr<ID2D1Factory6>       d2dFactory_;
    ComPtr<ID2D1Device5>        d2dDevice_;
    ComPtr<ID2D1DeviceContext5> dc_;
    ComPtr<ID2D1Bitmap1>        targetBmp_;
    ComPtr<IDWriteFactory>      dw_;
    ComPtr<IWICImagingFactory>  wicFactory_;

    ComPtr<ID2D1SolidColorBrush>     brush_;
    ComPtr<ID2D1LinearGradientBrush> accent_;

    ComPtr<IDWriteTextFormat> fTitle_, fBody_, fBodyB_, fSmall_, fSmallB_, fTiny_, fBig_;
    ComPtr<IDWriteTextFormat> fIcon_, fIconS_, fIconXS_, fIconL_;

    // Active render pointers
    ID2D1DeviceContext5*            curDc_ = nullptr;
    ID2D1SolidColorBrush*           curBrush_ = nullptr;
    ID2D1LinearGradientBrush*       curAccent_ = nullptr;

    // App State
    ViewMode     mode_ = ViewMode::Catalog;
    bool         hasFirstPartialScan_ = false;
    std::wstring currentFolder_;
    std::vector<std::wstring> history_;
    int          historyPos_ = -1;

    uint64_t                   scanGen_ = 0;
    std::vector<ImageEntry>    allEntries_;
    std::vector<int>           visibleIndices_; // allEntries_ のインデックス配列
    std::vector<SubfolderCard> subfolders_;     // 画像が 0 枚のときにカタログ表示するサブフォルダ一覧
    int                        excludedCount_ = 0;
    int                        selectedVisIdx_ = -1;
    int                        selectedSubfolderIdx_ = -1;
    std::wstring            pendingSelectFile_;
    bool                    pendingOpenViewer_ = false;
    bool                    pendingStartSlideshow_ = false;

    // Folder Tree state
    std::vector<TreeNode> treeNodes_;
    float                 treeScroll_ = 0.f;
    float                 treeContentH_ = 0.f;

    // Catalog Grid state
    float gridScroll_ = 0.f;
    float gridTargetScroll_ = 0.f;

    // GPU thumbnail cache (UI thread only)
    struct GpuThumbEntry {
        ComPtr<ID2D1Bitmap1>          bmp;
        std::list<uint64_t>::iterator lruIt;
    };
    std::list<uint64_t>                         gpuThumbLru_;
    std::unordered_map<uint64_t, GpuThumbEntry> gpuThumbs_;
    std::unordered_map<uint64_t, ComPtr<ID2D1SvgDocument>> gpuThumbSvgs_;

    // Viewer state
    int                    viewerVisIdx_ = -1;
    int                    lastTravelDir_ = 1;
    uint64_t               viewerGen_ = 0;
    uint64_t               loadedViewerKey_ = 0;
    DecodedImagePtr        viewerImg_;
    ComPtr<ID2D1Bitmap1>   viewerBmp_;
    ComPtr<ID2D1SvgDocument> viewerSvg_;
    size_t                 gifFrameIdx_ = 0;
    double                 gifNextFrameAt_ = 0.0;

    float zoom_ = 1.0f;     // 1.0 = fit, >1.0 or customScale_ = manual zoom
    bool  customZoom_ = false;
    float panX_ = 0.f;
    float panY_ = 0.f;
    int   viewRotDeg_ = 0;  // 0, 90, 180, 270
    bool  viewFlipH_ = false;

    // Slideshow state
    bool         slideshowPlaying_ = false;
    double       slideshowNextAt_ = 0.0;
    std::mt19937 rng_{std::random_device{}()};

    // Viewer OSD auto-hide & rapid-flip debounce
    double lastOsdActivity_ = 0.0;
    float  osdAlpha_ = 1.f;
    double lastViewerFlipAt_ = -10.0;
    double pendingPreloadAt_ = 0.0;
    double viewerWaitSince_ = 0.0;

    // EXIF 詳細情報パネル
    bool        exifOpen_ = false;
    float       exifScroll_ = 0.f;
    float       exifContentH_ = 0.f;
    float       exifViewH_ = 0.f;
    D2D1_RECT_F exifPanelRc_{};
    ExifInfo    exifInfo_;

    // Settings drawer & animations
    bool        settingsOpen_ = false;
    float       settingsT_ = 0.f;
    float       settingsScroll_ = 0.f;
    float       settingsContentH_ = 0.f;
    float       settingsViewH_ = 0.f;
    D2D1_RECT_F settingsPanelRc_{};

    // Interaction / Mouse / Drag
    std::vector<HotRect>           hots_;
    bool                           hotClipOn_ = false;
    D2D1_RECT_F                    hotClip_{};
    int                            hoverId_ = 0;
    int                            pressedId_ = 0;
    std::unordered_map<int, float> hovAnim_;
    std::unordered_map<int, float> togAnim_;

    enum class DragKind { None, Splitter, ThumbSlider, GridScroll, TreeScroll, ViewerPan, ViewerWinPending };
    DragKind dragKind_ = DragKind::None;
    float    dragStartX_ = 0.f;
    float    dragStartY_ = 0.f;
    float    dragOrigVal_ = 0.f;
    float    dragOrigVal2_ = 0.f;
    D2D1_RECT_F thumbSliderRc_{};
    D2D1_RECT_F gridScrollTrackRc_{};
    D2D1_RECT_F treeScrollTrackRc_{};
    bool        viewerClickToggleOsd_ = false;
    bool        viewerOsdVisibleAtDown_ = false;
    bool        trackingMouseLeave_ = false;

    // 案C: タイトルバーのインラインパス入力ボックス
    D2D1_RECT_F pathEditRc_{};
    HWND        pathEditHwnd_ = nullptr;
    HFONT       pathEditFont_ = nullptr;
    HBRUSH      pathEditBrush_ = nullptr;
    WNDPROC     oldPathEditProc_ = nullptr;
    bool        pathEditActive_ = false;

    // Toast
    std::wstring toastMsg_;
    int          toastKind_ = 0; // 0: info, 1: ok, 2: warn
    double       toastAt_ = -10.0;

    // Timing
    double now_ = 0.0;
    double lastTick_ = 0.0;
    bool   needsRepaint_ = true;
};
