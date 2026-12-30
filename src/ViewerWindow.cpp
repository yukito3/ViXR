#include "ViewerWindow.h"
#include "ImageDecoder.h"
#include "resource.h"

#include <dwmapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace D2D1;

namespace {

constexpr const wchar_t* kMultiViewerClass = L"ViXR.MultiViewerWindow";

constexpr const wchar_t* IC_CLOSE       = L"\xE8BB";
constexpr const wchar_t* IC_SETTINGS    = L"\xE713";
constexpr const wchar_t* IC_FOLDER      = L"\xE8B7";
constexpr const wchar_t* IC_PLAY        = L"\xE768";
constexpr const wchar_t* IC_PAUSE       = L"\xE769";
constexpr const wchar_t* IC_CHEV_LEFT   = L"\xE76B";
constexpr const wchar_t* IC_CHEV_RIGHT  = L"\xE76C";
constexpr const wchar_t* IC_ROTATE      = L"\xE7AD";
constexpr const wchar_t* IC_FLIP        = L"\xE7A1";
constexpr const wchar_t* IC_FIT         = L"\xE740";
constexpr const wchar_t* IC_FULLSCREEN  = L"\xE740";
constexpr const wchar_t* IC_CHECK       = L"\xE73E";
constexpr const wchar_t* IC_WARNING     = L"\xE7BA";
constexpr const wchar_t* IC_INFO        = L"\xE946";
constexpr const wchar_t* IC_SKIP_BACK   = L"\xE892";
constexpr const wchar_t* IC_SKIP_FWD    = L"\xE893";
constexpr const wchar_t* IC_PIN         = L"\xE718";
constexpr const wchar_t* IC_NEW_WIN     = L"\xE78B";
constexpr const wchar_t* IC_SYNC        = L"\xE895";

enum VHot : int {
    VH_NONE = 0,
    VH_CLOSE,
    VH_SETTINGS,
    VH_FULLSCREEN,
    VH_PIN,
    VH_NEW_WIN,
    VH_SYNC_CATALOG,
    VH_EXIF,
    VH_EXIF_PANEL,
    VH_EXIF_COPY,
    VH_EXIF_CLOSE,
    VH_ROTATE,
    VH_FLIP,
    VH_FIT,
    VH_FOLDER_PREV,
    VH_FOLDER_NEXT,
    VH_PREV,
    VH_NEXT,
    VH_JUMP_PREV,
    VH_JUMP_NEXT,
    VH_PLAY,
};

inline D2D1_COLOR_F C(uint32_t rgb, float a = 1.f) { return ColorF(rgb, a); }
inline D2D1_RECT_F Inflate(const D2D1_RECT_F& r, float d) { return RectF(r.left - d, r.top - d, r.right + d, r.bottom + d); }
inline bool PtIn(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
inline float Clamp01(float v) { return std::clamp(v, 0.f, 1.f); }
inline float EaseOut(float t) { t = Clamp01(t); return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
inline float Approach(float v, float target, float step) {
    if (v < target) return std::min(target, v + step);
    if (v > target) return std::max(target, v - step);
    return v;
}

bool IsWindows11() {
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW v{sizeof(v)};
    return fn && fn(&v) == 0 && v.dwBuildNumber >= 22000;
}

} // namespace

bool ViewerWindow::RegisterWindowClass(HINSTANCE hi) {
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS | (IsWindows11() ? 0u : CS_DROPSHADOW);
    wc.lpfnWndProc = MultiViewerWndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hi, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                               LR_DEFAULTCOLOR));
    wc.lpszClassName = kMultiViewerClass;
    done = (RegisterClassExW(&wc) != 0);
    return done;
}

ViewerWindow::ViewerWindow(ViewerSharedResources res) : res_(std::move(res)) {}

ViewerWindow::~ViewerWindow() {
    scanner_.Cancel();
    preload_.Stop();
    DiscardSwapChain();
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
    if (iconBig_) { DestroyIcon(iconBig_); iconBig_ = nullptr; }
    if (iconSmall_) { DestroyIcon(iconSmall_); iconSmall_ = nullptr; }
}

bool ViewerWindow::Create(int winIndex,
                          const std::wstring& folder,
                          std::vector<ImageEntry> allEntries,
                          std::vector<int> visibleIndices,
                          int startVisIdx,
                          bool startSlideshow,
                          int cascadeIndex,
                          bool startCatalogSync) {
    winIndex_ = winIndex;
    topMost_ = res_.settings->viewerTopMost;
    catalogSync_ = startCatalogSync;

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = std::max(480, res_.settings->viewerWinW);
    int h = std::max(360, res_.settings->viewerWinH);
    int x = res_.settings->viewerWinX;
    int y = res_.settings->viewerWinY;

    if (x == CW_USEDEFAULT || y == CW_USEDEFAULT) {
        w = std::min<int>(w, wa.right - wa.left);
        h = std::min<int>(h, wa.bottom - wa.top);
        x = wa.left + ((wa.right - wa.left) - w) / 2;
        y = wa.top + ((wa.bottom - wa.top) - h) / 2;
    }

    // 複数ウィンドウ時は重なって見失わないよう少しずつカスケード配置
    if (cascadeIndex > 0) {
        const int step = (cascadeIndex % 8);
        x += step * 42;
        y += step * 34;
    }

    RECT cand{x, y, x + w, y + h};
    HMONITOR mon = MonitorFromRect(&cand, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        w = std::clamp(w, 480, std::max<int>(480, mi.rcWork.right - mi.rcWork.left));
        h = std::clamp(h, 360, std::max<int>(360, mi.rcWork.bottom - mi.rcWork.top));
        if (x + w > mi.rcWork.right) x = mi.rcWork.left + ((cascadeIndex % 5) * 32);
        if (y + h > mi.rcWork.bottom) y = mi.rcWork.top + ((cascadeIndex % 5) * 28);
        x = std::clamp(x, static_cast<int>(mi.rcWork.left), std::max<int>(mi.rcWork.left, mi.rcWork.right - w));
        y = std::clamp(y, static_cast<int>(mi.rcWork.top), std::max<int>(mi.rcWork.top, mi.rcWork.bottom - h));
    }

    hwnd_ = CreateWindowExW(
        topMost_ ? WS_EX_TOPMOST : 0,
        kMultiViewerClass, L"ViXR Slide",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, w, h, nullptr, nullptr, res_.hInst, this);
    if (!hwnd_) return false;

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    if (dpi_ <= 0.f) dpi_ = 96.f;
    ApplyWindowIcons();
    UpdateDwmAttributes();
    DragAcceptFiles(hwnd_, TRUE);

    if (!CreateSwapChainResources()) return false;

    // 各ウィンドウ独立の先読みエンジン（160MB 予算・軽量並列）
    preload_.Start(hwnd_, 160ULL * 1024ULL * 1024ULL);

    now_ = NowSec();
    lastOsdActivity_ = -10.0;
    osdAlpha_ = 0.f;

    folder_ = NormalizeDirPath(folder);
    allEntries_ = std::move(allEntries);
    visibleIndices_ = std::move(visibleIndices);

    const bool maximize = (cascadeIndex == 0 && res_.settings->viewerWinMaximized);
    ShowWindow(hwnd_, maximize ? SW_SHOWMAXIMIZED : SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);

    if (!visibleIndices_.empty()) {
        ShowIndex(std::clamp(startVisIdx, 0, static_cast<int>(visibleIndices_.size()) - 1), 1, false);
        if (startSlideshow) StartSlideshow();
    } else if (!folder_.empty()) {
        if (startSlideshow) {
            slideshowPlaying_ = true;
            slideshowNextAt_ = NowSec() + res_.settings->slideshowIntervalSec;
        }
        OpenFolderInternal(folder_, L"", startSlideshow);
    }

    UpdateTitle();
    Paint();
    return true;
}

void ViewerWindow::SetImageList(const std::wstring& folder,
                                std::vector<ImageEntry> allEntries,
                                std::vector<int> visibleIndices,
                                int startVisIdx,
                                bool keepCurrentIfSame) {
    if (closed_) return;
    std::wstring prevPath;
    if (keepCurrentIfSame && curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        prevPath = ToLowerW(allEntries_[visibleIndices_[curIdx_]].path);
    }
    folder_ = NormalizeDirPath(folder);
    allEntries_ = std::move(allEntries);
    visibleIndices_ = std::move(visibleIndices);

    int target = visibleIndices_.empty() ? -1 : std::clamp(startVisIdx, 0, static_cast<int>(visibleIndices_.size()) - 1);
    if (!prevPath.empty()) {
        for (int vi = 0; vi < static_cast<int>(visibleIndices_.size()); ++vi) {
            if (ToLowerW(allEntries_[visibleIndices_[vi]].path) == prevPath) {
                target = vi;
                break;
            }
        }
    }
    if (target >= 0) {
        if (keepCurrentIfSame && target == curIdx_ && (viewerBmp_ || viewerSvg_)) {
            UpdateTitle();
            if (pendingPreloadAt_ == 0.0) RequestPreloadAround(curIdx_, lastTravelDir_);
            needsRepaint_ = true;
        } else {
            ShowIndex(target, 1, false);
        }
    } else {
        curIdx_ = -1;
        viewerBmp_.Reset();
        viewerSvg_.Reset();
        viewerImg_.reset();
        loadedKey_ = 0;
        UpdateTitle();
        needsRepaint_ = true;
    }
}

void ViewerWindow::FocusWindow() {
    if (!hwnd_ || closed_) return;
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
}

void ViewerWindow::CloseWindow() {
    if (closed_) return;
    SaveGeometryIfPrimary();
    closed_ = true;
    scanner_.Cancel();
    preload_.Stop();
    DiscardSwapChain();
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
    if (res_.onClosed) res_.onClosed(this);
}

void ViewerWindow::SaveGeometryIfPrimary() {
    if (!hwnd_ || !res_.settings || winIndex_ != 1) return;
    if (fullscreen_) {
        res_.settings->viewerWinMaximized = false;
        const RECT& r = preFsPlacement_.rcNormalPosition;
        res_.settings->viewerWinX = r.left;
        res_.settings->viewerWinY = r.top;
        res_.settings->viewerWinW = r.right - r.left;
        res_.settings->viewerWinH = r.bottom - r.top;
    } else {
        WINDOWPLACEMENT wp{sizeof(wp)};
        if (GetWindowPlacement(hwnd_, &wp)) {
            res_.settings->viewerWinMaximized = (wp.showCmd == SW_SHOWMAXIMIZED);
            res_.settings->viewerWinX = wp.rcNormalPosition.left;
            res_.settings->viewerWinY = wp.rcNormalPosition.top;
            res_.settings->viewerWinW = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
            res_.settings->viewerWinH = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
        }
    }
}

void ViewerWindow::RefreshAfterSettingsChange() {
    if (closed_) return;
    std::wstring prevPath;
    if (curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        prevPath = ToLowerW(allEntries_[visibleIndices_[curIdx_]].path);
    }
    int dummyExcl = 0;
    FolderNav::FilterAndSort(allEntries_, *res_.settings, visibleIndices_, dummyExcl);
    int target = visibleIndices_.empty() ? -1 : 0;
    if (!prevPath.empty()) {
        for (int vi = 0; vi < static_cast<int>(visibleIndices_.size()); ++vi) {
            if (ToLowerW(allEntries_[visibleIndices_[vi]].path) == prevPath) {
                target = vi;
                break;
            }
        }
    }
    if (target >= 0) {
        curIdx_ = target;
        UpdateTitle();
        if (pendingPreloadAt_ == 0.0) RequestPreloadAround(curIdx_, lastTravelDir_);
    } else {
        curIdx_ = -1;
        viewerBmp_.Reset();
        viewerSvg_.Reset();
    }
    needsRepaint_ = true;
}

// ---------------------------------------------------------------------------
// Direct2D SwapChain & Window Chrome
// ---------------------------------------------------------------------------

bool ViewerWindow::CreateSwapChainResources() {
    DiscardSwapChain();
    if (!hwnd_ || !res_.d3dDevice || !res_.d2dDevice) return false;

    ComPtr<IDXGIDevice> dxgiDev;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(res_.d3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDev))) ||
        FAILED(dxgiDev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) {
        return false;
    }
    if (FAILED(res_.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = std::max<UINT>(1, rc.right - rc.left);
    desc.Height = std::max<UINT>(1, rc.bottom - rc.top);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    HRESULT hr = dxgiFactory->CreateSwapChainForHwnd(res_.d3dDevice, hwnd_, &desc, nullptr, nullptr, &swapChain_);
    if (FAILED(hr)) {
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = dxgiFactory->CreateSwapChainForHwnd(res_.d3dDevice, hwnd_, &desc, nullptr, nullptr, &swapChain_);
    }
    if (FAILED(hr) || !swapChain_) return false;
    dxgiFactory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);

    ComPtr<IDXGISurface> backBuf;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) return false;

    D2D1_BITMAP_PROPERTIES1 bp = BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi_, dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(backBuf.Get(), &bp, &targetBmp_))) return false;
    dc_->SetTarget(targetBmp_.Get());
    dc_->SetDpi(dpi_, dpi_);

    dc_->CreateSolidColorBrush(ColorF(0), &brush_);
    const D2D1_GRADIENT_STOP stops[2] = {
        {0.f, ColorF(Theme::kAccent1)},
        {1.f, ColorF(Theme::kAccent2)}
    };
    ComPtr<ID2D1GradientStopCollection> sc;
    dc_->CreateGradientStopCollection(stops, 2, &sc);
    if (sc) {
        dc_->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(0, 0), Point2F(1, 0)), sc.Get(), &accent_);
    }

    if (viewerImg_) {
        if (viewerImg_->isSvg) LoadSvg(viewerImg_->svgBytes, viewerImg_->width, viewerImg_->height);
        else if (!viewerImg_->frames.empty()) UploadFrame(viewerImg_->frames[std::min(gifFrameIdx_, viewerImg_->frames.size() - 1)]);
    }
    needsRepaint_ = true;
    return true;
}

void ViewerWindow::DiscardSwapChain() {
    viewerBmp_.Reset();
    viewerSvg_.Reset();
    placeholderBmp_.Reset();
    placeholderKey_ = 0;
    targetBmp_.Reset();
    accent_.Reset();
    brush_.Reset();
    dc_.Reset();
    swapChain_.Reset();
}

void ViewerWindow::RecreateSwapChain(ID3D11Device* d3dDevice, ID3D11DeviceContext* d3dCtx, ID2D1Device5* d2dDevice) {
    res_.d3dDevice = d3dDevice;
    res_.d3dCtx = d3dCtx;
    res_.d2dDevice = d2dDevice;
    if (!closed_ && hwnd_) CreateSwapChainResources();
}

void ViewerWindow::ApplyWindowIcons() {
    if (!hwnd_) return;
    const UINT d = static_cast<UINT>(dpi_);
    HICON big = static_cast<HICON>(LoadImageW(res_.hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                              GetSystemMetricsForDpi(SM_CXICON, d),
                                              GetSystemMetricsForDpi(SM_CYICON, d), 0));
    HICON sm = static_cast<HICON>(LoadImageW(res_.hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                             GetSystemMetricsForDpi(SM_CXSMICON, d),
                                             GetSystemMetricsForDpi(SM_CYSMICON, d), 0));
    if (big) {
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
        if (iconBig_) DestroyIcon(iconBig_);
        iconBig_ = big;
    }
    if (sm) {
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(sm));
        if (iconSmall_) DestroyIcon(iconSmall_);
        iconSmall_ = sm;
    }
}

void ViewerWindow::UpdateDwmAttributes() {
    if (!hwnd_) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = (fullscreen_ || IsZoomed(hwnd_)) ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    COLORREF border = RGB(0x2C, 0x31, 0x40);
    DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

void ViewerWindow::UpdateTitle() {
    if (!hwnd_) return;
    std::wstring prefix = L"#" + std::to_wstring(winIndex_) + L" ";
    if (curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        const ImageEntry& e = allEntries_[visibleIndices_[curIdx_]];
        std::wstring t = prefix + e.name + L" (" + std::to_wstring(curIdx_ + 1) + L"/" +
                         std::to_wstring(visibleIndices_.size()) + L") - ViXR";
        SetWindowTextW(hwnd_, t.c_str());
    } else {
        SetWindowTextW(hwnd_, (prefix + FileNamePart(folder_) + L" - ViXR").c_str());
    }
}

// ---------------------------------------------------------------------------
// 独立フォルダ移動・プログレッシブスキャン
// ---------------------------------------------------------------------------

void ViewerWindow::OpenFolderInternal(const std::wstring& dir, const std::wstring& selectFile, bool keepSlideshow) {
    if (!IsDirectoryPath(dir)) return;
    folder_ = NormalizeDirPath(dir);
    pendingSelectFile_ = selectFile;
    if (!keepSlideshow) slideshowPlaying_ = false;
    ++scanGen_;
    hasFirstPartialScan_ = false;
    preload_.Clear();
    allEntries_.clear();
    visibleIndices_.clear();
    curIdx_ = -1;
    viewerBmp_.Reset();
    viewerSvg_.Reset();
    placeholderBmp_.Reset();
    placeholderKey_ = 0;
    viewerImg_.reset();
    loadedKey_ = 0;

    const bool needDims =
        (res_.settings->filterEnabled && (res_.settings->minWidth > 0 || res_.settings->minHeight > 0)) ||
        (res_.settings->sortField == SortField::Resolution);
    scanner_.Start(hwnd_, folder_, *res_.settings, needDims, scanGen_);
    UpdateTitle();
    if (exifOpen_) RefreshExifIfNeeded();
    needsRepaint_ = true;
}

void ViewerWindow::OnScanUpdate(bool isDone) {
    ScanResult res;
    if (!scanner_.TakeResult(res)) return;
    if (res.cancelled || res.generation != scanGen_) return;

    const bool firstArrival = !hasFirstPartialScan_;
    hasFirstPartialScan_ = true;

    std::wstring keepPath;
    if (!firstArrival && curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        keepPath = ToLowerW(allEntries_[visibleIndices_[curIdx_]].path);
    }

    allEntries_ = std::move(res.allEntries);
    int dummyExcl = 0;
    FolderNav::FilterAndSort(allEntries_, *res_.settings, visibleIndices_, dummyExcl);

    int target = visibleIndices_.empty() ? -1 : 0;
    const std::wstring want = !pendingSelectFile_.empty() ? ToLowerW(NormalizeDirPath(pendingSelectFile_)) : keepPath;
    if (!want.empty()) {
        for (int vi = 0; vi < static_cast<int>(visibleIndices_.size()); ++vi) {
            if (ToLowerW(NormalizeDirPath(allEntries_[visibleIndices_[vi]].path)) == want) {
                target = vi;
                break;
            }
        }
    }

    if (target >= 0) {
        if (firstArrival || curIdx_ < 0) {
            if (!pendingSelectFile_.empty() && want == ToLowerW(NormalizeDirPath(allEntries_[visibleIndices_[target]].path))) {
                pendingSelectFile_.clear();
            }
            ShowIndex(target, 1, false);
            if (firstArrival && slideshowPlaying_) {
                Toast(L"スライドショー再生開始", 0);
            }
        } else {
            curIdx_ = target;
            UpdateTitle();
            if (pendingPreloadAt_ == 0.0) RequestPreloadAround(curIdx_, lastTravelDir_);
            needsRepaint_ = true;
        }
    } else if (isDone) {
        pendingSelectFile_.clear();
        slideshowPlaying_ = false;
        Toast(L"このフォルダに表示できる画像がありません", 2);
        needsRepaint_ = true;
    }
}

void ViewerWindow::MoveFolder(int delta) {
    if (folder_.empty()) return;
    const std::wstring nextDir = FolderNav::FindNextImageFolder(folder_, delta, *res_.settings);
    if (nextDir.empty()) {
        Toast(delta > 0 ? L"これ以上先の画像フォルダはありません" : L"これ以上前の画像フォルダはありません", 0);
        return;
    }
    Toast((delta > 0 ? L"次のフォルダ: " : L"前のフォルダ: ") + FileNamePart(nextDir), 0);
    OpenFolderInternal(nextDir, L"", slideshowPlaying_);
}

// ---------------------------------------------------------------------------
// ナビゲーション・先読み・表示
// ---------------------------------------------------------------------------

void ViewerWindow::ResetTransform() {
    zoom_ = 1.f;
    customZoom_ = false;
    panX_ = panY_ = 0.f;
    rotDeg_ = 0;
    flipH_ = false;
}

void ViewerWindow::ShowIndex(int visIdx, int travelDir, bool isRapidRepeat) {
    if (visibleIndices_.empty() || closed_) return;
    const int n = static_cast<int>(visibleIndices_.size());
    visIdx = std::clamp(visIdx, 0, n - 1);
    curIdx_ = visIdx;
    lastTravelDir_ = (travelDir >= 0) ? 1 : -1;
    ++viewerGen_;
    ResetTransform();
    gifFrameIdx_ = 0;
    gifNextFrameAt_ = 0.0;
    now_ = NowSec();
    waitSince_ = now_;
    if (slideshowPlaying_) slideshowNextAt_ = now_ + res_.settings->slideshowIntervalSec;

    UpdateTitle();

    const ImageEntry& curE = allEntries_[visibleIndices_[curIdx_]];
    if (catalogSync_) {
        PushCatalogSync(false);
    }

    const bool rapid = isRapidRepeat || (now_ - lastFlipAt_ < 0.11);
    lastFlipAt_ = now_;

    if (rapid) {
        if (res_.onRapidActivity) res_.onRapidActivity(true);
        SyncCurrentImage();
        pendingPreloadAt_ = now_ + 0.065;
        if (!viewerBmp_ && !viewerSvg_ && preload_.ActiveDecodeCount() == 0) {
            preload_.UpdateTargets(viewerGen_, {PreloadTarget{curE.cacheKey, curE.path, 0}});
        } else {
            preload_.CancelQueued(viewerGen_, curE.cacheKey);
        }
    } else {
        pendingPreloadAt_ = 0.0;
        RequestPreloadAround(curIdx_, lastTravelDir_);
        SyncCurrentImage();
    }
    needsRepaint_ = true;
}

void ViewerWindow::Step(int delta, bool isRapidRepeat) {
    if (visibleIndices_.empty()) return;
    const int n = static_cast<int>(visibleIndices_.size());
    int next = curIdx_ + delta;
    if (next < 0) {
        if (res_.settings->slideshowLoop) next = n - 1;
        else { next = 0; Toast(L"先頭の画像です", 0); }
    } else if (next >= n) {
        if (res_.settings->slideshowLoop) next = 0;
        else { next = n - 1; Toast(L"末尾の画像です", 0); }
    }
    ShowIndex(next, delta >= 0 ? 1 : -1, isRapidRepeat);
}

void ViewerWindow::Jump(int dir, bool isRapidRepeat) {
    if (visibleIndices_.empty()) return;
    const int step = std::max(1, res_.settings->jumpStep);
    const int n = static_cast<int>(visibleIndices_.size());
    int next = std::clamp(curIdx_ + (dir >= 0 ? step : -step), 0, n - 1);
    ShowIndex(next, dir >= 0 ? 1 : -1, isRapidRepeat);
}

void ViewerWindow::StartSlideshow() {
    if (visibleIndices_.empty()) return;
    slideshowPlaying_ = true;
    slideshowNextAt_ = NowSec() + res_.settings->slideshowIntervalSec;
    Toast(L"スライドショー再生開始", 0);
    needsRepaint_ = true;
}

void ViewerWindow::ToggleSlideshow() {
    if (visibleIndices_.empty()) return;
    slideshowPlaying_ = !slideshowPlaying_;
    slideshowNextAt_ = now_ + res_.settings->slideshowIntervalSec;
    Toast(slideshowPlaying_ ? L"スライドショー再生開始" : L"スライドショー一時停止", 0);
    needsRepaint_ = true;
}

void ViewerWindow::ToggleFullscreen() {
    if (!hwnd_) return;
    if (!fullscreen_) {
        preFsStyle_ = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
        GetWindowPlacement(hwnd_, &preFsPlacement_);
        HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        fullscreen_ = true;
        SetWindowLongPtrW(hwnd_, GWL_STYLE, (preFsStyle_ & ~WS_THICKFRAME) | WS_POPUP);
        SetWindowPos(hwnd_, topMost_ ? HWND_TOPMOST : HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        fullscreen_ = false;
        SetWindowLongPtrW(hwnd_, GWL_STYLE, preFsStyle_);
        SetWindowPlacement(hwnd_, &preFsPlacement_);
        SetWindowPos(hwnd_, topMost_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    UpdateDwmAttributes();
    needsRepaint_ = true;
}

void ViewerWindow::ToggleTopMost() {
    topMost_ = !topMost_;
    if (winIndex_ == 1) {
        res_.settings->viewerTopMost = topMost_;
        res_.settings->Save();
    }
    if (hwnd_) {
        SetWindowPos(hwnd_, topMost_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    Toast(topMost_ ? L"このウィンドウを常に手前に固定" : L"最前面固定を解除", 0);
    needsRepaint_ = true;
}

void ViewerWindow::RequestPreloadAround(int centerIdx, int travelDir) {
    if (visibleIndices_.empty()) return;
    const int n = static_cast<int>(visibleIndices_.size());
    const int d = (travelDir >= 0) ? 1 : -1;
    const int j = std::max(1, res_.settings->jumpStep);
    const int offsets[] = {0, d, -d, 2 * d, j * d, -j * d, 3 * d};
    std::vector<PreloadTarget> targets;
    std::vector<int> seen;
    int prio = 0;
    for (int off : offsets) {
        int idx = centerIdx + off;
        if (idx < 0 || idx >= n) {
            if (res_.settings->slideshowLoop && std::abs(off) <= 2) idx = ((idx % n) + n) % n;
            else continue;
        }
        if (std::find(seen.begin(), seen.end(), idx) != seen.end()) continue;
        seen.push_back(idx);
        const ImageEntry& e = allEntries_[visibleIndices_[idx]];
        targets.push_back(PreloadTarget{e.cacheKey, e.path, prio++});
    }
    preload_.UpdateTargets(viewerGen_, targets);
}

bool ViewerWindow::UploadFrame(const DecodedBitmap& bmp) {
    if (!dc_ || bmp.width <= 0 || bmp.height <= 0 || bmp.pixels.empty()) return false;
    const D2D1_SIZE_U sz = SizeU(static_cast<UINT32>(bmp.width), static_cast<UINT32>(bmp.height));
    if (viewerBmp_) {
        const auto cur = viewerBmp_->GetPixelSize();
        if (cur.width != sz.width || cur.height != sz.height) viewerBmp_.Reset();
    }
    HRESULT hr = S_OK;
    if (viewerBmp_) {
        hr = viewerBmp_->CopyFromMemory(nullptr, bmp.pixels.data(), sz.width * 4);
    } else {
        D2D1_BITMAP_PROPERTIES1 bp = BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        hr = dc_->CreateBitmap(sz, bmp.pixels.data(), sz.width * 4, &bp, &viewerBmp_);
    }
    return SUCCEEDED(hr) && viewerBmp_ != nullptr;
}

bool ViewerWindow::LoadSvg(const std::vector<uint8_t>& bytes, int w, int h) {
    viewerSvg_.Reset();
    if (!dc_ || bytes.empty()) return false;
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (!st) return false;
    HRESULT hr = dc_->CreateSvgDocument(st.Get(), SizeF(static_cast<float>(std::max(1, w)), static_cast<float>(std::max(1, h))), &viewerSvg_);
    return SUCCEEDED(hr) && viewerSvg_ != nullptr;
}

void ViewerWindow::SyncCurrentImage() {
    if (curIdx_ < 0 || curIdx_ >= static_cast<int>(visibleIndices_.size())) return;
    ImageEntry& e = allEntries_[visibleIndices_[curIdx_]];
    if (loadedKey_ == e.cacheKey && (viewerBmp_ || viewerSvg_ || (viewerImg_ && viewerImg_->failed))) return;

    DecodedImagePtr img = preload_.Get(e.cacheKey);
    if (!img) {
        if (loadedKey_ != e.cacheKey) {
            viewerBmp_.Reset();
            viewerSvg_.Reset();
            viewerImg_.reset();
        }
        return;
    }

    loadedKey_ = e.cacheKey;
    viewerImg_ = img;
    viewerBmp_.Reset();
    viewerSvg_.Reset();

    if (!img->failed) {
        if (img->width > 0 && img->height > 0 && !e.dimsKnown) {
            e.width = img->width;
            e.height = img->height;
            e.dimsKnown = true;
        }
        if (img->isSvg) {
            if (!LoadSvg(img->svgBytes, img->width, img->height)) {
                img->failed = true;
                img->error = L"SVG の描画リソース生成に失敗しました";
            }
        } else if (!img->frames.empty()) {
            gifFrameIdx_ = 0;
            if (!UploadFrame(img->frames[0])) {
                img->failed = true;
                img->error = L"画像の GPU 転送に失敗しました";
            } else if (img->frames.size() > 1) {
                gifNextFrameAt_ = now_ + std::max(20, img->frames[0].delayMs) / 1000.0;
            }
        }
    }
    needsRepaint_ = true;
}

// ---------------------------------------------------------------------------
// 16ms Tick 更新
// ---------------------------------------------------------------------------

void ViewerWindow::Tick(double now, float dt) {
    if (closed_ || !hwnd_ || !IsWindowVisible(hwnd_)) return;
    now_ = now;
    bool dirty = needsRepaint_;

    const float hovStep = dt * 9.f;
    for (auto it = hovAnim_.begin(); it != hovAnim_.end();) {
        const float tgt = (it->first == hoverId_) ? 1.f : 0.f;
        it->second = Approach(it->second, tgt, hovStep);
        if (it->second <= 0.001f && tgt == 0.f) it = hovAnim_.erase(it);
        else { if (std::fabs(it->second - tgt) > 0.001f) dirty = true; ++it; }
    }
    if (hoverId_ != VH_NONE && hovAnim_.find(hoverId_) == hovAnim_.end()) {
        hovAnim_[hoverId_] = 0.01f;
        dirty = true;
    }

    if (pendingPreloadAt_ > 0.0 && now_ >= pendingPreloadAt_ &&
        curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        pendingPreloadAt_ = 0.0;
        if (res_.onRapidActivity) res_.onRapidActivity(false);
        RequestPreloadAround(curIdx_, lastTravelDir_);
        SyncCurrentImage();
        dirty = true;
    }

    if (!viewerBmp_ && !viewerSvg_ && !(viewerImg_ && viewerImg_->failed) &&
        curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        const ImageEntry& curE = allEntries_[visibleIndices_[curIdx_]];
        if (pendingPreloadAt_ == 0.0 && !preload_.IsTracked(curE.cacheKey)) {
            RequestPreloadAround(curIdx_, lastTravelDir_);
        }
        SyncCurrentImage();
        dirty = true;
    }

    const bool keepOsd = (hoverId_ != VH_NONE) || (now_ - lastOsdActivity_ < 2.8);
    const float tgtOsd = keepOsd ? 1.f : 0.f;
    if (std::fabs(osdAlpha_ - tgtOsd) > 0.005f) {
        osdAlpha_ = Approach(osdAlpha_, tgtOsd, dt * (keepOsd ? 7.f : 2.5f));
        dirty = true;
    }

    if (viewerImg_ && !viewerImg_->isSvg && viewerImg_->frames.size() > 1 && now_ >= gifNextFrameAt_) {
        gifFrameIdx_ = (gifFrameIdx_ + 1) % viewerImg_->frames.size();
        UploadFrame(viewerImg_->frames[gifFrameIdx_]);
        gifNextFrameAt_ = now_ + std::max(20, viewerImg_->frames[gifFrameIdx_].delayMs) / 1000.0;
        dirty = true;
    }

    if (slideshowPlaying_ && !visibleIndices_.empty() && now_ >= slideshowNextAt_) {
        const int n = static_cast<int>(visibleIndices_.size());
        if (res_.settings->slideshowShuffle && n > 1) {
            std::uniform_int_distribution<int> dist(0, n - 1);
            int pick = dist(rng_);
            if (pick == curIdx_) pick = (pick + 1) % n;
            ShowIndex(pick, 1, false);
        } else {
            if (!res_.settings->slideshowLoop && curIdx_ + 1 >= n) {
                slideshowPlaying_ = false;
                Toast(L"スライドショーが終了しました", 0);
            } else {
                Step(+1, false);
            }
        }
        dirty = true;
    }

    if (scanner_.Running() || (now_ - toastAt_ < 2.8)) dirty = true;

    if (dirty) {
        needsRepaint_ = false;
        Paint();
    }
}

// ---------------------------------------------------------------------------
// 簡易ファイル操作＆右クリックメニュー
// ---------------------------------------------------------------------------

void ViewerWindow::DeleteCurrent() {
    if (curIdx_ < 0 || curIdx_ >= static_cast<int>(visibleIndices_.size())) return;
    const int entryIdx = visibleIndices_[curIdx_];
    const ImageEntry entry = allEntries_[entryIdx];

    if (res_.settings->confirmDelete) {
        std::wstring msg = L"以下のファイルをゴミ箱へ移動しますか？\n\n" + entry.name;
        if (MessageBoxW(hwnd_, msg.c_str(), L"削除の確認", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    }

    std::wstring dblNull = entry.path;
    dblNull.push_back(L'\0');
    dblNull.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.hwnd = hwnd_;
    op.wFunc = FO_DELETE;
    op.pFrom = dblNull.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
    if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) {
        Toast(L"削除できませんでした", 2);
        return;
    }

    preload_.Invalidate(entry.cacheKey);
    allEntries_.erase(allEntries_.begin() + entryIdx);
    int dummyExcl = 0;
    FolderNav::FilterAndSort(allEntries_, *res_.settings, visibleIndices_, dummyExcl);
    if (visibleIndices_.empty()) {
        curIdx_ = -1;
        viewerBmp_.Reset();
        viewerSvg_.Reset();
        Toast(L"ゴミ箱へ移動しました（フォルダ内に画像がありません）", 1);
    } else {
        ShowIndex(std::clamp(curIdx_, 0, static_cast<int>(visibleIndices_.size()) - 1), 1, false);
        Toast(L"ゴミ箱へ移動しました: " + entry.name, 1);
    }
    needsRepaint_ = true;
}

void ViewerWindow::CopyCurrentPath() {
    std::wstring text = (curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size()))
                            ? allEntries_[visibleIndices_[curIdx_]].path
                            : folder_;
    if (text.empty() || !OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(hMem)) {
            std::memcpy(p, text.c_str(), bytes);
            GlobalUnlock(hMem);
            if (!SetClipboardData(CF_UNICODETEXT, hMem)) GlobalFree(hMem);
        } else GlobalFree(hMem);
    }
    CloseClipboard();
    Toast(L"パスをコピーしました", 1);
}

void ViewerWindow::CopyCurrentImage() {
    if (curIdx_ < 0 || curIdx_ >= static_cast<int>(visibleIndices_.size())) return;
    const ImageEntry& e = allEntries_[visibleIndices_[curIdx_]];
    DecodedImagePtr img = preload_.Get(e.cacheKey);
    if (!img) {
        WicThreadContext wic;
        img = ImageDecoder::DecodeFullImage(wic.factory(), e.path, 8192);
    }
    if (!img || img->failed || img->frames.empty()) {
        CopyCurrentPath();
        return;
    }
    const DecodedBitmap& f = img->frames[0];
    const size_t totalBytes = sizeof(BITMAPINFOHEADER) + static_cast<size_t>(f.width) * f.height * 4;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, totalBytes);
    if (!hMem) return;
    auto* dst = static_cast<uint8_t*>(GlobalLock(hMem));
    if (!dst) { GlobalFree(hMem); return; }
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih);
    bih.biWidth = f.width;
    bih.biHeight = f.height;
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    std::memcpy(dst, &bih, sizeof(bih));
    uint8_t* outPx = dst + sizeof(bih);
    for (int y = 0; y < f.height; ++y) {
        const uint8_t* sr = f.pixels.data() + static_cast<size_t>(f.height - 1 - y) * f.width * 4;
        std::memcpy(outPx + static_cast<size_t>(y) * f.width * 4, sr, static_cast<size_t>(f.width) * 4);
    }
    GlobalUnlock(hMem);
    if (OpenClipboard(hwnd_)) {
        EmptyClipboard();
        if (!SetClipboardData(CF_DIB, hMem)) GlobalFree(hMem);
        CloseClipboard();
        Toast(L"画像をクリップボードにコピーしました", 1);
    } else GlobalFree(hMem);
}

void ViewerWindow::RevealCurrentInExplorer() {
    std::wstring path = (curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size()))
                            ? allEntries_[visibleIndices_[curIdx_]].path
                            : folder_;
    if (path.empty()) return;
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str());
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
    }
}

void ViewerWindow::PushCatalogSync(bool bringCatalogUp) {
    if (!res_.onSyncCatalog || folder_.empty()) return;
    std::wstring filePath;
    if (curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        filePath = allEntries_[visibleIndices_[curIdx_]].path;
    }
    res_.onSyncCatalog(folder_, filePath, hwnd_, bringCatalogUp);
}

void ViewerWindow::SetCatalogSync(bool enabled, bool silent) {
    if (catalogSync_ == enabled) return;
    catalogSync_ = enabled;
    if (catalogSync_) {
        if (res_.onCatalogSyncEnabled) res_.onCatalogSyncEnabled(this);
        PushCatalogSync(!silent);
        if (!silent) Toast(L"カタログ同期 ON（このウィンドウに連動）", 1);
    } else {
        if (!silent) Toast(L"カタログ同期を解除しました", 0);
    }
    needsRepaint_ = true;
}

void ViewerWindow::ToggleCatalogSync() {
    SetCatalogSync(!catalogSync_, false);
}

void ViewerWindow::RefreshExifIfNeeded() {
    if (curIdx_ < 0 || curIdx_ >= static_cast<int>(visibleIndices_.size())) {
        exifInfo_ = ExifInfo{};
        return;
    }
    const ImageEntry& e = allEntries_[visibleIndices_[curIdx_]];
    if (exifInfo_.cacheKey == e.cacheKey && exifInfo_.path == e.path) return;
    exifInfo_ = ImageDecoder::ReadExifInfo(res_.wicFactory, e);
    exifScroll_ = 0.f;
}

void ViewerWindow::CopyExifSummary() {
    RefreshExifIfNeeded();
    if (exifInfo_.summaryText.empty() || !OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    const size_t bytes = (exifInfo_.summaryText.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(h)) {
            std::memcpy(p, exifInfo_.summaryText.c_str(), bytes);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
        } else GlobalFree(h);
    }
    CloseClipboard();
    Toast(L"EXIF 情報をコピーしました", 1);
}

void ViewerWindow::SetExifOpen(bool open) {
    exifOpen_ = open;
    exifScroll_ = 0.f;
    if (exifOpen_) RefreshExifIfNeeded();
    needsRepaint_ = true;
    Paint();
}

void ViewerWindow::ShowContextMenu(POINT screenPt) {
    enum {
        CMD_PLAY = 1,
        CMD_NEW_WIN,
        CMD_SYNC_CATALOG,
        CMD_EXIF,
        CMD_PIN,
        CMD_FULLSCREEN,
        CMD_COPY_IMG,
        CMD_COPY_PATH,
        CMD_REVEAL,
        CMD_DELETE,
        CMD_CLOSE,
    };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_PLAY, slideshowPlaying_ ? L"スライドショーを一時停止\tSpace" : L"スライドショー再生\tSpace");
    AppendMenuW(m, MF_STRING, CMD_NEW_WIN, L"別のスライドショーウィンドウをもう1つ開く\tCtrl+N");
    AppendMenuW(m, MF_STRING | (catalogSync_ ? MF_CHECKED : 0), CMD_SYNC_CATALOG,
                catalogSync_ ? L"カタログ同期を解除\tS" : L"カタログ表示を同期\tS");
    AppendMenuW(m, MF_STRING | (exifOpen_ ? MF_CHECKED : 0), CMD_EXIF, L"EXIF / 詳細情報\tE");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (topMost_ ? MF_CHECKED : 0), CMD_PIN, L"常に手前に表示\tP");
    AppendMenuW(m, MF_STRING | (fullscreen_ ? MF_CHECKED : 0), CMD_FULLSCREEN, L"フルスクリーン\tF11");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_COPY_IMG, L"画像をコピー\tCtrl+C");
    AppendMenuW(m, MF_STRING, CMD_COPY_PATH, L"パスをコピー");
    AppendMenuW(m, MF_STRING, CMD_REVEAL, L"エクスプローラーで表示");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_DELETE, L"ゴミ箱へ移動\tDel");
    AppendMenuW(m, MF_STRING, CMD_CLOSE, L"このウィンドウを閉じる\tEsc");

    const UINT cmd = static_cast<UINT>(TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                      screenPt.x, screenPt.y, 0, hwnd_, nullptr));
    DestroyMenu(m);

    switch (cmd) {
    case CMD_PLAY:         ToggleSlideshow(); break;
    case CMD_NEW_WIN:      if (res_.onSpawnNewWindow) res_.onSpawnNewWindow(folder_, std::max(0, curIdx_), false); break;
    case CMD_SYNC_CATALOG: ToggleCatalogSync(); break;
    case CMD_EXIF:
        exifOpen_ = !exifOpen_;
        exifScroll_ = 0.f;
        if (exifOpen_) RefreshExifIfNeeded();
        needsRepaint_ = true;
        break;
    case CMD_PIN:          ToggleTopMost(); break;
    case CMD_FULLSCREEN:   ToggleFullscreen(); break;
    case CMD_COPY_IMG:     CopyCurrentImage(); break;
    case CMD_COPY_PATH:    CopyCurrentPath(); break;
    case CMD_REVEAL:       RevealCurrentInExplorer(); break;
    case CMD_DELETE:       DeleteCurrent(); break;
    case CMD_CLOSE:        CloseWindow(); break;
    }
}

// ---------------------------------------------------------------------------
// Direct2D 描画
// ---------------------------------------------------------------------------

ID2D1SolidColorBrush* ViewerWindow::B(D2D1_COLOR_F c) {
    brush_->SetColor(c);
    return brush_.Get();
}

void ViewerWindow::FillAccent(const D2D1_ROUNDED_RECT& rr, float opacity) {
    accent_->SetStartPoint(Point2F(rr.rect.left, rr.rect.top));
    accent_->SetEndPoint(Point2F(rr.rect.right, rr.rect.bottom));
    accent_->SetOpacity(opacity);
    dc_->FillRoundedRectangle(rr, accent_.Get());
}

void ViewerWindow::Txt(const std::wstring& s, const D2D1_RECT_F& rc, IDWriteTextFormat* f,
                       D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align) {
    if (!f || s.empty() || rc.right <= rc.left) return;
    f->SetTextAlignment(align);
    dc_->DrawText(s.c_str(), static_cast<UINT32>(s.size()), f, rc, B(col), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void ViewerWindow::Ico(const wchar_t* glyph, const D2D1_RECT_F& rc, IDWriteTextFormat* f, D2D1_COLOR_F col) {
    if (!f || !glyph) return;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    dc_->DrawText(glyph, static_cast<UINT32>(wcslen(glyph)), f, rc, B(col), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float ViewerWindow::TextW(const std::wstring& s, IDWriteTextFormat* f) {
    if (!f || s.empty()) return 0.f;
    ComPtr<IDWriteTextLayout> lay;
    if (FAILED(res_.dw->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f, 4096.f, 64.f, &lay))) return 0.f;
    DWRITE_TEXT_METRICS m{};
    lay->GetMetrics(&m);
    return std::ceil(m.widthIncludingTrailingWhitespace);
}

void ViewerWindow::AddHot(const D2D1_RECT_F& rc, int id) { hots_.push_back(HotRect{rc, id}); }

float ViewerWindow::Hov(int id) const {
    auto it = hovAnim_.find(id);
    float v = (it == hovAnim_.end()) ? 0.f : it->second;
    if (pressedId_ == id) v = 1.f;
    return v;
}

int ViewerWindow::HitTestHot(float x, float y) const {
    for (int i = static_cast<int>(hots_.size()) - 1; i >= 0; --i) {
        if (PtIn(hots_[i].rc, x, y)) return hots_[i].id;
    }
    return VH_NONE;
}

void ViewerWindow::Toast(const std::wstring& msg, int kind) {
    toastMsg_ = msg;
    toastKind_ = kind;
    toastAt_ = NowSec();
    needsRepaint_ = true;
}

void ViewerWindow::DrawSpinner(float cx, float cy, float r, D2D1_COLOR_F col) {
    const int n = 10;
    const float phase = static_cast<float>(std::fmod(now_ * 1.4, 1.0)) * n;
    for (int i = 0; i < n; ++i) {
        const float a = 6.2831853f * i / n;
        const float k = std::fmod(i - phase + n, static_cast<float>(n)) / n;
        D2D1_COLOR_F c = col;
        c.a *= 0.15f + 0.85f * k;
        dc_->FillEllipse(Ellipse(Point2F(cx + std::cos(a) * r, cy + std::sin(a) * r), r * 0.2f, r * 0.2f), B(c));
    }
}

void ViewerWindow::DrawCheckerboard(const D2D1_RECT_F& rc, float cellSize) {
    dc_->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_ALIASED);
    dc_->FillRectangle(rc, B(C(0x191C26)));
    const int nx = static_cast<int>(std::ceil((rc.right - rc.left) / cellSize));
    const int ny = static_cast<int>(std::ceil((rc.bottom - rc.top) / cellSize));
    auto* br = B(C(0x252A38));
    for (int iy = 0; iy < ny; ++iy) {
        for (int ix = (iy & 1); ix < nx; ix += 2) {
            dc_->FillRectangle(RectF(rc.left + ix * cellSize, rc.top + iy * cellSize,
                                     rc.left + (ix + 1) * cellSize, rc.top + (iy + 1) * cellSize), br);
        }
    }
    dc_->PopAxisAlignedClip();
}

float ViewerWindow::DrawChip(float x, float y, const wchar_t* icon, D2D1_COLOR_F iconCol,
                             const std::wstring& bold, const std::wstring& text, int hotId, bool alignRight,
                             bool accentBg) {
    const float h = 30.f, pad = 11.f;
    const bool lead = (icon != nullptr);
    const float bw = TextW(bold, res_.fSmallB);
    const float tw = TextW(text, res_.fSmall);
    const bool iconOnly = lead && bw <= 0.f && tw <= 0.f;
    const float w = iconOnly ? 32.f : (pad + (lead ? 20.f : 0.f) + bw + (bw > 0.f && tw > 0.f ? 7.f : 0.f) + tw + pad);
    const float left = alignRight ? (x - w) : x;
    const D2D1_RECT_F rc = RectF(left, y, left + w, y + h);
    const float hv = hotId ? Hov(hotId) : 0.f;
    const float a = osdAlpha_;

    if (accentBg) {
        dc_->FillRoundedRectangle(RoundedRect(rc, h / 2.f, h / 2.f), B(C(0x0A0C12, 0.82f * a)));
        FillAccent(RoundedRect(rc, h / 2.f, h / 2.f), (0.30f + 0.14f * hv) * a);
        dc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), h / 2.f, h / 2.f),
                                  B(C(Theme::kAccent2, (0.55f + 0.25f * hv) * a)), 1.2f);
    } else {
        dc_->FillRoundedRectangle(RoundedRect(rc, h / 2.f, h / 2.f), B(C(0x0A0C12, (0.76f + 0.14f * hv) * a)));
        dc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), h / 2.f, h / 2.f),
                                  B(C(0xFFFFFF, (0.11f + 0.12f * hv) * a)), 1.f);
    }

    if (iconOnly) {
        D2D1_COLOR_F ic = iconCol; ic.a *= a;
        Ico(icon, rc, res_.fIconS, ic);
    } else {
        float cx = left + pad;
        if (icon) {
            D2D1_COLOR_F ic = iconCol; ic.a *= a;
            Ico(icon, RectF(cx - 3.f, y, cx + 17.f, y + h), res_.fIconS, ic);
            cx += 20.f;
        }
        if (bw > 0.f) {
            Txt(bold, RectF(cx, y, cx + bw + 2.f, y + h), res_.fSmallB, C(Theme::kText, a));
            cx += bw + 7.f;
        }
        if (tw > 0.f) {
            Txt(text, RectF(cx, y, cx + tw + 2.f, y + h), res_.fSmall, C(0xC9CEDB, a));
        }
    }
    if (hotId && a > 0.2f) AddHot(rc, hotId);
    return alignRight ? (left - 6.f) : (rc.right + 6.f);
}

float ViewerWindow::ComputeStageWidth(float W) const {
    if (!exifOpen_ || W <= 520.f) return W;
    const float exifW = std::min(316.f, std::max(236.f, W * 0.28f));
    return std::max(200.f, W - exifW);
}

void ViewerWindow::Paint() {
    if (closed_ || !hwnd_) return;
    if (!dc_ || !swapChain_) {
        if (!CreateSwapChainResources()) return;
    }
    now_ = NowSec();
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float W = static_cast<float>(rc.right - rc.left) * 96.f / dpi_;
    const float H = static_cast<float>(rc.bottom - rc.top) * 96.f / dpi_;
    const float stageW = ComputeStageWidth(W);

    dc_->BeginDraw();
    dc_->SetTransform(Matrix3x2F::Identity());
    dc_->Clear(C(Theme::kStageBg));
    hots_.clear();

    dc_->PushAxisAlignedClip(RectF(0, 0, stageW, H), D2D1_ANTIALIAS_MODE_ALIASED);
    DrawImage(stageW, H);
    dc_->PopAxisAlignedClip();
    DrawOsd(stageW, H);
    DrawExifPanel(W, H, stageW);
    DrawToast(stageW, H);

    HRESULT hr = dc_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        CreateSwapChainResources();
        return;
    }
    swapChain_->Present(1, 0);
}

void ViewerWindow::DrawImage(float W, float H) {
    if (curIdx_ < 0 || curIdx_ >= static_cast<int>(visibleIndices_.size())) {
        if (scanner_.Running()) DrawSpinner(W * 0.5f, H * 0.5f, 15.f, C(Theme::kAccent2));
        return;
    }
    const ImageEntry& e = allEntries_[visibleIndices_[curIdx_]];

    if (viewerImg_ && viewerImg_->failed) {
        const float cx = W * 0.5f, cy = H * 0.5f;
        Ico(IC_WARNING, RectF(cx - 28.f, cy - 64.f, cx + 28.f, cy - 16.f), res_.fIconL, C(Theme::kAmber));
        Txt(viewerImg_->error.empty() ? L"画像を読み込めませんでした" : viewerImg_->error,
            RectF(24.f, cy - 8.f, W - 24.f, cy + 20.f), res_.fBodyB, C(Theme::kText), DWRITE_TEXT_ALIGNMENT_CENTER);
        Txt(e.name, RectF(24.f, cy + 22.f, W - 24.f, cy + 44.f), res_.fSmall, C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    ID2D1Bitmap1* drawBmp = viewerBmp_.Get();
    ID2D1SvgDocument* drawSvg = viewerSvg_.Get();
    bool isPlaceholder = false;
    if (!drawBmp && !drawSvg && res_.thumbCache) {
        if (auto thumb = res_.thumbCache->Get(e.cacheKey)) {
            if (placeholderKey_ != e.cacheKey || !placeholderBmp_) {
                placeholderBmp_.Reset();
                D2D1_BITMAP_PROPERTIES1 bp = BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE,
                    PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(dc_->CreateBitmap(
                        SizeU(static_cast<UINT32>(thumb->width), static_cast<UINT32>(thumb->height)),
                        thumb->pixels.data(), static_cast<UINT32>(thumb->width) * 4, &bp, &placeholderBmp_))) {
                    placeholderKey_ = e.cacheKey;
                }
            }
            drawBmp = placeholderBmp_.Get();
            isPlaceholder = (drawBmp != nullptr);
        }
    }

    if (!drawBmp && !drawSvg) {
        const float cx = W * 0.5f, cy = H * 0.5f;
        DrawSpinner(cx, cy, 15.f, C(Theme::kAccent2));
        if (now_ - waitSince_ > 1.2) {
            wchar_t stBuf[96];
            swprintf_s(stBuf, L"画像を読み込み中…（実行 %d / 待機 %d）",
                       preload_.ActiveDecodeCount(), preload_.QueuedCount());
            Txt(stBuf, RectF(24.f, cy + 28.f, W - 24.f, cy + 52.f), res_.fSmall, C(Theme::kText3), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        return;
    }

    float srcW = 1.f, srcH = 1.f;
    if (drawSvg) {
        auto vp = drawSvg->GetViewportSize();
        srcW = std::max(1.f, vp.width);
        srcH = std::max(1.f, vp.height);
    } else {
        auto sz = drawBmp->GetPixelSize();
        srcW = std::max(1.f, static_cast<float>(sz.width));
        srcH = std::max(1.f, static_cast<float>(sz.height));
    }

    const bool rotSwap = (rotDeg_ == 90 || rotDeg_ == 270);
    const float effW = rotSwap ? srcH : srcW;
    const float effH = rotSwap ? srcW : srcH;
    const float fitScale = std::min(W / effW, H / effH);
    const float scale = fitScale * zoom_;
    const float cx = W * 0.5f + panX_;
    const float cy = H * 0.5f + panY_;

    if (res_.settings->checkerboardBg) {
        const float hw = effW * scale * 0.5f, hh = effH * scale * 0.5f;
        DrawCheckerboard(RectF(cx - hw, cy - hh, cx + hw, cy + hh), 12.f);
    }

    D2D1_MATRIX_3X2_F xf =
        Matrix3x2F::Translation(-srcW * 0.5f, -srcH * 0.5f) *
        Matrix3x2F::Scale(flipH_ ? -scale : scale, scale) *
        Matrix3x2F::Rotation(static_cast<float>(rotDeg_)) *
        Matrix3x2F::Translation(cx, cy);
    dc_->SetTransform(xf);
    if (drawSvg) {
        dc_->DrawSvgDocument(drawSvg);
    } else {
        const auto interp = (!isPlaceholder && scale < 1.f)
                                ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
                                : D2D1_INTERPOLATION_MODE_LINEAR;
        dc_->DrawBitmap(drawBmp, RectF(0, 0, srcW, srcH), 1.f, interp);
    }
    dc_->SetTransform(Matrix3x2F::Identity());

    if (isPlaceholder) {
        DrawSpinner(W - 28.f, H - 68.f, 8.f, C(Theme::kAccent2, 0.8f));
    }
}

void ViewerWindow::DrawOsd(float W, float H) {
    if (osdAlpha_ <= 0.02f) return;
    const float a = osdAlpha_;
    const float topY = 14.f;

    float lx = 14.f;
    lx = DrawChip(lx, topY, nullptr, C(Theme::kAccent2), L"#" + std::to_wstring(winIndex_), L"", VH_NONE, false);
    lx = DrawChip(lx, topY, IC_SKIP_BACK, C(Theme::kText2), L"", L"", VH_FOLDER_PREV, false);
    lx = DrawChip(lx, topY, IC_FOLDER, C(Theme::kText2), FileNamePart(folder_), L"", VH_NONE, false);
    lx = DrawChip(lx, topY, IC_SKIP_FWD, C(Theme::kText2), L"", L"", VH_FOLDER_NEXT, false);
    lx = DrawChip(lx, topY, IC_SYNC, C(catalogSync_ ? Theme::kAccent2 : Theme::kText2),
                  (W >= 780.f) ? (catalogSync_ ? L"同期中 (解除)" : L"カタログ同期") : L"",
                  L"", VH_SYNC_CATALOG, false, catalogSync_);

    float rx = W - 14.f;
    rx = DrawChip(rx, topY, IC_CLOSE, C(Theme::kText2), L"", L"", VH_CLOSE, true);
    rx = DrawChip(rx, topY, IC_SETTINGS, C(Theme::kText2), L"", L"", VH_SETTINGS, true);
    rx = DrawChip(rx, topY, IC_FULLSCREEN, C(fullscreen_ ? Theme::kAccent2 : Theme::kText2),
                  fullscreen_ ? L"解除" : L"全画面", L"", VH_FULLSCREEN, true);
    rx = DrawChip(rx, topY, IC_PIN, C(topMost_ ? Theme::kAccent2 : Theme::kText2), L"", L"", VH_PIN, true);
    rx = DrawChip(rx, topY, IC_NEW_WIN, C(Theme::kAccent2), L"新規", L"", VH_NEW_WIN, true);
    rx = DrawChip(rx, topY, IC_INFO, C(exifOpen_ ? Theme::kAccent2 : Theme::kText2),
                  (W >= 860.f) ? L"EXIF" : L"", L"", VH_EXIF, true);
    rx = DrawChip(rx, topY, IC_ROTATE, C(rotDeg_ ? Theme::kAccent2 : Theme::kText2),
                  rotDeg_ ? (std::to_wstring(rotDeg_) + L"°") : L"", L"", VH_ROTATE, true);
    rx = DrawChip(rx, topY, IC_FLIP, C(flipH_ ? Theme::kAccent2 : Theme::kText2), L"", L"", VH_FLIP, true);
    if (customZoom_) {
        wchar_t zb[32];
        swprintf_s(zb, L"×%.1f", zoom_);
        rx = DrawChip(rx, topY, IC_FIT, C(Theme::kAccent2), zb, L"フィット", VH_FIT, true);
    }

    if (W > 460.f) {
        auto edgeArrow = [&](const D2D1_RECT_F& rc, const wchar_t* glyph, int id) {
            const float hv = Hov(id);
            dc_->FillRoundedRectangle(RoundedRect(rc, 20.f, 20.f), B(C(0x0A0C12, (0.45f + 0.35f * hv) * a)));
            Ico(glyph, rc, res_.fIcon, C(Theme::kText, (0.75f + 0.25f * hv) * a));
            if (a > 0.2f) AddHot(rc, id);
        };
        const float my = H * 0.5f;
        edgeArrow(RectF(14.f, my - 26.f, 54.f, my + 26.f), IC_CHEV_LEFT, VH_PREV);
        edgeArrow(RectF(W - 54.f, my - 26.f, W - 14.f, my + 26.f), IC_CHEV_RIGHT, VH_NEXT);
    }

    if (curIdx_ >= 0 && curIdx_ < static_cast<int>(visibleIndices_.size())) {
        const ImageEntry& e = allEntries_[visibleIndices_[curIdx_]];
        const float barH = 44.f;
        const float barW = std::min(W - 28.f, 900.f);
        const D2D1_RECT_F bar = RectF((W - barW) * 0.5f, H - barH - 14.f, (W + barW) * 0.5f, H - 14.f);
        dc_->FillRoundedRectangle(RoundedRect(bar, 13.f, 13.f), B(C(0x0D0F16, 0.84f * a)));
        dc_->DrawRoundedRectangle(RoundedRect(Inflate(bar, -0.5f), 13.f, 13.f), B(C(0xFFFFFF, 0.12f * a)), 1.f);

        float bx = bar.left + 8.f;
        auto ctlBtn = [&](const std::wstring& lbl, const wchar_t* glyph, int id, float bw, bool accentBtn = false) {
            const D2D1_RECT_F rc = RectF(bx, bar.top + 6.f, bx + bw, bar.bottom - 6.f);
            const float hv = Hov(id);
            if (accentBtn) FillAccent(RoundedRect(rc, 8.f, 8.f), (0.86f + 0.14f * hv) * a);
            else if (hv > 0.f) dc_->FillRoundedRectangle(RoundedRect(rc, 8.f, 8.f), B(C(0xFFFFFF, 0.12f * hv * a)));
            if (glyph) Ico(glyph, rc, res_.fIconS, C(accentBtn ? 0xFFFFFF : Theme::kText, a));
            else Txt(lbl, rc, res_.fTiny, C(Theme::kText2, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            if (a > 0.2f) AddHot(rc, id);
            bx += bw + 4.f;
        };

        const std::wstring jPrev = L"-" + std::to_wstring(res_.settings->jumpStep);
        const std::wstring jNext = L"+" + std::to_wstring(res_.settings->jumpStep);
        ctlBtn(jPrev, nullptr, VH_JUMP_PREV, 34.f);
        ctlBtn(L"", IC_CHEV_LEFT, VH_PREV, 32.f);
        ctlBtn(L"", slideshowPlaying_ ? IC_PAUSE : IC_PLAY, VH_PLAY, 36.f, slideshowPlaying_);
        ctlBtn(L"", IC_CHEV_RIGHT, VH_NEXT, 32.f);
        ctlBtn(jNext, nullptr, VH_JUMP_NEXT, 34.f);

        std::wstring meta = std::to_wstring(curIdx_ + 1) + L" / " + std::to_wstring(visibleIndices_.size());
        if (e.dimsKnown) meta += L"  ·  " + std::to_wstring(e.width) + L"×" + std::to_wstring(e.height);
        meta += L"  ·  " + FormatFileSize(e.fileSize);
        const float mw = TextW(meta, res_.fSmall);

        Txt(e.name, RectF(bx + 8.f, bar.top, std::max(bx + 40.f, bar.right - mw - 20.f), bar.bottom),
            res_.fBodyB, C(Theme::kText, a));
        Txt(meta, RectF(bar.right - mw - 14.f, bar.top, bar.right - 12.f, bar.bottom),
            res_.fSmall, C(Theme::kText2, a), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

void ViewerWindow::DrawExifPanel(float W, float H, float stageW) {
    if (!exifOpen_ || W - stageW < 100.f) {
        exifPanelRc_ = RectF(0, 0, 0, 0);
        return;
    }
    RefreshExifIfNeeded();

    const D2D1_RECT_F panel = RectF(stageW, 0.f, W, H);
    exifPanelRc_ = panel;

    dc_->FillRectangle(panel, B(C(Theme::kPanel)));
    dc_->DrawLine(Point2F(panel.left + 0.5f, panel.top), Point2F(panel.left + 0.5f, panel.bottom),
                  B(C(0xFFFFFF, 0.09f)));
    AddHot(panel, VH_EXIF_PANEL);

    // ヘッダー
    const float hdrH = 44.f;
    const D2D1_RECT_F hdr = RectF(panel.left, panel.top, panel.right, panel.top + hdrH);
    dc_->DrawLine(Point2F(hdr.left + 12.f, hdr.bottom), Point2F(hdr.right - 12.f, hdr.bottom), B(C(0xFFFFFF, 0.08f)));
    Ico(IC_INFO, RectF(hdr.left + 10.f, hdr.top, hdr.left + 32.f, hdr.bottom), res_.fIconS, C(Theme::kAccent2));
    Txt(L"EXIF / 詳細情報", RectF(hdr.left + 34.f, hdr.top, hdr.right - 96.f, hdr.bottom), res_.fBodyB, C(Theme::kText));

    // コピーボタン
    const D2D1_RECT_F copyRc = RectF(hdr.right - 88.f, hdr.top + 10.f, hdr.right - 40.f, hdr.bottom - 10.f);
    const float hvCopy = Hov(VH_EXIF_COPY);
    dc_->FillRoundedRectangle(RoundedRect(copyRc, 6.f, 6.f), B(C(0xFFFFFF, 0.08f + 0.10f * hvCopy)));
    Txt(L"コピー", copyRc, res_.fTiny, C(Theme::kAccent2), DWRITE_TEXT_ALIGNMENT_CENTER);
    AddHot(copyRc, VH_EXIF_COPY);

    // 閉じるボタン
    const D2D1_RECT_F clsRc = RectF(hdr.right - 34.f, hdr.top + 10.f, hdr.right - 10.f, hdr.bottom - 10.f);
    const float hvCls = Hov(VH_EXIF_CLOSE);
    if (hvCls > 0.f) dc_->FillRoundedRectangle(RoundedRect(clsRc, 6.f, 6.f), B(C(0xFFFFFF, 0.10f * hvCls)));
    Ico(IC_CLOSE, clsRc, res_.fIconS, C(Theme::kText2));
    AddHot(clsRc, VH_EXIF_CLOSE);

    // コンテンツ領域
    const D2D1_RECT_F body = RectF(panel.left + 12.f, hdr.bottom + 6.f, panel.right - 12.f, panel.bottom - 10.f);
    exifViewH_ = std::max(1.f, body.bottom - body.top);
    exifScroll_ = std::clamp(exifScroll_, 0.f, std::max(0.f, exifContentH_ - exifViewH_));

    dc_->PushAxisAlignedClip(body, D2D1_ANTIALIAS_MODE_ALIASED);
    float y = body.top + 4.f - exifScroll_;
    const float lblW = 94.f;
    const float rowH = 22.f;

    auto drawSection = [&](const std::wstring& title, const std::vector<ExifRow>& rows) {
        Txt(title, RectF(body.left, y, body.right, y + 18.f), res_.fSmallB, C(Theme::kAccent2));
        y += 22.f;
        for (const auto& r : rows) {
            Txt(r.label, RectF(body.left, y, body.left + lblW, y + rowH), res_.fSmall, C(Theme::kText3));
            Txt(r.value, RectF(body.left + lblW + 4.f, y, body.right - 6.f, y + rowH),
                res_.fSmallB, C(Theme::kText));
            y += rowH;
        }
        y += 10.f;
    };

    if (!exifInfo_.fileRows.empty()) {
        drawSection(L"ファイル情報", exifInfo_.fileRows);
    }
    if (!exifInfo_.cameraRows.empty()) {
        drawSection(L"撮影情報 (EXIF)", exifInfo_.cameraRows);
    } else {
        Txt(L"撮影情報 (EXIF)", RectF(body.left, y, body.right, y + 18.f), res_.fSmallB, C(Theme::kAccent2));
        y += 24.f;
        Txt(L"この画像には EXIF 撮影情報がありません", RectF(body.left, y, body.right, y + 22.f), res_.fSmall, C(Theme::kText3));
        y += 26.f;
    }

    exifContentH_ = (y + exifScroll_) - body.top + 6.f;
    if (exifContentH_ > exifViewH_ + 1.f) {
        const float th = std::max(24.f, exifViewH_ * (exifViewH_ / exifContentH_));
        const float ratio = exifScroll_ / std::max(1.f, exifContentH_ - exifViewH_);
        const float ty = body.top + ratio * (exifViewH_ - th);
        dc_->FillRoundedRectangle(RoundedRect(RectF(body.right - 4.f, ty, body.right, ty + th), 2.f, 2.f),
                                  B(C(0xFFFFFF, 0.24f)));
    }
    dc_->PopAxisAlignedClip();
}

void ViewerWindow::DrawToast(float W, float H) {
    const float age = static_cast<float>(now_ - toastAt_);
    const float dur = 2.4f;
    if (age < 0.f || age > dur || toastMsg_.empty()) return;
    const float a = std::min(Clamp01(age / 0.16f), Clamp01((dur - age) / 0.30f));
    const float rise = (1.f - EaseOut(age / 0.22f)) * 8.f;
    const float tw = std::min(TextW(toastMsg_, res_.fSmallB), W - 100.f);
    const float w = tw + 52.f, h = 36.f;
    const D2D1_RECT_F rc = RectF((W - w) * 0.5f, H - 72.f - h + rise, (W + w) * 0.5f, H - 72.f + rise);
    const uint32_t col = (toastKind_ == 1) ? Theme::kGreen : (toastKind_ == 2 ? Theme::kAmber : Theme::kAccent2);
    dc_->FillRoundedRectangle(RoundedRect(rc, 11.f, 11.f), B(C(0x1B1E2A, 0.96f * a)));
    dc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), 11.f, 11.f), B(C(col, 0.55f * a)), 1.f);
    Ico(toastKind_ == 1 ? IC_CHECK : (toastKind_ == 2 ? IC_WARNING : IC_INFO),
        RectF(rc.left + 8.f, rc.top, rc.left + 34.f, rc.bottom), res_.fIconS, C(col, a));
    Txt(toastMsg_, RectF(rc.left + 36.f, rc.top, rc.right - 10.f, rc.bottom), res_.fSmallB, C(Theme::kText, a));
}

void ViewerWindow::ShowOsd() {
    now_ = NowSec();
    lastOsdActivity_ = now_;
    osdAlpha_ = 1.f;
    needsRepaint_ = true;
    Paint();
}

bool ViewerWindow::SaveScreenshotBmp(const std::wstring& path) {
    if (!res_.d3dDevice || !res_.d3dCtx || !swapChain_) return false;
    Paint();
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> stage;
    if (FAILED(res_.d3dDevice->CreateTexture2D(&desc, nullptr, &stage))) return false;
    res_.d3dCtx->CopyResource(stage.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(res_.d3dCtx->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    const uint32_t w = desc.Width, h = desc.Height;
    BITMAPFILEHEADER bfh{};
    BITMAPINFOHEADER bih{};
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(bfh) + sizeof(bih);
    bfh.bfSize = bfh.bfOffBits + w * h * 4;
    bih.biSize = sizeof(bih);
    bih.biWidth = static_cast<LONG>(w);
    bih.biHeight = -static_cast<LONG>(h);
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(hf, &bfh, sizeof(bfh), &wr, nullptr);
        WriteFile(hf, &bih, sizeof(bih), &wr, nullptr);
        for (uint32_t y = 0; y < h; ++y) {
            WriteFile(hf, static_cast<const uint8_t*>(map.pData) + y * map.RowPitch, w * 4, &wr, nullptr);
        }
        CloseHandle(hf);
        ok = true;
    }
    res_.d3dCtx->Unmap(stage.Get(), 0);
    return ok;
}

// ---------------------------------------------------------------------------
// 入力＆メッセージ処理
// ---------------------------------------------------------------------------

void ViewerWindow::HandleHotClick(int id) {
    switch (id) {
    case VH_CLOSE:       CloseWindow(); return;
    case VH_SETTINGS:    if (res_.onOpenSettings) res_.onOpenSettings(); return;
    case VH_FULLSCREEN:  ToggleFullscreen(); return;
    case VH_PIN:          ToggleTopMost(); return;
    case VH_NEW_WIN:      if (res_.onSpawnNewWindow) res_.onSpawnNewWindow(folder_, std::max(0, curIdx_), false); return;
    case VH_SYNC_CATALOG: ToggleCatalogSync(); return;
    case VH_EXIF:
        exifOpen_ = !exifOpen_;
        exifScroll_ = 0.f;
        if (exifOpen_) RefreshExifIfNeeded();
        needsRepaint_ = true;
        return;
    case VH_EXIF_CLOSE:
        exifOpen_ = false;
        needsRepaint_ = true;
        return;
    case VH_EXIF_COPY:
        CopyExifSummary();
        return;
    case VH_EXIF_PANEL:
        return;
    case VH_ROTATE:       rotDeg_ = (rotDeg_ + 90) % 360; needsRepaint_ = true; return;
    case VH_FLIP:        flipH_ = !flipH_; needsRepaint_ = true; return;
    case VH_FIT:         zoom_ = 1.f; customZoom_ = false; panX_ = panY_ = 0.f; needsRepaint_ = true; return;
    case VH_FOLDER_PREV: MoveFolder(-1); return;
    case VH_FOLDER_NEXT: MoveFolder(+1); return;
    case VH_PREV:        Step(-1, false); return;
    case VH_NEXT:        Step(+1, false); return;
    case VH_JUMP_PREV:   Jump(-1, false); return;
    case VH_JUMP_NEXT:   Jump(+1, false); return;
    case VH_PLAY:        ToggleSlideshow(); return;
    }
}

void ViewerWindow::OnMouseMove(float x, float y) {
    if (dragKind_ == DragKind::Pan) {
        if (std::hypot(x - dragStartX_, y - dragStartY_) >= 4.f) {
            clickPendingToggleOsd_ = false;
        }
        panX_ = dragOrigX_ + (x - dragStartX_);
        panY_ = dragOrigY_ + (y - dragStartY_);
        needsRepaint_ = true;
        return;
    }
    if (dragKind_ == DragKind::WinPending) {
        if (std::hypot(x - dragStartX_, y - dragStartY_) >= 4.f) {
            clickPendingToggleOsd_ = false;
            dragKind_ = DragKind::None;
            pressedId_ = VH_NONE;
            if (GetCapture() == hwnd_) ReleaseCapture();
            POINT sp{};
            GetCursorPos(&sp);
            SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(sp.x, sp.y));
        }
        return;
    }
    const int hit = HitTestHot(x, y);
    if (hit != VH_NONE && !trackingMouseLeave_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&tme)) trackingMouseLeave_ = true;
    }
    if (hit != hoverId_) {
        hoverId_ = hit;
        needsRepaint_ = true;
    }
}

void ViewerWindow::OnLButtonDown(float x, float y, bool dblClick) {
    SetFocus(hwnd_);
    const int hit = HitTestHot(x, y);
    pressedId_ = hit;

    if (dblClick && hit == VH_NONE) {
        clickPendingToggleOsd_ = false;
        if (!osdWasVisibleAtDown_) {
            lastOsdActivity_ = -10.0;
            osdAlpha_ = 0.f;
            hoverId_ = VH_NONE;
        }
        if (customZoom_) {
            zoom_ = 1.f; customZoom_ = false; panX_ = panY_ = 0.f;
            needsRepaint_ = true;
        } else {
            ToggleFullscreen();
        }
        return;
    }

    if (hit == VH_NONE) {
        osdWasVisibleAtDown_ = (osdAlpha_ >= 0.35f);
        clickPendingToggleOsd_ = true;
        const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (!fullscreen_ && (altDown || (!customZoom_ && zoom_ <= 1.01f))) {
            dragKind_ = DragKind::WinPending;
            dragStartX_ = x;
            dragStartY_ = y;
            SetCapture(hwnd_);
        } else if (customZoom_ || zoom_ > 1.01f) {
            dragKind_ = DragKind::Pan;
            dragStartX_ = x;
            dragStartY_ = y;
            dragOrigX_ = panX_;
            dragOrigY_ = panY_;
            SetCapture(hwnd_);
        }
        return;
    }
    clickPendingToggleOsd_ = false;
    if (hit != VH_EXIF_PANEL && hit != VH_EXIF_COPY && hit != VH_EXIF_CLOSE) {
        lastOsdActivity_ = now_;
    }
    HandleHotClick(hit);
}

void ViewerWindow::OnLButtonUp() {
    if (dragKind_ != DragKind::None) {
        dragKind_ = DragKind::None;
        if (GetCapture() == hwnd_) ReleaseCapture();
    }
    if (clickPendingToggleOsd_) {
        clickPendingToggleOsd_ = false;
        if (osdWasVisibleAtDown_) {
            lastOsdActivity_ = -10.0;
            hoverId_ = VH_NONE;
        } else {
            now_ = NowSec();
            lastOsdActivity_ = now_;
        }
    }
    pressedId_ = VH_NONE;
    needsRepaint_ = true;
}

void ViewerWindow::OnRButtonUp(float x, float y) {
    POINT sp{static_cast<LONG>(std::lround(x * dpi_ / 96.f)), static_cast<LONG>(std::lround(y * dpi_ / 96.f))};
    ClientToScreen(hwnd_, &sp);
    ShowContextMenu(sp);
}

void ViewerWindow::OnMouseWheel(int delta, WPARAM keys) {
    const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    if (exifOpen_) {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(hwnd_, &pt);
        const float cx = pt.x * 96.f / dpi_;
        const float cy = pt.y * 96.f / dpi_;
        if (PtIn(exifPanelRc_, cx, cy)) {
            exifScroll_ = std::clamp(exifScroll_ - steps * 44.f, 0.f, std::max(0.f, exifContentH_ - exifViewH_));
            needsRepaint_ = true;
            return;
        }
    }
    const bool ctrl = (keys & MK_CONTROL) != 0;
    if (ctrl || !res_.settings->wheelNavInViewer) {
        const float factor = (steps > 0) ? 1.18f : (1.f / 1.18f);
        zoom_ = std::clamp(zoom_ * std::pow(factor, std::abs(steps)), 0.1f, 16.f);
        customZoom_ = (std::fabs(zoom_ - 1.f) > 0.02f);
        if (!customZoom_) panX_ = panY_ = 0.f;
        needsRepaint_ = true;
    } else {
        Step(steps > 0 ? -1 : +1, false);
    }
}

void ViewerWindow::OnKeyDown(WPARAM vk, LPARAM lParam) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool isRepeat = (lParam & (1LL << 30)) != 0;

    if (vk == VK_F11 || (alt && vk == VK_RETURN)) { ToggleFullscreen(); return; }
    if (ctrl && vk == 'N') { if (res_.onSpawnNewWindow) res_.onSpawnNewWindow(folder_, std::max(0, curIdx_), false); return; }
    if (ctrl && vk == 'C') { CopyCurrentImage(); return; }
    if (vk == VK_DELETE) { DeleteCurrent(); return; }
    if (vk == VK_PRIOR) { if (!isRepeat || !scanner_.Running()) MoveFolder(-1); return; }
    if (vk == VK_NEXT)  { if (!isRepeat || !scanner_.Running()) MoveFolder(+1); return; }
    if (vk == VK_ESCAPE) {
        if (exifOpen_) { exifOpen_ = false; needsRepaint_ = true; return; }
        if (fullscreen_) { ToggleFullscreen(); return; }
        CloseWindow();
        return;
    }

    switch (vk) {
    case VK_LEFT:   Step(-1, isRepeat); break;
    case VK_RIGHT:  Step(+1, isRepeat); break;
    case VK_UP:     Jump(-1, isRepeat); break;
    case VK_DOWN:   Jump(+1, isRepeat); break;
    case VK_HOME:   ShowIndex(0, -1, false); break;
    case VK_END:    if (!visibleIndices_.empty()) ShowIndex(static_cast<int>(visibleIndices_.size()) - 1, 1, false); break;
    case VK_SPACE:  ToggleSlideshow(); break;
    case VK_RETURN: CloseWindow(); break;
    case 'E':
        if (!ctrl && !alt) {
            exifOpen_ = !exifOpen_;
            exifScroll_ = 0.f;
            if (exifOpen_) RefreshExifIfNeeded();
            needsRepaint_ = true;
        }
        break;
    case 'I':
        if (osdAlpha_ >= 0.35f) {
            lastOsdActivity_ = -10.0;
            hoverId_ = VH_NONE;
        } else {
            now_ = NowSec();
            lastOsdActivity_ = now_;
        }
        needsRepaint_ = true;
        break;
    case 'R':       rotDeg_ = (rotDeg_ + 90) % 360; needsRepaint_ = true; break;
    case 'H':       flipH_ = !flipH_; needsRepaint_ = true; break;
    case 'B':       res_.settings->checkerboardBg = !res_.settings->checkerboardBg; res_.settings->Save(); needsRepaint_ = true; break;
    case 'P':       ToggleTopMost(); break;
    case 'S':       if (!ctrl && !alt) ToggleCatalogSync(); break;
    case '0':       zoom_ = 1.f; customZoom_ = false; panX_ = panY_ = 0.f; needsRepaint_ = true; break;
    case '1':
        if (viewerImg_ && viewerImg_->width > 0) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            const float W = ComputeStageWidth(static_cast<float>(rc.right - rc.left) * 96.f / dpi_);
            const float H = static_cast<float>(rc.bottom - rc.top) * 96.f / dpi_;
            const bool swap = (rotDeg_ == 90 || rotDeg_ == 270);
            const float iw = static_cast<float>(swap ? viewerImg_->height : viewerImg_->width);
            const float ih = static_cast<float>(swap ? viewerImg_->width : viewerImg_->height);
            zoom_ = std::clamp(1.f / std::max(0.01f, std::min(W / iw, H / ih)), 0.1f, 16.f);
            customZoom_ = true;
            panX_ = panY_ = 0.f;
            needsRepaint_ = true;
        }
        break;
    case VK_ADD:
    case VK_OEM_PLUS:
        zoom_ = std::clamp(zoom_ * 1.25f, 0.1f, 16.f); customZoom_ = true; needsRepaint_ = true; break;
    case VK_SUBTRACT:
    case VK_OEM_MINUS:
        zoom_ = std::clamp(zoom_ / 1.25f, 0.1f, 16.f); customZoom_ = (std::fabs(zoom_ - 1.f) > 0.02f);
        if (!customZoom_) panX_ = panY_ = 0.f;
        needsRepaint_ = true; break;
    }
}

void ViewerWindow::OnDropFiles(HDROP drop) {
    UINT len = DragQueryFileW(drop, 0, nullptr, 0);
    std::wstring path(static_cast<size_t>(len) + 1, L'\0');
    DragQueryFileW(drop, 0, path.data(), len + 1);
    path.resize(len);
    DragFinish(drop);
    if (path.empty()) return;
    if (IsDirectoryPath(path)) OpenFolderInternal(path, L"", slideshowPlaying_);
    else if (IsFilePath(path)) OpenFolderInternal(ParentDirPath(path), path, slideshowPlaying_);
}

LRESULT CALLBACK MultiViewerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ViewerWindow* self = reinterpret_cast<ViewerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<ViewerWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleMessage(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ViewerWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            if (IsZoomed(hwnd_) && !fullscreen_) {
                HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(mon, &mi)) p->rgrc[0] = mi.rcWork;
            }
            return 0;
        }
        return 0;
    }
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT wr{};
        GetWindowRect(hwnd_, &wr);
        const int border = static_cast<int>(std::lround(7.f * dpi_ / 96.f));
        if (!fullscreen_ && !IsZoomed(hwnd_)) {
            const bool L = pt.x < wr.left + border;
            const bool R = pt.x >= wr.right - border;
            const bool T = pt.y < wr.top + border;
            const bool B = pt.y >= wr.bottom - border;
            if (T && L) return HTTOPLEFT;
            if (T && R) return HTTOPRIGHT;
            if (B && L) return HTBOTTOMLEFT;
            if (B && R) return HTBOTTOMRIGHT;
            if (L) return HTLEFT;
            if (R) return HTRIGHT;
            if (T) return HTTOP;
            if (B) return HTBOTTOM;
        }
        ScreenToClient(hwnd_, &pt);
        const float cx = pt.x * 96.f / dpi_;
        const float cy = pt.y * 96.f / dpi_;
        if (!fullscreen_ && (customZoom_ || zoom_ > 1.01f) && cy < 48.f && HitTestHot(cx, cy) == VH_NONE) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSELEAVE:
        trackingMouseLeave_ = false;
        if (hoverId_ != VH_NONE) {
            hoverId_ = VH_NONE;
            needsRepaint_ = true;
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lParam);
        mm->ptMinTrackSize.x = static_cast<LONG>(std::lround(480.f * dpi_ / 96.f));
        mm->ptMinTrackSize.y = static_cast<LONG>(std::lround(360.f * dpi_ / 96.f));
        return 0;
    }
    case WM_SIZE: {
        if (wParam != SIZE_MINIMIZED && swapChain_ && dc_) {
            const UINT w = std::max<UINT>(1, LOWORD(lParam));
            const UINT h = std::max<UINT>(1, HIWORD(lParam));
            dc_->SetTarget(nullptr);
            targetBmp_.Reset();
            HRESULT hr = swapChain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
            if (SUCCEEDED(hr)) {
                ComPtr<IDXGISurface> back;
                if (SUCCEEDED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&back)))) {
                    D2D1_BITMAP_PROPERTIES1 bp = BitmapProperties1(
                        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi_, dpi_);
                    dc_->CreateBitmapFromDxgiSurface(back.Get(), &bp, &targetBmp_);
                    dc_->SetTarget(targetBmp_.Get());
                }
            } else {
                CreateSwapChainResources();
            }
            UpdateDwmAttributes();
            needsRepaint_ = true;
            Paint();
        }
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = static_cast<float>(HIWORD(wParam));
        const RECT* nr = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd_, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (dc_) dc_->SetDpi(dpi_, dpi_);
        ApplyWindowIcons();
        needsRepaint_ = true;
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, dragKind_ == DragKind::Pan ? IDC_SIZEALL : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        Paint();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        OnMouseMove(GET_X_LPARAM(lParam) * 96.f / dpi_, GET_Y_LPARAM(lParam) * 96.f / dpi_);
        return 0;
    case WM_LBUTTONDOWN:
        OnLButtonDown(GET_X_LPARAM(lParam) * 96.f / dpi_, GET_Y_LPARAM(lParam) * 96.f / dpi_, false);
        return 0;
    case WM_LBUTTONDBLCLK:
        OnLButtonDown(GET_X_LPARAM(lParam) * 96.f / dpi_, GET_Y_LPARAM(lParam) * 96.f / dpi_, true);
        return 0;
    case WM_LBUTTONUP:
        OnLButtonUp();
        return 0;
    case WM_RBUTTONUP:
        OnRButtonUp(GET_X_LPARAM(lParam) * 96.f / dpi_, GET_Y_LPARAM(lParam) * 96.f / dpi_);
        return 0;
    case WM_MOUSEWHEEL: {
        OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), GET_KEYSTATE_WPARAM(wParam));
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        OnKeyDown(wParam, lParam);
        return 0;
    case WM_DROPFILES:
        OnDropFiles(reinterpret_cast<HDROP>(wParam));
        return 0;
    case WM_APP_SCAN_PROGRESS:
        OnScanUpdate(false);
        return 0;
    case WM_APP_SCAN_DONE:
        OnScanUpdate(true);
        return 0;
    case WM_APP_IMAGE_READY:
        preload_.ConsumeNotify();
        SyncCurrentImage();
        needsRepaint_ = true;
        return 0;
    case WM_CLOSE:
        CloseWindow();
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}
