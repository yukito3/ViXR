#include "App.h"
#include "ImageDecoder.h"
#include "resource.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace D2D1;

namespace {

constexpr const wchar_t* kMainClass = L"ViXR.MainWindow";
constexpr UINT_PTR kTimerAnim = 1;
constexpr int kInlinePathEditId = 4001;
constexpr float kMinWinW = 720.f;
constexpr float kMinWinH = 480.f;

LRESULT CALLBACK InlinePathEditProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* prev = reinterpret_cast<WNDPROC>(GetPropW(h, L"ViXR_OldProc"));
    if (m == WM_KEYDOWN) {
        if (w == VK_RETURN) {
            PostMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(kInlinePathEditId, 1), 0);
            return 0;
        }
        if (w == VK_ESCAPE) {
            PostMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(kInlinePathEditId, 2), 0);
            return 0;
        }
    }
    return prev ? CallWindowProcW(prev, h, m, w, l) : DefWindowProcW(h, m, w, l);
}

bool IsWindows11() {
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW v{sizeof(v)};
    return fn && fn(&v) == 0 && v.dwBuildNumber >= 22000;
}

float Approach(float v, float target, float step) {
    if (v < target) return std::min(target, v + step);
    if (v > target) return std::max(target, v - step);
    return v;
}

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

// ---------------------------------------------------------------------------
// ダークテーマ簡易入力モーダル（F2 リネーム / Ctrl+L パス直接入力用）
// ---------------------------------------------------------------------------
struct DarkPromptData {
    std::wstring title;
    std::wstring prompt;
    std::wstring text;
    bool         accepted = false;
    bool         done = false;
    HWND         edit = nullptr;
    HWND         btnOk = nullptr;
    HWND         btnCancel = nullptr;
    HFONT        font = nullptr;
    HBRUSH       bgBrush = nullptr;
    HBRUSH       editBrush = nullptr;
    WNDPROC      oldEditProc = nullptr;
};

LRESULT CALLBACK DarkEditSubclassProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* d = reinterpret_cast<DarkPromptData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_KEYDOWN) {
        if (w == VK_RETURN) {
            SendMessageW(GetParent(h), WM_COMMAND, IDOK, 0);
            return 0;
        }
        if (w == VK_ESCAPE) {
            SendMessageW(GetParent(h), WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
    }
    return CallWindowProcW(d->oldEditProc, h, m, w, l);
}

LRESULT CALLBACK DarkPromptProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* d = reinterpret_cast<DarkPromptData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_NCCREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(h, m, w, l);
    }
    case WM_CREATE: {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(h, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        d->bgBrush = CreateSolidBrush(RGB(0x15, 0x18, 0x22));
        d->editBrush = CreateSolidBrush(RGB(0x0D, 0x0F, 0x15));
        const UINT dpi = GetDpiForWindow(h);
        auto sc = [&](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
        d->font = CreateFontW(-sc(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Yu Gothic UI");

        HWND lbl = CreateWindowW(L"STATIC", d->prompt.c_str(), WS_CHILD | WS_VISIBLE,
                                 sc(18), sc(16), sc(424), sc(22), h, nullptr, nullptr, nullptr);
        d->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", d->text.c_str(),
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                  sc(18), sc(44), sc(424), sc(30), h, reinterpret_cast<HMENU>(101), nullptr, nullptr);
        d->btnOk = CreateWindowW(L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 sc(264), sc(90), sc(84), sc(30), h, reinterpret_cast<HMENU>(IDOK), nullptr, nullptr);
        d->btnCancel = CreateWindowW(L"BUTTON", L"キャンセル", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     sc(358), sc(90), sc(84), sc(30), h, reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
        for (HWND c : {lbl, d->edit, d->btnOk, d->btnCancel}) {
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(d->font), TRUE);
        }
        SetWindowLongPtrW(d->edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
        d->oldEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(d->edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DarkEditSubclassProc)));

        // 拡張子を除いたファイル名部分を選択状態にする（リネーム向け）
        size_t dot = d->text.find_last_of(L'.');
        size_t slash = d->text.find_last_of(L"\\/");
        if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash) && slash == std::wstring::npos) {
            SendMessageW(d->edit, EM_SETSEL, 0, static_cast<LPARAM>(dot));
        } else {
            SendMessageW(d->edit, EM_SETSEL, 0, -1);
        }
        SetFocus(d->edit);
        return 0;
    }
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(w);
        SetTextColor(hdc, RGB(0xEC, 0xEE, 0xF5));
        SetBkColor(hdc, RGB(0x15, 0x18, 0x22));
        return reinterpret_cast<LRESULT>(d->bgBrush);
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(w);
        SetTextColor(hdc, RGB(0xEC, 0xEE, 0xF5));
        SetBkColor(hdc, RGB(0x0D, 0x0F, 0x15));
        return reinterpret_cast<LRESULT>(d->editBrush);
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
            int len = GetWindowTextLengthW(d->edit);
            std::wstring s(static_cast<size_t>(len) + 1, L'\0');
            int got = GetWindowTextW(d->edit, s.data(), len + 1);
            s.resize(static_cast<size_t>(std::max(0, got)));
            d->text = std::move(s);
            d->accepted = true;
            d->done = true;
            DestroyWindow(h);
            return 0;
        }
        if (LOWORD(w) == IDCANCEL) {
            d->done = true;
            DestroyWindow(h);
            return 0;
        }
        break;
    case WM_CLOSE:
        d->done = true;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (d->font) DeleteObject(d->font);
        if (d->bgBrush) DeleteObject(d->bgBrush);
        if (d->editBrush) DeleteObject(d->editBrush);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

bool ShowDarkInputDialog(HWND owner, HINSTANCE hi, const std::wstring& title,
                         const std::wstring& prompt, std::wstring& inOutText) {
    static bool registered = false;
    constexpr const wchar_t* kCls = L"ViXR.DarkPrompt";
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DarkPromptProc;
        wc.hInstance = hi;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kCls;
        wc.hbrBackground = CreateSolidBrush(RGB(0x15, 0x18, 0x22));
        RegisterClassExW(&wc);
        registered = true;
    }

    DarkPromptData data;
    data.title = title;
    data.prompt = prompt;
    data.text = inOutText;

    const UINT dpi = owner ? GetDpiForWindow(owner) : 96;
    const int w = MulDiv(476, static_cast<int>(dpi), 96);
    const int h = MulDiv(172, static_cast<int>(dpi), 96);
    RECT orc{};
    GetWindowRect(owner, &orc);
    const int x = orc.left + ((orc.right - orc.left) - w) / 2;
    const int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kCls, title.c_str(),
                               WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                               x, y, w, h, owner, nullptr, hi, &data);
    if (!dlg) {
        EnableWindow(owner, TRUE);
        return false;
    }

    MSG msg{};
    while (!data.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    SetFocus(owner);

    if (data.accepted) {
        inOutText = data.text;
        return true;
    }
    return false;
}

std::wstring DefaultStartFolder() {
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &p)) && p) {
        std::wstring res = p;
        CoTaskMemFree(p);
        if (IsDirectoryPath(res)) return NormalizeDirPath(res);
    }
    auto drives = FolderNav::ListLogicalDrives();
    return drives.empty() ? L"C:\\" : drives[0];
}

} // namespace

// ---------------------------------------------------------------------------
// App ライフサイクル
// ---------------------------------------------------------------------------

App::~App() {
    Shutdown();
}

bool App::Init(HINSTANCE hi, const LaunchArgs& args) {
    hi_ = hi;
    settings_.Load();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS | (IsWindows11() ? 0u : CS_DROPSHADOW);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hi_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hi_, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hi_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                               LR_DEFAULTCOLOR));
    wc.lpszClassName = kMainClass;
    if (!RegisterClassExW(&wc)) return false;
    if (!ViewerWindow::RegisterWindowClass(hi_)) return false;

    // ウィンドウ位置・サイズ復元
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = std::max(720, settings_.winW);
    int h = std::max(480, settings_.winH);
    int x = settings_.winX;
    int y = settings_.winY;
    if (x == CW_USEDEFAULT || y == CW_USEDEFAULT) {
        w = std::min<int>(w, wa.right - wa.left);
        h = std::min<int>(h, wa.bottom - wa.top);
        x = wa.left + ((wa.right - wa.left) - w) / 2;
        y = wa.top + ((wa.bottom - wa.top) - h) / 2;
    } else {
        RECT cand{x, y, x + w, y + h};
        HMONITOR mon = MonitorFromRect(&cand, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (mon && GetMonitorInfoW(mon, &mi)) {
            w = std::clamp(w, 720, std::max<int>(720, mi.rcWork.right - mi.rcWork.left));
            h = std::clamp(h, 480, std::max<int>(480, mi.rcWork.bottom - mi.rcWork.top));
            x = std::clamp(x, static_cast<int>(mi.rcWork.left), std::max<int>(mi.rcWork.left, mi.rcWork.right - w));
            y = std::clamp(y, static_cast<int>(mi.rcWork.top), std::max<int>(mi.rcWork.top, mi.rcWork.bottom - h));
        }
    }

    hwnd_ = CreateWindowExW(
        0, kMainClass, L"ViXR",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, w, h, nullptr, nullptr, hi_, this);
    if (!hwnd_) return false;

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    if (dpi_ <= 0.f) dpi_ = 96.f;

    ApplyWindowIcons();
    UpdateDwmAttributes();
    DragAcceptFiles(hwnd_, TRUE);

    if (!InitGraphics()) return false;

    // 一時キャッシュ・並列エンジン起動
    thumbCache_.Init(static_cast<size_t>(settings_.memCacheMB) * 1024ULL * 1024ULL, settings_.tempDiskCache);
    thumbEngine_.Start(hwnd_, &thumbCache_);
    preloadEngine_.Start(hwnd_, 384ULL * 1024ULL * 1024ULL);

    now_ = lastTick_ = lastOsdActivity_ = NowSec();
    EnsureThumbnailHandlerIfAssociated();
    RebuildTreeRoot();

    // 初期フォルダ / ファイルの決定
    std::wstring startDir;
    std::wstring startFile;
    bool openViewer = false;
    if (!args.initialPath.empty()) {
        if (IsDirectoryPath(args.initialPath)) {
            startDir = NormalizeDirPath(args.initialPath);
            openViewer = args.startSlideshow;
        } else if (IsFilePath(args.initialPath)) {
            startFile = args.initialPath;
            startDir = ParentDirPath(args.initialPath);
            openViewer = true;
        }
    }
    if (startDir.empty() && !settings_.lastFolder.empty() && IsDirectoryPath(settings_.lastFolder)) {
        startDir = NormalizeDirPath(settings_.lastFolder);
    }
    if (startDir.empty()) startDir = DefaultStartFolder();

    pendingStartSlideshow_ = args.startSlideshow;
    OpenFolder(startDir, true, startFile, openViewer);

    ShowWindow(hwnd_, settings_.winMaximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, kTimerAnim, 16, nullptr);

    // 自動検証用ダンプモード（テストスクリプト用）
    if (!args.dumpUiDir.empty()) {
        CreateDirectoryW(args.dumpUiDir.c_str(), nullptr);
        // スキャン＆サムネイル完了を短時間待つ
        double deadline = NowSec() + 3.0;
        MSG msg{};
        while (NowSec() < deadline) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!scanner_.Running() && NowSec() > deadline - 2.2) break;
            Sleep(20);
        }
        Paint();
        SaveScreenshotBmp(args.dumpUiDir + L"\\catalog.bmp");

        if (!visibleIndices_.empty()) {
            exifOpen_ = true;
            RefreshExifIfNeeded();
            Paint();
            SaveScreenshotBmp(args.dumpUiDir + L"\\catalog_exif.bmp");
            exifOpen_ = false;
        }

        settingsOpen_ = true;
        settingsT_ = 1.f;
        Paint();
        SaveScreenshotBmp(args.dumpUiDir + L"\\settings.bmp");
        settingsOpen_ = false;
        settingsT_ = 0.f;

        if (!visibleIndices_.empty()) {
            // 複数スライドショーの検証: 2 枚の独立スライドショーウィンドウを同時起動して両方ダンプ
            EnterViewer(0, true, true);
            if (visibleIndices_.size() > 1 && settings_.viewerSeparateWindow) {
                EnterViewer(1, true, true);
            }
            double vDeadline = NowSec() + 1.8;
            while (NowSec() < vDeadline) {
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                bool allReady = true;
                if (settings_.viewerSeparateWindow) {
                    for (auto& v : viewers_) {
                        if (!v->isClosed() && !v->HasLoadedContent()) { allReady = false; break; }
                    }
                } else {
                    allReady = (viewerBmp_ != nullptr || viewerSvg_ != nullptr);
                }
                if (allReady) break;
                Sleep(20);
            }
            if (settings_.viewerSeparateWindow && !viewers_.empty()) {
                // viewer1 はスライドショー初期状態（OSD 非表示）、viewer2 はクリック時（OSD＋EXIF 表示）を検証
                viewers_[0]->SaveScreenshotBmp(args.dumpUiDir + L"\\viewer1.bmp");
                if (viewers_.size() > 1) {
                    viewers_[1]->ShowOsd();
                    viewers_[1]->SetExifOpen(true);
                    viewers_[1]->SaveScreenshotBmp(args.dumpUiDir + L"\\viewer2.bmp");
                }
            } else {
                osdAlpha_ = 1.f;
                lastOsdActivity_ = NowSec();
                Paint();
                SaveScreenshotBmp(args.dumpUiDir + L"\\viewer1.bmp");
            }
        }
        if (args.verifyExit) {
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
    } else if (args.verifyExit) {
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }

    return true;
}

int App::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void App::Shutdown() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerAnim);
        SaveWindowPlacement();
        for (auto& v : viewers_) v->SaveGeometryIfPrimary();
        settings_.Save();
    }
    viewers_.clear();
    scanner_.Cancel();
    thumbEngine_.Stop();
    preloadEngine_.Stop();
    thumbCache_.Shutdown(); // 一時キャッシュディレクトリを完全削除
    DiscardGraphics();
    if (pathEditHwnd_) { DestroyWindow(pathEditHwnd_); pathEditHwnd_ = nullptr; }
    if (pathEditFont_) { DeleteObject(pathEditFont_); pathEditFont_ = nullptr; }
    if (pathEditBrush_) { DeleteObject(pathEditBrush_); pathEditBrush_ = nullptr; }
    if (iconBig_) { DestroyIcon(iconBig_); iconBig_ = nullptr; }
    if (iconSmall_) { DestroyIcon(iconSmall_); iconSmall_ = nullptr; }
    hwnd_ = nullptr;
}

ViewerWindow* App::SpawnViewerWindow(const std::wstring& folder, int visIdx, bool startSlideshow,
                                     bool autoCatalogSync) {
    PruneClosedViewers();
    constexpr size_t kMaxViewerWindows = 12;
    if (viewers_.size() >= kMaxViewerWindows) {
        Toast(L"同時に開けるビューアウィンドウは最大 12 個までです", 2);
        return nullptr;
    }

    ViewerSharedResources res;
    res.hInst = hi_;
    res.mainHwnd = hwnd_;
    res.d3dDevice = d3dDevice_.Get();
    res.d3dCtx = d3dCtx_.Get();
    res.d2dDevice = d2dDevice_.Get();
    res.dw = dw_.Get();
    res.fBodyB = fBodyB_.Get();
    res.fSmall = fSmall_.Get();
    res.fSmallB = fSmallB_.Get();
    res.fTiny = fTiny_.Get();
    res.fIcon = fIcon_.Get();
    res.fIconS = fIconS_.Get();
    res.fIconL = fIconL_.Get();
    res.wicFactory = wicFactory_.Get();
    res.settings = &settings_;
    res.thumbCache = &thumbCache_;

    res.onCatalogSyncEnabled = [this](ViewerWindow* sender) {
        for (auto& v : viewers_) {
            if (v && v.get() != sender && !v->isClosed() && v->isCatalogSynced()) {
                v->SetCatalogSync(false, true);
            }
        }
    };
    res.onSyncCatalog = [this](const std::wstring& vFolder, const std::wstring& filePath, HWND fromViewer, bool bringUp) {
        if (vFolder.empty()) return;
        if (mode_ == ViewMode::Viewer) ExitViewer();
        const std::wstring normV = NormalizeDirPath(vFolder);
        if (ToLowerW(normV) == ToLowerW(NormalizeDirPath(currentFolder_))) {
            if (!filePath.empty()) {
                const std::wstring want = ToLowerW(NormalizeDirPath(filePath));
                bool found = false;
                for (int vi = 0; vi < static_cast<int>(visibleIndices_.size()); ++vi) {
                    if (ToLowerW(NormalizeDirPath(allEntries_[visibleIndices_[vi]].path)) == want) {
                        selectedVisIdx_ = vi;
                        EnsureGridItemVisible(vi);
                        found = true;
                        break;
                    }
                }
                if (!found) pendingSelectFile_ = filePath;
            }
            needsRepaint_ = true;
        } else {
            OpenFolder(normV, true, filePath, false);
        }
        if (bringUp && hwnd_) {
            if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
            const bool viewerTop = fromViewer && IsWindow(fromViewer) &&
                                   ((GetWindowLongPtrW(fromViewer, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
            HWND insertAfter = (!viewerTop && fromViewer && IsWindow(fromViewer)) ? fromViewer : HWND_TOP;
            SetWindowPos(hwnd_, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            Toast(L"ビューアの表示に同期しました", 1);
        }
    };
    res.onOpenSettings = [this]() {
        settingsOpen_ = true;
        if (hwnd_) {
            if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
            SetForegroundWindow(hwnd_);
        }
        needsRepaint_ = true;
    };
    res.onSpawnNewWindow = [this](const std::wstring& vFolder, int idx, bool slide) {
        SpawnViewerWindow(vFolder, idx, slide, false);
    };
    res.onRapidActivity = [this](bool rapidActive) {
        if (mode_ == ViewMode::Catalog) thumbEngine_.SetPaused(rapidActive);
    };
    res.onClosed = [this](ViewerWindow*) {
        needsRepaint_ = true;
    };

    auto vw = std::make_unique<ViewerWindow>(std::move(res));
    const int cascadeIdx = static_cast<int>(viewers_.size());
    const int winNo = nextViewerIndex_++;

    const bool sameAsCatalog = (ToLowerW(NormalizeDirPath(folder)) == ToLowerW(NormalizeDirPath(currentFolder_)));
    bool anySynced = false;
    for (const auto& v : viewers_) {
        if (v && !v->isClosed() && v->isCatalogSynced()) { anySynced = true; break; }
    }
    const bool startSync = autoCatalogSync && !startSlideshow && sameAsCatalog && !anySynced;

    std::vector<ImageEntry> entriesCopy = sameAsCatalog ? allEntries_ : std::vector<ImageEntry>{};
    std::vector<int> visCopy = sameAsCatalog ? visibleIndices_ : std::vector<int>{};

    if (!vw->Create(winNo, folder, std::move(entriesCopy), std::move(visCopy), visIdx, startSlideshow, cascadeIdx, startSync)) {
        return nullptr;
    }
    ViewerWindow* raw = vw.get();
    viewers_.push_back(std::move(vw));
    needsRepaint_ = true;
    return raw;
}

ViewerWindow* App::FindIdleLinkedViewer(const std::wstring& folder) {
    const std::wstring target = ToLowerW(NormalizeDirPath(folder));
    for (int i = static_cast<int>(viewers_.size()) - 1; i >= 0; --i) {
        auto& v = viewers_[i];
        if (v && !v->isClosed() && !v->isPlaying() && v->isCatalogSynced() &&
            ToLowerW(NormalizeDirPath(v->folder())) == target) {
            return v.get();
        }
    }
    return nullptr;
}

void App::PruneClosedViewers() {
    bool removed = false;
    for (auto it = viewers_.begin(); it != viewers_.end();) {
        if (!*it || (*it)->isClosed()) {
            it = viewers_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        if (viewers_.empty()) nextViewerIndex_ = 1;
        if (mode_ == ViewMode::Catalog) thumbEngine_.SetPaused(false);
        needsRepaint_ = true;
    }
}

void App::NotifyViewersSettingsChanged() {
    for (auto& v : viewers_) {
        if (v && !v->isClosed()) v->RefreshAfterSettingsChange();
    }
}

void App::SaveWindowPlacement() {
    if (!hwnd_) return;
    if (fullscreen_) {
        settings_.winMaximized = false;
        const RECT& r = preFsPlacement_.rcNormalPosition;
        settings_.winX = r.left;
        settings_.winY = r.top;
        settings_.winW = r.right - r.left;
        settings_.winH = r.bottom - r.top;
    } else {
        WINDOWPLACEMENT wp{sizeof(wp)};
        if (GetWindowPlacement(hwnd_, &wp)) {
            settings_.winMaximized = (wp.showCmd == SW_SHOWMAXIMIZED);
            settings_.winX = wp.rcNormalPosition.left;
            settings_.winY = wp.rcNormalPosition.top;
            settings_.winW = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
            settings_.winH = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
        }
    }
    if (!currentFolder_.empty()) settings_.lastFolder = currentFolder_;
}

void App::ApplyWindowIcons() {
    const UINT d = static_cast<UINT>(dpi_);
    HICON big = static_cast<HICON>(LoadImageW(hi_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                              GetSystemMetricsForDpi(SM_CXICON, d),
                                              GetSystemMetricsForDpi(SM_CYICON, d), 0));
    HICON sm = static_cast<HICON>(LoadImageW(hi_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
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

void App::UpdateDwmAttributes() {
    if (!hwnd_) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = (fullscreen_ || IsZoomed(hwnd_)) ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    COLORREF border = RGB(0x2C, 0x31, 0x40);
    DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

// ---------------------------------------------------------------------------
// Direct3D11 + Direct2D 1.3 + DirectWrite 初期化
// ---------------------------------------------------------------------------

bool App::InitGraphics() {
    D2D1_FACTORY_OPTIONS fopts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory6), &fopts,
                                 reinterpret_cast<void**>(d2dFactory_.ReleaseAndGetAddressOf())))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dw_.ReleaseAndGetAddressOf())))) {
        return false;
    }
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&wicFactory_));
    CreateTextFormats();
    return CreateSwapChainResources();
}

bool App::CreateSwapChainResources() {
    for (auto& v : viewers_) v->DiscardSwapChain();
    ClearGpuCaches();
    targetBmp_.Reset();
    accent_.Reset();
    brush_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    d3dCtx_.Reset();
    d3dDevice_.Reset();

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   levels, _countof(levels), D3D11_SDK_VERSION,
                                   &d3dDevice_, nullptr, &d3dCtx_);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               levels, _countof(levels), D3D11_SDK_VERSION,
                               &d3dDevice_, nullptr, &d3dCtx_);
    }
    if (FAILED(hr) || !d3dDevice_) return false;

    ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(d3dDevice_.As(&dxgiDev))) return false;
    if (FAILED(d2dFactory_->CreateDevice(dxgiDev.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDev->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) {
        return false;
    }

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

    hr = dxgiFactory->CreateSwapChainForHwnd(d3dDevice_.Get(), hwnd_, &desc, nullptr, nullptr, &swapChain_);
    if (FAILED(hr)) {
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = dxgiFactory->CreateSwapChainForHwnd(d3dDevice_.Get(), hwnd_, &desc, nullptr, nullptr, &swapChain_);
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

    // ビューア画像が表示中なら再アップロード
    if (mode_ == ViewMode::Viewer && viewerImg_) {
        if (viewerImg_->isSvg) {
            LoadViewerSvg(viewerImg_->svgBytes, viewerImg_->width, viewerImg_->height);
        } else if (!viewerImg_->frames.empty()) {
            const size_t fi = std::min(gifFrameIdx_, viewerImg_->frames.size() - 1);
            UploadViewerFrame(viewerImg_->frames[fi]);
        }
    }
    for (auto& v : viewers_) {
        if (v && !v->isClosed()) v->RecreateSwapChain(d3dDevice_.Get(), d3dCtx_.Get(), d2dDevice_.Get());
    }
    needsRepaint_ = true;
    return true;
}

void App::DiscardGraphics() {
    ClearGpuCaches();
    targetBmp_.Reset();
    accent_.Reset();
    brush_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    d3dCtx_.Reset();
    d3dDevice_.Reset();
    fTitle_.Reset(); fBody_.Reset(); fBodyB_.Reset(); fSmall_.Reset(); fSmallB_.Reset(); fTiny_.Reset(); fBig_.Reset();
    fIcon_.Reset(); fIconS_.Reset(); fIconXS_.Reset(); fIconL_.Reset();
    wicFactory_.Reset();
    dw_.Reset();
    d2dFactory_.Reset();
}

void App::ClearGpuCaches() {
    gpuThumbs_.clear();
    gpuThumbLru_.clear();
    gpuThumbSvgs_.clear();
    viewerBmp_.Reset();
    viewerSvg_.Reset();
}

void App::CreateTextFormats() {
    const wchar_t* iconFont = L"Segoe MDL2 Assets";
    {
        ComPtr<IDWriteFontCollection> fonts;
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(dw_->GetSystemFontCollection(&fonts)) &&
            SUCCEEDED(fonts->FindFamilyName(L"Segoe Fluent Icons", &idx, &exists)) && exists) {
            iconFont = L"Segoe Fluent Icons";
        }
    }

    auto make = [&](const wchar_t* fam, float sz, DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw_->CreateTextFormat(fam, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, sz, L"ja-jp", &out))) return;
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        ComPtr<IDWriteInlineObject> ell;
        if (SUCCEEDED(dw_->CreateEllipsisTrimmingSign(out.Get(), &ell))) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            out->SetTrimming(&trim, ell.Get());
        }
    };

    const wchar_t* ui = L"Segoe UI Variable Display";
    make(ui, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fTitle_);
    make(ui, 13.f, DWRITE_FONT_WEIGHT_NORMAL, fBody_);
    make(ui, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fBodyB_);
    make(ui, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, fSmall_);
    make(ui, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fSmallB_);
    make(ui, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fTiny_);
    make(ui, 17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fBig_);
    make(iconFont, 15.f, DWRITE_FONT_WEIGHT_NORMAL, fIcon_);
    make(iconFont, 12.f, DWRITE_FONT_WEIGHT_NORMAL, fIconS_);
    make(iconFont, 9.5f, DWRITE_FONT_WEIGHT_NORMAL, fIconXS_);
    make(iconFont, 38.f, DWRITE_FONT_WEIGHT_NORMAL, fIconL_);
}

// ---------------------------------------------------------------------------
// レイアウト計算
// ---------------------------------------------------------------------------

LayoutRects App::ComputeLayout() const {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    LayoutRects L;
    L.W = static_cast<float>(rc.right - rc.left) * 96.f / dpi_;
    L.H = static_cast<float>(rc.bottom - rc.top) * 96.f / dpi_;

    const float exifW = (exifOpen_ && L.W > 520.f) ? std::min(316.f, std::max(236.f, L.W * 0.28f)) : 0.f;

    if (mode_ == ViewMode::Viewer) {
        L.stage = RectF(0, 0, L.W - exifW, L.H);
        L.exif = (exifW > 0.f) ? RectF(L.W - exifW, 0, L.W, L.H) : RectF(0, 0, 0, 0);
        return L;
    }

    const float titleH = 46.f;
    const float statusH = 28.f;
    const float toolbarH = 38.f;
    const float splitW = 5.f;

    L.title = RectF(0, 0, L.W, titleH);
    L.status = RectF(0, L.H - statusH, L.W, L.H);

    const float bodyTop = titleH;
    const float bodyBot = std::max(bodyTop, L.H - statusH);
    const float gridRight = std::max(200.f, L.W - exifW);

    if (settings_.showTree && L.W > 540.f) {
        const float tw = std::clamp(static_cast<float>(settings_.treeWidth), 160.f, std::max(180.f, L.W * 0.45f));
        L.tree = RectF(0, bodyTop, tw, bodyBot);
        L.splitter = RectF(tw, bodyTop, tw + splitW, bodyBot);
        L.toolbar = RectF(tw + splitW, bodyTop, L.W, bodyTop + toolbarH);
        L.grid = RectF(tw + splitW, bodyTop + toolbarH, std::max(tw + splitW + 120.f, gridRight), bodyBot);
    } else {
        L.tree = RectF(0, 0, 0, 0);
        L.splitter = RectF(0, 0, 0, 0);
        L.toolbar = RectF(0, bodyTop, L.W, bodyTop + toolbarH);
        L.grid = RectF(0, bodyTop + toolbarH, gridRight, bodyBot);
    }
    L.exif = (exifW > 0.f && L.grid.right < L.W) ? RectF(L.grid.right, bodyTop + toolbarH, L.W, bodyBot)
                                                 : RectF(0, 0, 0, 0);
    return L;
}

GridMetrics App::ComputeGridMetrics(const LayoutRects& L) const {
    GridMetrics m;
    const float sbReserve = 14.f;
    const float availW = std::max(120.f, (L.grid.right - L.grid.left) - sbReserve);
    m.padX = 14.f;
    m.padY = 12.f;
    m.gap = 12.f;
    const float thumb = static_cast<float>(std::clamp(settings_.thumbSize, 80, 360));
    m.cellW = thumb + 16.f;
    m.cellH = thumb + 44.f;
    m.cols = std::max(1, static_cast<int>(std::floor((availW - m.padX * 2.f + m.gap) / (m.cellW + m.gap))));
    // 余白を均等にカード幅へ分配して美しく揃える（最大 +28px まで）
    const float extra = (availW - m.padX * 2.f - (m.cols * m.cellW + (m.cols - 1) * m.gap)) / m.cols;
    if (extra > 0.f) m.cellW += std::min(extra, 28.f);

    const int n = !visibleIndices_.empty()
                      ? static_cast<int>(visibleIndices_.size())
                      : (!scanner_.Running() ? static_cast<int>(subfolders_.size()) : 0);
    m.rows = (n + m.cols - 1) / m.cols;
    m.viewH = std::max(1.f, L.grid.bottom - L.grid.top);
    m.contentH = m.rows > 0 ? (m.padY * 2.f + m.rows * m.cellH + (m.rows - 1) * m.gap) : 0.f;
    return m;
}

void App::ClampScrolls(const LayoutRects& L) {
    const GridMetrics gm = ComputeGridMetrics(L);
    const float maxG = std::max(0.f, gm.contentH - gm.viewH);
    gridScroll_ = std::clamp(gridScroll_, 0.f, maxG);
    gridTargetScroll_ = std::clamp(gridTargetScroll_, 0.f, maxG);

    const float treeViewH = std::max(1.f, L.tree.bottom - L.tree.top);
    const float maxT = std::max(0.f, treeContentH_ - treeViewH);
    treeScroll_ = std::clamp(treeScroll_, 0.f, maxT);
}

void App::EnsureGridItemVisible(int visIdx) {
    const int n = !visibleIndices_.empty()
                      ? static_cast<int>(visibleIndices_.size())
                      : (!scanner_.Running() ? static_cast<int>(subfolders_.size()) : 0);
    if (visIdx < 0 || visIdx >= n) return;
    const LayoutRects L = ComputeLayout();
    const GridMetrics gm = ComputeGridMetrics(L);
    const int row = visIdx / gm.cols;
    const float y0 = gm.padY + row * (gm.cellH + gm.gap);
    const float y1 = y0 + gm.cellH;
    if (y0 < gridTargetScroll_) {
        gridTargetScroll_ = std::max(0.f, y0 - gm.padY);
    } else if (y1 > gridTargetScroll_ + gm.viewH) {
        gridTargetScroll_ = std::max(0.f, y1 - gm.viewH + gm.padY);
    }
    ClampScrolls(L);
}

// ---------------------------------------------------------------------------
// フォルダツリー
// ---------------------------------------------------------------------------

void App::RebuildTreeRoot() {
    treeNodes_.clear();

    // お気に入りセクション
    if (!settings_.favorites.empty()) {
        TreeNode hdr;
        hdr.label = L"お気に入り";
        hdr.isFavoriteHeader = true;
        hdr.expanded = true;
        treeNodes_.push_back(std::move(hdr));
        for (const auto& fav : settings_.favorites) {
            TreeNode fn;
            fn.path = NormalizeDirPath(fav);
            fn.label = FileNamePart(fn.path);
            fn.depth = 1;
            fn.isFavoriteItem = true;
            treeNodes_.push_back(std::move(fn));
        }
    }

    // ドライブ一覧
    for (const auto& drv : FolderNav::ListLogicalDrives()) {
        TreeNode n;
        n.path = NormalizeDirPath(drv);
        n.label = n.path;
        n.depth = 0;
        n.isDrive = true;
        n.hasChildren = true;
        treeNodes_.push_back(std::move(n));
    }
}

void App::RefreshFavoritesInTree() {
    // ツリーの展開状態を維持しつつお気に入りセクションだけ更新
    std::vector<std::wstring> expandedPaths;
    for (const auto& n : treeNodes_) {
        if (!n.isFavoriteHeader && !n.isFavoriteItem && n.expanded) {
            expandedPaths.push_back(ToLowerW(n.path));
        }
    }
    RebuildTreeRoot();
    if (!currentFolder_.empty()) ExpandTreeToFolder(currentFolder_);
}

void App::ToggleTreeNode(int treeIdx) {
    if (treeIdx < 0 || treeIdx >= static_cast<int>(treeNodes_.size())) return;
    TreeNode& node = treeNodes_[treeIdx];
    if (node.isFavoriteHeader || node.isFavoriteItem) return;

    if (node.expanded) {
        // 自分の子孫をすべて畳む
        const int baseDepth = node.depth;
        size_t end = static_cast<size_t>(treeIdx) + 1;
        while (end < treeNodes_.size() && treeNodes_[end].depth > baseDepth && !treeNodes_[end].isFavoriteHeader) {
            ++end;
        }
        treeNodes_.erase(treeNodes_.begin() + treeIdx + 1, treeNodes_.begin() + end);
        node.expanded = false;
        needsRepaint_ = true;
        return;
    }

    // 展開
    auto subs = FolderNav::ListSubdirectories(node.path);
    node.childrenLoaded = true;
    node.hasChildren = !subs.empty();
    if (subs.empty()) {
        node.expanded = false;
        needsRepaint_ = true;
        return;
    }

    std::vector<TreeNode> kids;
    kids.reserve(subs.size());
    const int childDepth = node.depth + 1;
    for (const auto& s : subs) {
        TreeNode c;
        c.path = NormalizeDirPath(s);
        c.label = FileNamePart(c.path);
        c.depth = childDepth;
        c.hasChildren = FolderNav::HasSubdirectories(c.path);
        kids.push_back(std::move(c));
    }
    node.expanded = true;
    treeNodes_.insert(treeNodes_.begin() + treeIdx + 1, kids.begin(), kids.end());
    needsRepaint_ = true;
}

void App::ExpandTreeToFolder(const std::wstring& dir) {
    if (dir.empty()) return;
    std::wstring clean = NormalizeDirPath(dir);
    // パス階層をルートから順に分解: C:\, C:\Photos, C:\Photos\Album ...
    std::vector<std::wstring> chain;
    std::wstring cur = clean;
    while (!cur.empty()) {
        chain.push_back(cur);
        std::wstring par = ParentDirPath(cur);
        if (par == cur) break;
        cur = par;
    }
    std::reverse(chain.begin(), chain.end());

    // ルートから目的フォルダの一つ手前まで展開
    for (size_t ci = 0; ci + 1 < chain.size(); ++ci) {
        const std::wstring want = ToLowerW(chain[ci]);
        int found = -1;
        for (int i = 0; i < static_cast<int>(treeNodes_.size()); ++i) {
            if (treeNodes_[i].isFavoriteHeader || treeNodes_[i].isFavoriteItem) continue;
            if (ToLowerW(treeNodes_[i].path) == want) {
                found = i;
                break;
            }
        }
        if (found < 0) break;
        if (!treeNodes_[found].expanded) ToggleTreeNode(found);
    }

    // 選択フォルダがツリー内で見えるようにスクロール
    treeContentH_ = 16.f + static_cast<float>(treeNodes_.size()) * 28.f;
    const std::wstring targetLower = ToLowerW(clean);
    for (int i = 0; i < static_cast<int>(treeNodes_.size()); ++i) {
        if (treeNodes_[i].isFavoriteHeader || treeNodes_[i].isFavoriteItem) continue;
        if (ToLowerW(treeNodes_[i].path) == targetLower) {
            const float y = 8.f + i * 28.f;
            const LayoutRects L = ComputeLayout();
            const float viewH = std::max(1.f, L.tree.bottom - L.tree.top);
            if (y < treeScroll_ || y + 28.f > treeScroll_ + viewH) {
                treeScroll_ = std::clamp(y - viewH * 0.5f, 0.f, std::max(0.f, treeContentH_ - viewH));
            }
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// フォルダ読み込み・フィルタ・兄弟フォルダ移動
// ---------------------------------------------------------------------------

void App::OpenFolder(const std::wstring& dir, bool recordHistory,
                     const std::wstring& selectFilePath, bool openInViewer) {
    if (dir.empty() || !IsDirectoryPath(dir)) {
        Toast(L"フォルダが見つかりません: " + dir, 2);
        return;
    }
    if (pathEditActive_) EndPathEdit(false);

    const std::wstring clean = NormalizeDirPath(dir);
    if (recordHistory) {
        if (historyPos_ < 0 || ToLowerW(history_[historyPos_]) != ToLowerW(clean)) {
            if (historyPos_ + 1 < static_cast<int>(history_.size())) {
                history_.erase(history_.begin() + historyPos_ + 1, history_.end());
            }
            history_.push_back(clean);
            if (history_.size() > 64) history_.erase(history_.begin());
            historyPos_ = static_cast<int>(history_.size()) - 1;
        }
    }

    currentFolder_ = clean;
    settings_.lastFolder = clean;
    pendingSelectFile_ = selectFilePath;
    pendingOpenViewer_ = openInViewer;
    gridScroll_ = gridTargetScroll_ = 0.f;
    selectedVisIdx_ = -1;

    ExpandTreeToFolder(clean);
    StartScan(clean);
    needsRepaint_ = true;
}

void App::StartScan(const std::wstring& dir) {
    ++scanGen_;
    hasFirstPartialScan_ = false;
    thumbEngine_.SetGeneration(scanGen_);
    preloadEngine_.Clear();
    allEntries_.clear();
    visibleIndices_.clear();
    subfolders_.clear();
    excludedCount_ = 0;
    selectedSubfolderIdx_ = -1;
    viewerBmp_.Reset();
    viewerSvg_.Reset();
    viewerImg_.reset();
    loadedViewerKey_ = 0;

    const bool needDims =
        (settings_.filterEnabled && (settings_.minWidth > 0 || settings_.minHeight > 0)) ||
        (settings_.sortField == SortField::Resolution);
    scanner_.Start(hwnd_, dir, settings_, needDims, scanGen_);
    needsRepaint_ = true;
}

void App::OnScanUpdate(bool isDone) {
    ScanResult res;
    if (!scanner_.TakeResult(res)) return;
    if (res.cancelled || res.generation != scanGen_) return;

    const bool firstArrival = !hasFirstPartialScan_;
    hasFirstPartialScan_ = true;

    std::wstring keepPath;
    if (!firstArrival) {
        int cur = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
        if (cur >= 0 && cur < static_cast<int>(visibleIndices_.size())) {
            keepPath = ToLowerW(allEntries_[visibleIndices_[cur]].path);
        }
    }

    allEntries_ = std::move(res.allEntries);
    if (!res.isPartial) {
        subfolders_ = std::move(res.subfolders);
    }
    FolderNav::FilterAndSort(allEntries_, settings_, visibleIndices_, excludedCount_);

    int targetVis = visibleIndices_.empty() ? -1 : 0;
    const std::wstring want = !pendingSelectFile_.empty()
                                  ? ToLowerW(NormalizeDirPath(pendingSelectFile_))
                                  : keepPath;
    if (!want.empty()) {
        for (int vi = 0; vi < static_cast<int>(visibleIndices_.size()); ++vi) {
            if (ToLowerW(NormalizeDirPath(allEntries_[visibleIndices_[vi]].path)) == want) {
                targetVis = vi;
                break;
            }
        }
    }

    selectedVisIdx_ = targetVis;
    if (visibleIndices_.empty() && !subfolders_.empty()) {
        selectedSubfolderIdx_ = std::clamp(selectedSubfolderIdx_ < 0 ? 0 : selectedSubfolderIdx_,
                                           0, static_cast<int>(subfolders_.size()) - 1);
    } else {
        selectedSubfolderIdx_ = -1;
    }
    if (firstArrival) EnsureGridItemVisible(selectedVisIdx_ >= 0 ? selectedVisIdx_ : selectedSubfolderIdx_);

    // 同じフォルダを表示中の別ウィンドウへも段階スキャン結果を自動同期
    const std::wstring curLower = ToLowerW(NormalizeDirPath(currentFolder_));
    for (auto& v : viewers_) {
        if (v && !v->isClosed() && ToLowerW(NormalizeDirPath(v->folder())) == curLower) {
            v->SetImageList(currentFolder_, allEntries_, visibleIndices_, std::max(0, targetVis), true);
        }
    }

    const bool wantViewer = pendingOpenViewer_ || (mode_ == ViewMode::Viewer);
    if (wantViewer && targetVis >= 0) {
        if (mode_ != ViewMode::Viewer || firstArrival) {
            const bool startSlide = pendingStartSlideshow_;
            pendingOpenViewer_ = false;
            pendingStartSlideshow_ = false;
            if (!pendingSelectFile_.empty() && want == ToLowerW(NormalizeDirPath(allEntries_[visibleIndices_[targetVis]].path))) {
                pendingSelectFile_.clear();
            }
            EnterViewer(targetVis, true, startSlide);
        } else {
            viewerVisIdx_ = targetVis;
            if (pendingPreloadAt_ == 0.0) RequestPreloadAround(viewerVisIdx_, lastTravelDir_);
        }
    } else if (isDone) {
        pendingSelectFile_.clear();
        pendingOpenViewer_ = false;
        pendingStartSlideshow_ = false;
        if (wantViewer && targetVis < 0) {
            ExitViewer();
            Toast(L"表示できる画像がありません（フィルタ条件も確認してください）", 2);
        }
    }

    needsRepaint_ = true;
}

void App::ApplyFilterAndSort(bool keepSelection) {
    std::wstring prevPath;
    if (keepSelection) {
        int cur = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
        if (cur >= 0 && cur < static_cast<int>(visibleIndices_.size())) {
            prevPath = ToLowerW(allEntries_[visibleIndices_[cur]].path);
        }
    }

    FolderNav::FilterAndSort(allEntries_, settings_, visibleIndices_, excludedCount_);

    int newVis = visibleIndices_.empty() ? -1 : 0;
    if (!prevPath.empty()) {
        for (int vi = 0; vi < static_cast<int>(visibleIndices_.size()); ++vi) {
            if (ToLowerW(allEntries_[visibleIndices_[vi]].path) == prevPath) {
                newVis = vi;
                break;
            }
        }
    }

    selectedVisIdx_ = newVis;
    if (visibleIndices_.empty() && subfolders_.empty() && !scanner_.Running() && !currentFolder_.empty()) {
        subfolders_ = FolderNav::BuildSubfolderCards(currentFolder_, settings_, nullptr, 0.15);
    }
    if (visibleIndices_.empty() && !subfolders_.empty()) {
        selectedSubfolderIdx_ = std::clamp(selectedSubfolderIdx_ < 0 ? 0 : selectedSubfolderIdx_,
                                           0, static_cast<int>(subfolders_.size()) - 1);
    } else {
        selectedSubfolderIdx_ = -1;
    }
    if (mode_ == ViewMode::Viewer) {
        if (newVis >= 0) SetViewerIndex(newVis, lastTravelDir_);
        else ExitViewer();
    } else {
        EnsureGridItemVisible(selectedVisIdx_ >= 0 ? selectedVisIdx_ : selectedSubfolderIdx_);
    }
    NotifyViewersSettingsChanged();
    needsRepaint_ = true;
}

void App::MoveSiblingFolder(int delta) {
    if (currentFolder_.empty()) return;
    const std::wstring nextDir = FolderNav::FindNextImageFolder(currentFolder_, delta, settings_);
    if (nextDir.empty()) {
        Toast(delta > 0 ? L"これ以上先の画像フォルダはありません" : L"これ以上前の画像フォルダはありません", 0);
        return;
    }
    const bool stayInViewer = (mode_ == ViewMode::Viewer);
    Toast((delta > 0 ? L"次のフォルダ: " : L"前のフォルダ: ") + FileNamePart(nextDir), 0);
    OpenFolder(nextDir, true, L"", stayInViewer);
}

void App::NavigateHistory(int delta) {
    int np = historyPos_ + delta;
    if (np < 0 || np >= static_cast<int>(history_.size())) return;
    historyPos_ = np;
    OpenFolder(history_[historyPos_], false, L"", mode_ == ViewMode::Viewer);
}

void App::NavigateUpFolder() {
    std::wstring par = ParentDirPath(currentFolder_);
    if (!par.empty() && ToLowerW(par) != ToLowerW(currentFolder_)) {
        OpenFolder(par, true, L"", false);
    }
}

void App::PickFolderDialog() {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"開くフォルダを選択");
    if (!currentFolder_.empty()) {
        ComPtr<IShellItem> curItem;
        if (SUCCEEDED(SHCreateItemFromParsingName(currentFolder_.c_str(), nullptr, IID_PPV_ARGS(&curItem)))) {
            dlg->SetFolder(curItem.Get());
        }
    }
    if (SUCCEEDED(dlg->Show(hwnd_))) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                std::wstring chosen = p;
                CoTaskMemFree(p);
                OpenFolder(chosen, true, L"", false);
            }
        }
    }
}

void App::BeginPathEdit() {
    if (mode_ != ViewMode::Catalog) return;
    if (pathEditRc_.right - pathEditRc_.left < 40.f) {
        // タイトルバーが非常に狭い場合はフォルダ選択ダイアログにフォールバック
        PickFolderDialog();
        return;
    }

    if (!pathEditBrush_) {
        pathEditBrush_ = CreateSolidBrush(RGB(0x18, 0x1C, 0x28));
    }
    if (!pathEditFont_) {
        const int fh = -static_cast<int>(std::lround(12.5f * dpi_ / 96.f));
        pathEditFont_ = CreateFontW(fh, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Yu Gothic UI");
    }
    if (!pathEditHwnd_) {
        pathEditHwnd_ = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            0, 0, 100, 24,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kInlinePathEditId)), hi_, nullptr);
        if (!pathEditHwnd_) return;
        SendMessageW(pathEditHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(pathEditFont_), FALSE);
        oldPathEditProc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(pathEditHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InlinePathEditProc)));
        SetPropW(pathEditHwnd_, L"ViXR_OldProc", reinterpret_cast<HANDLE>(oldPathEditProc_));
    }

    pathEditActive_ = true;
    UpdatePathEditLayout();
    SetWindowTextW(pathEditHwnd_, currentFolder_.c_str());
    ShowWindow(pathEditHwnd_, SW_SHOW);
    SetFocus(pathEditHwnd_);
    SendMessageW(pathEditHwnd_, EM_SETSEL, 0, -1);
    needsRepaint_ = true;
}

void App::UpdatePathEditLayout() {
    if (!pathEditHwnd_ || !pathEditActive_) return;
    const float s = dpi_ / 96.f;
    const int x = static_cast<int>(std::lround((pathEditRc_.left + 4.f) * s));
    const int y = static_cast<int>(std::lround((pathEditRc_.top + 5.f) * s));
    const int w = std::max(40, static_cast<int>(std::lround((pathEditRc_.right - pathEditRc_.left - 8.f) * s)));
    const int h = std::max(18, static_cast<int>(std::lround((pathEditRc_.bottom - pathEditRc_.top - 10.f) * s)));
    MoveWindow(pathEditHwnd_, x, y, w, h, TRUE);
}

void App::EndPathEdit(bool commit) {
    if (!pathEditActive_) return;
    pathEditActive_ = false;
    std::wstring input;
    if (pathEditHwnd_) {
        if (commit) {
            int len = GetWindowTextLengthW(pathEditHwnd_);
            input.resize(static_cast<size_t>(len) + 1, L'\0');
            int got = GetWindowTextW(pathEditHwnd_, input.data(), len + 1);
            input.resize(static_cast<size_t>(std::max(0, got)));
        }
        ShowWindow(pathEditHwnd_, SW_HIDE);
    }
    SetFocus(hwnd_);
    needsRepaint_ = true;

    if (commit) {
        // 前後の空白や引用符をトリム
        while (!input.empty() && (input.front() == L' ' || input.front() == L'"')) input.erase(input.begin());
        while (!input.empty() && (input.back() == L' ' || input.back() == L'"')) input.pop_back();
        if (input.empty()) return;
        if (IsDirectoryPath(input)) {
            OpenFolder(input, true, L"", false);
        } else if (IsFilePath(input)) {
            OpenFolder(ParentDirPath(input), true, input, true);
        } else {
            Toast(L"指定されたパスが見つかりません", 2);
        }
    }
}

// ---------------------------------------------------------------------------
// ビューア・スライドショー・先読み
// ---------------------------------------------------------------------------

void App::EnterViewer(int visIdx, bool forceNewWindow, bool startSlideshow) {
    if (visibleIndices_.empty()) return;
    if (pathEditActive_) EndPathEdit(false);
    visIdx = std::clamp(visIdx, 0, static_cast<int>(visibleIndices_.size()) - 1);

    if (settings_.viewerSeparateWindow) {
        if (!forceNewWindow && !startSlideshow) {
            if (ViewerWindow* idle = FindIdleLinkedViewer(currentFolder_)) {
                idle->ShowIndex(visIdx, 1, false);
                idle->FocusWindow();
                return;
            }
        }
        SpawnViewerWindow(currentFolder_, visIdx, startSlideshow, !forceNewWindow && !startSlideshow);
        return;
    }

    // 同一ウィンドウモード
    mode_ = ViewMode::Viewer;
    thumbEngine_.SetPaused(true);
    selectedVisIdx_ = visIdx;
    lastOsdActivity_ = -10.0;
    osdAlpha_ = 0.f;
    lastViewerFlipAt_ = -10.0;
    pendingPreloadAt_ = 0.0;
    SetViewerIndex(visIdx, 1, false);
    if (startSlideshow && !slideshowPlaying_) ToggleSlideshow();
    needsRepaint_ = true;
}

void App::ExitViewer() {
    if (mode_ == ViewMode::Catalog) return;
    slideshowPlaying_ = false;
    pendingPreloadAt_ = 0.0;
    mode_ = ViewMode::Catalog;
    thumbEngine_.SetPaused(false);
    if (viewerVisIdx_ >= 0 && viewerVisIdx_ < static_cast<int>(visibleIndices_.size())) {
        selectedVisIdx_ = viewerVisIdx_;
    }
    EnsureGridItemVisible(selectedVisIdx_);
    needsRepaint_ = true;
}

void App::ResetViewerTransform() {
    zoom_ = 1.0f;
    customZoom_ = false;
    panX_ = 0.f;
    panY_ = 0.f;
    viewRotDeg_ = 0;
    viewFlipH_ = false;
}

void App::SetViewerIndex(int newVisIdx, int travelDir, bool isRapidRepeat) {
    if (visibleIndices_.empty()) return;
    const int n = static_cast<int>(visibleIndices_.size());
    newVisIdx = std::clamp(newVisIdx, 0, n - 1);
    viewerVisIdx_ = newVisIdx;
    selectedVisIdx_ = newVisIdx;
    lastTravelDir_ = (travelDir >= 0) ? 1 : -1;
    ++viewerGen_;
    ResetViewerTransform();
    gifFrameIdx_ = 0;
    gifNextFrameAt_ = 0.0;
    now_ = NowSec();
    viewerWaitSince_ = now_;
    if (slideshowPlaying_) slideshowNextAt_ = now_ + settings_.slideshowIntervalSec;

    const bool rapid = isRapidRepeat || (now_ - lastViewerFlipAt_ < 0.11);
    lastViewerFlipAt_ = now_;

    const ImageEntry& curE = allEntries_[visibleIndices_[viewerVisIdx_]];
    if (rapid) {
        SyncCurrentViewerImage();
        pendingPreloadAt_ = now_ + 0.065;
        if (!viewerBmp_ && !viewerSvg_ && preloadEngine_.ActiveDecodeCount() == 0) {
            preloadEngine_.UpdateTargets(viewerGen_, {PreloadTarget{curE.cacheKey, curE.path, 0}});
        } else {
            preloadEngine_.CancelQueued(viewerGen_, curE.cacheKey);
        }
    } else {
        pendingPreloadAt_ = 0.0;
        RequestPreloadAround(viewerVisIdx_, lastTravelDir_);
        SyncCurrentViewerImage();
    }
    needsRepaint_ = true;
}

void App::StepViewer(int delta, bool isRapidRepeat) {
    if (visibleIndices_.empty()) return;
    const int n = static_cast<int>(visibleIndices_.size());
    int next = viewerVisIdx_ + delta;
    if (next < 0) {
        if (settings_.slideshowLoop) next = n - 1;
        else { next = 0; Toast(L"先頭の画像です", 0); }
    } else if (next >= n) {
        if (settings_.slideshowLoop) next = 0;
        else { next = n - 1; Toast(L"末尾の画像です", 0); }
    }
    SetViewerIndex(next, delta >= 0 ? 1 : -1, isRapidRepeat);
}

void App::JumpViewer(int dir, bool isRapidRepeat) {
    if (visibleIndices_.empty()) return;
    const int step = std::max(1, settings_.jumpStep);
    const int n = static_cast<int>(visibleIndices_.size());
    int next = viewerVisIdx_ + (dir >= 0 ? step : -step);
    if (next < 0) next = 0;
    if (next >= n) next = n - 1;
    SetViewerIndex(next, dir >= 0 ? 1 : -1, isRapidRepeat);
}

void App::ToggleSlideshow() {
    if (visibleIndices_.empty()) return;
    if (mode_ != ViewMode::Viewer) {
        EnterViewer(selectedVisIdx_ >= 0 ? selectedVisIdx_ : 0, true, true);
        return;
    }
    slideshowPlaying_ = !slideshowPlaying_;
    slideshowNextAt_ = now_ + settings_.slideshowIntervalSec;
    Toast(slideshowPlaying_ ? L"スライドショー再生開始" : L"スライドショー一時停止", 0);
    needsRepaint_ = true;
}

void App::ToggleFullscreen() {
    if (!hwnd_) return;
    if (!fullscreen_) {
        preFsStyle_ = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
        GetWindowPlacement(hwnd_, &preFsPlacement_);
        HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        fullscreen_ = true;
        SetWindowLongPtrW(hwnd_, GWL_STYLE, (preFsStyle_ & ~WS_THICKFRAME) | WS_POPUP);
        SetWindowPos(hwnd_, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        fullscreen_ = false;
        SetWindowLongPtrW(hwnd_, GWL_STYLE, preFsStyle_);
        SetWindowPlacement(hwnd_, &preFsPlacement_);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    UpdateDwmAttributes();
    needsRepaint_ = true;
}

void App::RequestPreloadAround(int centerVisIdx, int travelDir) {
    if (visibleIndices_.empty()) return;
    const int n = static_cast<int>(visibleIndices_.size());
    const int d = (travelDir >= 0) ? 1 : -1;
    const int j = std::max(1, settings_.jumpStep);

    // 進行方向＋逆方向＋ジャンプめくり先を優先度付きで先読み
    const int offsets[] = {0, d, -d, 2 * d, j * d, -j * d, 3 * d, -2 * d};
    std::vector<PreloadTarget> targets;
    std::vector<int> seen;
    int prio = 0;
    for (int off : offsets) {
        int idx = centerVisIdx + off;
        if (idx < 0 || idx >= n) {
            if (settings_.slideshowLoop && std::abs(off) <= 2) {
                idx = ((idx % n) + n) % n;
            } else {
                continue;
            }
        }
        if (std::find(seen.begin(), seen.end(), idx) != seen.end()) continue;
        seen.push_back(idx);
        const ImageEntry& e = allEntries_[visibleIndices_[idx]];
        targets.push_back(PreloadTarget{e.cacheKey, e.path, prio++});
    }
    preloadEngine_.UpdateTargets(viewerGen_, targets);
}

bool App::UploadViewerFrame(const DecodedBitmap& bmp) {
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

bool App::LoadViewerSvg(const std::vector<uint8_t>& bytes, int w, int h) {
    viewerSvg_.Reset();
    if (!dc_ || bytes.empty()) return false;
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (!st) return false;
    const D2D1_SIZE_F vp = SizeF(static_cast<float>(std::max(1, w)), static_cast<float>(std::max(1, h)));
    HRESULT hr = dc_->CreateSvgDocument(st.Get(), vp, &viewerSvg_);
    return SUCCEEDED(hr) && viewerSvg_ != nullptr;
}

void App::SyncCurrentViewerImage() {
    if (mode_ != ViewMode::Viewer || viewerVisIdx_ < 0 || viewerVisIdx_ >= static_cast<int>(visibleIndices_.size())) return;
    ImageEntry& e = allEntries_[visibleIndices_[viewerVisIdx_]];
    if (loadedViewerKey_ == e.cacheKey && (viewerBmp_ || viewerSvg_ || (viewerImg_ && viewerImg_->failed))) return;

    DecodedImagePtr img = preloadEngine_.Get(e.cacheKey);
    if (!img) {
        if (loadedViewerKey_ != e.cacheKey) {
            viewerBmp_.Reset();
            viewerSvg_.Reset();
            viewerImg_.reset();
        }
        return;
    }

    loadedViewerKey_ = e.cacheKey;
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
            if (!LoadViewerSvg(img->svgBytes, img->width, img->height)) {
                img->failed = true;
                img->error = L"SVG の描画リソース生成に失敗しました";
            }
        } else if (!img->frames.empty()) {
            gifFrameIdx_ = 0;
            if (!UploadViewerFrame(img->frames[0])) {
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
// GPU サムネイルキャッシュ
// ---------------------------------------------------------------------------

ID2D1Bitmap1* App::GetOrUploadGpuThumb(uint64_t key, const DecodedBitmapPtr& bmp) {
    if (!dc_ || !bmp || bmp->pixels.empty()) return nullptr;
    auto it = gpuThumbs_.find(key);
    if (it != gpuThumbs_.end()) {
        gpuThumbLru_.splice(gpuThumbLru_.begin(), gpuThumbLru_, it->second.lruIt);
        return it->second.bmp.Get();
    }

    ComPtr<ID2D1Bitmap1> d2dBmp;
    D2D1_BITMAP_PROPERTIES1 bp = BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc_->CreateBitmap(SizeU(static_cast<UINT32>(bmp->width), static_cast<UINT32>(bmp->height)),
                                 bmp->pixels.data(), static_cast<UINT32>(bmp->width) * 4, &bp, &d2dBmp))) {
        return nullptr;
    }

    gpuThumbLru_.push_front(key);
    gpuThumbs_[key] = GpuThumbEntry{d2dBmp, gpuThumbLru_.begin()};
    while (gpuThumbs_.size() > 380 && !gpuThumbLru_.empty()) {
        uint64_t v = gpuThumbLru_.back();
        gpuThumbLru_.pop_back();
        gpuThumbs_.erase(v);
    }
    return d2dBmp.Get();
}

ID2D1SvgDocument* App::GetOrCreateThumbSvg(uint64_t key, const std::wstring& path) {
    if (!dc_) return nullptr;
    auto it = gpuThumbSvgs_.find(key);
    if (it != gpuThumbSvgs_.end()) return it->second.Get();

    if (gpuThumbSvgs_.size() > 64) gpuThumbSvgs_.clear();

    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(h, &li) || li.QuadPart <= 0 || li.QuadPart > 8 * 1024 * 1024) {
        CloseHandle(h);
        return nullptr;
    }
    std::vector<uint8_t> buf(static_cast<size_t>(li.QuadPart));
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr);
    CloseHandle(h);
    if (!ok || got != buf.size()) return nullptr;

    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(buf.data(), static_cast<UINT>(buf.size())));
    if (!st) return nullptr;

    ComPtr<ID2D1SvgDocument> doc;
    int w = 512, h2 = 512;
    ImageDecoder::ReadImageDimensions(nullptr, path, w, h2);
    if (FAILED(dc_->CreateSvgDocument(st.Get(), SizeF(static_cast<float>(w), static_cast<float>(h2)), &doc))) {
        return nullptr;
    }
    gpuThumbSvgs_[key] = doc;
    return doc.Get();
}

// ---------------------------------------------------------------------------
// 簡易ファイル操作（Phase 2）
// ---------------------------------------------------------------------------

void App::DeleteCurrentOrSelected() {
    const int vis = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
    if (vis < 0 || vis >= static_cast<int>(visibleIndices_.size())) return;
    const int entryIdx = visibleIndices_[vis];
    const ImageEntry entry = allEntries_[entryIdx];

    if (settings_.confirmDelete) {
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

    preloadEngine_.Invalidate(entry.cacheKey);
    gpuThumbs_.erase(entry.cacheKey);
    gpuThumbSvgs_.erase(entry.cacheKey);
    allEntries_.erase(allEntries_.begin() + entryIdx);

    FolderNav::FilterAndSort(allEntries_, settings_, visibleIndices_, excludedCount_);
    const int n = static_cast<int>(visibleIndices_.size());
    if (n == 0) {
        selectedVisIdx_ = -1;
        if (mode_ == ViewMode::Viewer) ExitViewer();
    } else {
        const int nextVis = std::clamp(vis, 0, n - 1);
        selectedVisIdx_ = nextVis;
        if (mode_ == ViewMode::Viewer) SetViewerIndex(nextVis, 1);
        else EnsureGridItemVisible(nextVis);
    }
    Toast(L"ゴミ箱へ移動しました: " + entry.name, 1);
    needsRepaint_ = true;
}

void App::RenameCurrentOrSelected() {
    const int vis = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
    if (vis < 0 || vis >= static_cast<int>(visibleIndices_.size())) return;
    const int entryIdx = visibleIndices_[vis];
    ImageEntry& e = allEntries_[entryIdx];

    std::wstring newName = e.name;
    if (!ShowDarkInputDialog(hwnd_, hi_, L"名前の変更", L"新しいファイル名を入力してください:", newName)) return;
    if (newName.empty() || newName == e.name) return;
    if (newName.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) {
        Toast(L"ファイル名に使えない文字が含まれています", 2);
        return;
    }

    const std::wstring dir = ParentDirPath(e.path);
    const std::wstring newPath = (dir.back() == L'\\') ? (dir + newName) : (dir + L"\\" + newName);
    if (!MoveFileW(e.path.c_str(), newPath.c_str())) {
        Toast(L"名前を変更できませんでした（同名のファイルがある可能性があります）", 2);
        return;
    }

    preloadEngine_.Invalidate(e.cacheKey);
    e.path = newPath;
    e.name = newName;
    e.ext = ImageDecoder::ExtractExtLower(newName);
    e.cacheKey = HashKey(e.path, e.mtime, e.fileSize);
    ApplyFilterAndSort(true);
    Toast(L"名前を変更しました: " + newName, 1);
}

void App::CopyTextToClipboard(const std::wstring& text) {
    if (text.empty() || !OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(hMem)) {
            std::memcpy(p, text.c_str(), bytes);
            GlobalUnlock(hMem);
            if (!SetClipboardData(CF_UNICODETEXT, hMem)) GlobalFree(hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
    Toast(L"パスをコピーしました", 1);
}

void App::CopySelectedPathToClipboard() {
    const int vis = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
    std::wstring text = (vis >= 0 && vis < static_cast<int>(visibleIndices_.size()))
                            ? allEntries_[visibleIndices_[vis]].path
                            : currentFolder_;
    CopyTextToClipboard(text);
}

void App::CopySelectedImageToClipboard() {
    const int vis = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
    if (vis < 0 || vis >= static_cast<int>(visibleIndices_.size())) return;
    const ImageEntry& e = allEntries_[visibleIndices_[vis]];

    DecodedImagePtr img = preloadEngine_.Get(e.cacheKey);
    if (!img) {
        WicThreadContext wic;
        img = ImageDecoder::DecodeFullImage(wic.factory(), e.path, 8192);
    }
    if (!img || img->failed || img->frames.empty()) {
        CopySelectedPathToClipboard();
        return;
    }

    const DecodedBitmap& f = img->frames[0];
    const size_t pxBytes = static_cast<size_t>(f.width) * f.height * 4;
    const size_t totalBytes = sizeof(BITMAPINFOHEADER) + pxBytes;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, totalBytes);
    if (!hMem) return;
    auto* dst = static_cast<uint8_t*>(GlobalLock(hMem));
    if (!dst) {
        GlobalFree(hMem);
        return;
    }
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih);
    bih.biWidth = f.width;
    bih.biHeight = f.height; // bottom-up DIB
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    std::memcpy(dst, &bih, sizeof(bih));
    uint8_t* outPx = dst + sizeof(bih);
    for (int y = 0; y < f.height; ++y) {
        const uint8_t* srcRow = f.pixels.data() + static_cast<size_t>(f.height - 1 - y) * f.width * 4;
        std::memcpy(outPx + static_cast<size_t>(y) * f.width * 4, srcRow, static_cast<size_t>(f.width) * 4);
    }
    GlobalUnlock(hMem);

    if (OpenClipboard(hwnd_)) {
        EmptyClipboard();
        if (!SetClipboardData(CF_DIB, hMem)) GlobalFree(hMem);
        CloseClipboard();
        Toast(L"画像をクリップボードにコピーしました", 1);
    } else {
        GlobalFree(hMem);
    }
}

void App::RevealSelectedInExplorer() {
    const int vis = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
    std::wstring path = (vis >= 0 && vis < static_cast<int>(visibleIndices_.size()))
                            ? allEntries_[visibleIndices_[vis]].path
                            : currentFolder_;
    if (path.empty()) return;
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str());
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
    }
}

void App::ShowFolderContextMenu(POINT screenPt, const std::wstring& folderPath) {
    if (folderPath.empty()) return;
    enum {
        CMD_OPEN_HERE = 1,
        CMD_OPEN_VIEWER,
        CMD_START_SLIDE,
        CMD_EXPLORER_OPEN,
        CMD_COPY_FOLDER_PATH,
        CMD_TOGGLE_FOLDER_FAV,
    };

    const bool isFav = settings_.IsFavorite(folderPath);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CMD_OPEN_HERE, L"このフォルダを開く");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_OPEN_VIEWER,
                settings_.viewerSeparateWindow ? L"ビューアで開く（別ウィンドウ）" : L"ビューアで開く");
    AppendMenuW(menu, MF_STRING, CMD_START_SLIDE,
                settings_.viewerSeparateWindow ? L"スライドショー開始（別ウィンドウ）" : L"スライドショー開始");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXPLORER_OPEN, L"エクスプローラーで開く");
    AppendMenuW(menu, MF_STRING, CMD_COPY_FOLDER_PATH, L"パスをコピー");
    AppendMenuW(menu, MF_STRING | (isFav ? MF_CHECKED : 0), CMD_TOGGLE_FOLDER_FAV, L"お気に入り登録");

    const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                      screenPt.x, screenPt.y, 0, hwnd_, nullptr));
    DestroyMenu(menu);

    switch (cmd) {
    case CMD_OPEN_HERE:
        OpenFolder(folderPath, true, L"", false);
        break;
    case CMD_OPEN_VIEWER:
        if (settings_.viewerSeparateWindow) {
            SpawnViewerWindow(folderPath, 0, false);
        } else {
            pendingStartSlideshow_ = false;
            OpenFolder(folderPath, true, L"", true);
        }
        break;
    case CMD_START_SLIDE:
        if (settings_.viewerSeparateWindow) {
            SpawnViewerWindow(folderPath, 0, true);
        } else {
            pendingStartSlideshow_ = true;
            OpenFolder(folderPath, true, L"", true);
        }
        break;
    case CMD_EXPLORER_OPEN:
        ShellExecuteW(hwnd_, L"open", folderPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_COPY_FOLDER_PATH:
        CopyTextToClipboard(folderPath);
        break;
    case CMD_TOGGLE_FOLDER_FAV: {
        bool added = settings_.ToggleFavorite(folderPath);
        settings_.Save();
        RefreshFavoritesInTree();
        Toast(added ? L"お気に入りに登録しました" : L"お気に入りから解除しました", 1);
        needsRepaint_ = true;
        break;
    }
    }
}

void App::ShowContextMenu(POINT screenPt, int visIdx) {
    if (visIdx >= 0 && visIdx < static_cast<int>(visibleIndices_.size())) {
        selectedVisIdx_ = visIdx;
        needsRepaint_ = true;
    }

    enum {
        CMD_OPEN_VIEWER = 1,
        CMD_OPEN_NEW_WIN,
        CMD_START_SLIDE,
        CMD_EXIF,
        CMD_COPY_IMAGE,
        CMD_COPY_PATH,
        CMD_REVEAL,
        CMD_RENAME,
        CMD_DELETE,
        CMD_TOGGLE_FILTER,
        CMD_TOGGLE_FAV,
    };

    HMENU menu = CreatePopupMenu();
    const bool hasItem = (visIdx >= 0 && visIdx < static_cast<int>(visibleIndices_.size()));
    if (hasItem) {
        if (mode_ == ViewMode::Catalog) {
            AppendMenuW(menu, MF_STRING, CMD_OPEN_VIEWER, L"ビューアで開く\tEnter");
            if (settings_.viewerSeparateWindow) {
                AppendMenuW(menu, MF_STRING, CMD_OPEN_NEW_WIN, L"新しいウィンドウで開く\tShift+Enter");
            }
        }
        AppendMenuW(menu, MF_STRING, CMD_START_SLIDE,
                    settings_.viewerSeparateWindow ? L"新しいスライドショーを開く" : (slideshowPlaying_ ? L"スライドショーを一時停止\tSpace" : L"スライドショー再生\tSpace"));
        AppendMenuW(menu, MF_STRING | (exifOpen_ ? MF_CHECKED : 0), CMD_EXIF, L"EXIF / 詳細情報\tE");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CMD_COPY_IMAGE, L"画像をコピー\tCtrl+C");
        AppendMenuW(menu, MF_STRING, CMD_COPY_PATH, L"パスをコピー");
        AppendMenuW(menu, MF_STRING, CMD_REVEAL, L"エクスプローラーで表示");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CMD_RENAME, L"名前の変更\tF2");
        AppendMenuW(menu, MF_STRING, CMD_DELETE, L"ゴミ箱へ移動\tDel");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING | (settings_.filterEnabled ? MF_CHECKED : 0), CMD_TOGGLE_FILTER, L"小さい画像の除外フィルタ\tF");
    AppendMenuW(menu, MF_STRING | (settings_.IsFavorite(currentFolder_) ? MF_CHECKED : 0), CMD_TOGGLE_FAV, L"このフォルダをお気に入り登録");

    const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                      screenPt.x, screenPt.y, 0, hwnd_, nullptr));
    DestroyMenu(menu);

    switch (cmd) {
    case CMD_OPEN_VIEWER:   EnterViewer(visIdx, false, false); break;
    case CMD_OPEN_NEW_WIN:  EnterViewer(visIdx, true, false); break;
    case CMD_START_SLIDE:   EnterViewer(visIdx, true, true); break;
    case CMD_EXIF:          HandleHotClick(H_EXIF_TOGGLE); break;
    case CMD_COPY_IMAGE:    CopySelectedImageToClipboard(); break;
    case CMD_COPY_PATH:     CopySelectedPathToClipboard(); break;
    case CMD_REVEAL:        RevealSelectedInExplorer(); break;
    case CMD_RENAME:        RenameCurrentOrSelected(); break;
    case CMD_DELETE:        DeleteCurrentOrSelected(); break;
    case CMD_TOGGLE_FILTER: HandleHotClick(H_FILTER_PILL); break;
    case CMD_TOGGLE_FAV:    HandleHotClick(H_FAV_STAR); break;
    }
}

// ---------------------------------------------------------------------------
// 入力イベント＆コマンド処理
// ---------------------------------------------------------------------------

int App::HitTestHot(float x, float y) const {
    for (int i = static_cast<int>(hots_.size()) - 1; i >= 0; --i) {
        if (PtIn(hots_[i].rc, x, y)) return hots_[i].id;
    }
    return H_NONE;
}

void App::Toast(const std::wstring& msg, int kind) {
    toastMsg_ = msg;
    toastKind_ = kind;
    toastAt_ = now_;
    needsRepaint_ = true;
}

namespace {

constexpr const wchar_t* kThumbProviderIid   = L"{e357fccd-a995-4576-b01f-234630154e96}";
constexpr const wchar_t* kPhotoThumbClsid    = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}";

std::wstring GetCurrentExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return L"";
        if (n < buf.size() - 1) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

bool RegSetStr(HKEY root, const std::wstring& subKey, const wchar_t* valueName, const std::wstring& data) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t));
    const LSTATUS st = RegSetValueExW(hKey, valueName, 0, REG_SZ,
                                      reinterpret_cast<const BYTE*>(data.c_str()), bytes);
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

bool RegSetDword(HKEY root, const std::wstring& subKey, const wchar_t* valueName, DWORD val) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const LSTATUS st = RegSetValueExW(hKey, valueName, 0, REG_DWORD,
                                      reinterpret_cast<const BYTE*>(&val), sizeof(val));
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

bool RegKeyExists(HKEY root, const std::wstring& subKey) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    RegCloseKey(hKey);
    return true;
}

static constexpr const wchar_t* kRasterExts[] = {
    L".jpg", L".jpeg", L".jpe", L".jfif",
    L".png", L".webp", L".avif", L".gif",
    L".bmp", L".ico",  L".tif",  L".tiff",
    L".heic", L".heif", L".jxr",
};

} // namespace

void App::EnsureThumbnailHandlerIfAssociated() {
    // ユーザーがすでに「プログラムから開く → ViXR.exe」等で関連付け済みの場合のみ、
    // エクスプローラーのサムネイルが消えないよう Windows 標準 PhotoThumbnailProvider を自動補完する
    const std::wstring appKey = L"Software\\Classes\\Applications\\ViXR.exe";
    const std::wstring progKey = L"Software\\Classes\\ViXR.Image";
    const bool hasApp = RegKeyExists(HKEY_CURRENT_USER, appKey);
    const bool hasProg = RegKeyExists(HKEY_CURRENT_USER, progKey);
    if (!hasApp && !hasProg) return;

    bool changed = false;
    const std::wstring thumbSub = std::wstring(L"\\ShellEx\\") + kThumbProviderIid;
    if (hasApp && !RegKeyExists(HKEY_CURRENT_USER, appKey + thumbSub)) {
        if (RegSetStr(HKEY_CURRENT_USER, appKey + thumbSub, nullptr, kPhotoThumbClsid)) changed = true;
        RegSetStr(HKEY_CURRENT_USER, appKey, L"FriendlyAppName", L"ViXR");
    }
    if (hasProg && !RegKeyExists(HKEY_CURRENT_USER, progKey + thumbSub)) {
        if (RegSetStr(HKEY_CURRENT_USER, progKey + thumbSub, nullptr, kPhotoThumbClsid)) changed = true;
        RegSetDword(HKEY_CURRENT_USER, progKey, L"ImageOptionFlags", 1);
    }
    if (changed) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
}

bool App::RegisterShellAssociation(bool openDefaultApps) {
    const std::wstring exe = GetCurrentExePath();
    if (exe.empty()) return false;
    const std::wstring cmd = L"\"" + exe + L"\" \"%1\"";
    const std::wstring icon = L"\"" + exe + L"\",0";
    const std::wstring thumbSub = std::wstring(L"\\ShellEx\\") + kThumbProviderIid;

    // 1. 正式 ProgId: ViXR.Image（ラスター画像用・Windows標準サムネイルプロバイダ明示）
    const std::wstring progImg = L"Software\\Classes\\ViXR.Image";
    bool ok = RegSetStr(HKEY_CURRENT_USER, progImg, nullptr, L"ViXR Image");
    RegSetDword(HKEY_CURRENT_USER, progImg, L"ImageOptionFlags", 1);
    RegSetStr(HKEY_CURRENT_USER, progImg, L"PerceivedType", L"image");
    RegSetStr(HKEY_CURRENT_USER, progImg + L"\\DefaultIcon", nullptr, icon);
    RegSetStr(HKEY_CURRENT_USER, progImg + thumbSub, nullptr, kPhotoThumbClsid);
    RegSetStr(HKEY_CURRENT_USER, progImg + L"\\shell\\open\\command", nullptr, cmd);

    // 2. 正式 ProgId: ViXR.Svg（SVG は既存の SVG サムネイル拡張を邪魔しないよう PhotoThumbnailProvider を上書きしない）
    const std::wstring progSvg = L"Software\\Classes\\ViXR.Svg";
    RegSetStr(HKEY_CURRENT_USER, progSvg, nullptr, L"ViXR SVG Image");
    RegSetStr(HKEY_CURRENT_USER, progSvg + L"\\DefaultIcon", nullptr, icon);
    RegSetStr(HKEY_CURRENT_USER, progSvg + L"\\shell\\open\\command", nullptr, cmd);

    // 3. Applications\ViXR.exe（「プログラムから開く」直指定でもサムネイルが維持されるよう補完）
    const std::wstring appKey = L"Software\\Classes\\Applications\\ViXR.exe";
    RegSetStr(HKEY_CURRENT_USER, appKey, L"FriendlyAppName", L"ViXR");
    RegSetDword(HKEY_CURRENT_USER, appKey, L"ImageOptionFlags", 1);
    RegSetStr(HKEY_CURRENT_USER, appKey, L"PerceivedType", L"image");
    RegSetStr(HKEY_CURRENT_USER, appKey + L"\\DefaultIcon", nullptr, icon);
    RegSetStr(HKEY_CURRENT_USER, appKey + thumbSub, nullptr, kPhotoThumbClsid);
    RegSetStr(HKEY_CURRENT_USER, appKey + L"\\shell\\open\\command", nullptr, cmd);

    // 4. Windows「既定のアプリ」登録 (HKCU のみ・管理者権限不要)
    const std::wstring capKey = L"Software\\ViXR\\Capabilities";
    RegSetStr(HKEY_CURRENT_USER, capKey, L"ApplicationName", L"ViXR");
    RegSetStr(HKEY_CURRENT_USER, capKey, L"ApplicationDescription", L"ViXR - 高速カタログ＋スライドショー画像ビューア");
    for (const wchar_t* ext : kRasterExts) {
        RegSetStr(HKEY_CURRENT_USER, capKey + L"\\FileAssociations", ext, L"ViXR.Image");
        RegSetStr(HKEY_CURRENT_USER, appKey + L"\\SupportedTypes", ext, L"");
        RegSetStr(HKEY_CURRENT_USER, std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids", L"ViXR.Image", L"");
    }
    RegSetStr(HKEY_CURRENT_USER, capKey + L"\\FileAssociations", L".svg", L"ViXR.Svg");
    RegSetStr(HKEY_CURRENT_USER, appKey + L"\\SupportedTypes", L".svg", L"");
    RegSetStr(HKEY_CURRENT_USER, L"Software\\Classes\\.svg\\OpenWithProgids", L"ViXR.Svg", L"");

    RegSetStr(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"ViXR", capKey);

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (openDefaultApps) {
        ShellExecuteW(hwnd_, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
    }
    return ok;
}

void App::UnregisterShellAssociation() {
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\ViXR.Image");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\ViXR.Svg");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\ViXR.exe");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ViXR");

    HKEY hReg = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", 0, KEY_SET_VALUE, &hReg) == ERROR_SUCCESS) {
        RegDeleteValueW(hReg, L"ViXR");
        RegCloseKey(hReg);
    }
    auto delProg = [](const wchar_t* ext, const wchar_t* progId) {
        HKEY hk = nullptr;
        std::wstring k = std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids";
        if (RegOpenKeyExW(HKEY_CURRENT_USER, k.c_str(), 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS) {
            RegDeleteValueW(hk, progId);
            RegCloseKey(hk);
        }
    };
    for (const wchar_t* ext : kRasterExts) delProg(ext, L"ViXR.Image");
    delProg(L".svg", L"ViXR.Svg");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void App::RefreshExifIfNeeded() {
    const int vis = (mode_ == ViewMode::Viewer) ? viewerVisIdx_ : selectedVisIdx_;
    if (vis < 0 || vis >= static_cast<int>(visibleIndices_.size())) {
        exifInfo_ = ExifInfo{};
        return;
    }
    const ImageEntry& e = allEntries_[visibleIndices_[vis]];
    if (exifInfo_.cacheKey == e.cacheKey && exifInfo_.path == e.path) return;
    exifInfo_ = ImageDecoder::ReadExifInfo(wicFactory_.Get(), e);
    exifScroll_ = 0.f;
}

void App::HandleHotClick(int id) {
    auto applyFilterChange = [&]() {
        const bool needDimsNow = settings_.filterEnabled && (settings_.minWidth > 0 || settings_.minHeight > 0);
        bool missingDims = false;
        if (needDimsNow) {
            for (const auto& e : allEntries_) {
                if (!e.dimsKnown) { missingDims = true; break; }
            }
        }
        if (missingDims) {
            StartScan(currentFolder_);
        } else {
            ApplyFilterAndSort(true);
        }
        settings_.Save();
    };

    switch (id) {
    case H_MINIMIZE: ShowWindow(hwnd_, SW_MINIMIZE); return;
    case H_MAXIMIZE: ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE); return;
    case H_CLOSE:    PostMessageW(hwnd_, WM_CLOSE, 0, 0); return;
    case H_SETTINGS:
        settingsOpen_ = !settingsOpen_;
        needsRepaint_ = true;
        return;
    case H_EXIF_TOGGLE:
        exifOpen_ = !exifOpen_;
        exifScroll_ = 0.f;
        if (exifOpen_) RefreshExifIfNeeded();
        needsRepaint_ = true;
        return;
    case H_EXIF_CLOSE:
        exifOpen_ = false;
        needsRepaint_ = true;
        return;
    case H_EXIF_COPY:
        RefreshExifIfNeeded();
        if (!exifInfo_.summaryText.empty()) {
            CopyTextToClipboard(exifInfo_.summaryText);
            Toast(L"EXIF 情報をコピーしました", 1);
        }
        return;
    case H_EXIF_PANEL:
        return;
    case H_SCRIM:
        settingsOpen_ = false;
        needsRepaint_ = true;
        return;
    case H_TOGGLE_TREE:
        settings_.showTree = !settings_.showTree;
        settings_.Save();
        needsRepaint_ = true;
        return;
    case H_TOGGLE_SUBFOLDERS:
    case H_S_SUBFOLDERS:
        settings_.includeSubfolders = !settings_.includeSubfolders;
        settings_.Save();
        Toast(settings_.includeSubfolders ? L"サブフォルダも含めて表示" : L"現在のフォルダのみ表示", 0);
        StartScan(currentFolder_);
        return;
    case H_FILTER_PILL:
    case H_S_FILTER_TOG:
        settings_.filterEnabled = !settings_.filterEnabled;
        Toast(settings_.filterEnabled ? L"小画像除外フィルタ ON" : L"小画像除外フィルタ OFF", 0);
        applyFilterChange();
        return;
    case H_NAV_BACK:    NavigateHistory(-1); return;
    case H_NAV_FWD:     NavigateHistory(+1); return;
    case H_NAV_UP:      NavigateUpFolder(); return;
    case H_FOLDER_PREV:
    case H_V_FOLDER_PREV: MoveSiblingFolder(-1); return;
    case H_FOLDER_NEXT:
    case H_V_FOLDER_NEXT: MoveSiblingFolder(+1); return;
    case H_PATH_EDIT:   BeginPathEdit(); return;
    case H_FAV_STAR: {
        bool added = settings_.ToggleFavorite(currentFolder_);
        settings_.Save();
        RefreshFavoritesInTree();
        Toast(added ? L"お気に入りに登録しました" : L"お気に入りから解除しました", 1);
        needsRepaint_ = true;
        return;
    }

    // Sort
    case H_SORT_NAME:     settings_.sortField = SortField::Name; ApplyFilterAndSort(true); settings_.Save(); return;
    case H_SORT_MODIFIED: settings_.sortField = SortField::Modified; ApplyFilterAndSort(true); settings_.Save(); return;
    case H_SORT_SIZE:     settings_.sortField = SortField::FileSize; ApplyFilterAndSort(true); settings_.Save(); return;
    case H_SORT_RES: {
        settings_.sortField = SortField::Resolution;
        bool missing = false;
        for (const auto& e : allEntries_) { if (!e.dimsKnown) { missing = true; break; } }
        if (missing) StartScan(currentFolder_);
        else ApplyFilterAndSort(true);
        settings_.Save();
        return;
    }
    case H_SORT_DIR:
        settings_.sortDesc = !settings_.sortDesc;
        ApplyFilterAndSort(true);
        settings_.Save();
        return;
    case H_THUMB_MINUS:
        settings_.thumbSize = std::clamp(settings_.thumbSize - 24, 80, 360);
        settings_.Save();
        needsRepaint_ = true;
        return;
    case H_THUMB_PLUS:
        settings_.thumbSize = std::clamp(settings_.thumbSize + 24, 80, 360);
        settings_.Save();
        needsRepaint_ = true;
        return;
    case H_START_SLIDE:
        if (!visibleIndices_.empty()) {
            // 複数スライドショー対応: スライドショーボタンは常に新しい独立スライドショーウィンドウを起動
            EnterViewer(selectedVisIdx_ >= 0 ? selectedVisIdx_ : 0, true, true);
        }
        return;

    // Viewer OSD (同一ウィンドウモード用)
    case H_V_BACK_CATALOG:
    case H_V_CLOSE_VIEWER: ExitViewer(); return;
    case H_V_PREV:         StepViewer(-1); return;
    case H_V_NEXT:         StepViewer(+1); return;
    case H_V_JUMP_PREV:    JumpViewer(-1); return;
    case H_V_JUMP_NEXT:    JumpViewer(+1); return;
    case H_V_PLAY:         ToggleSlideshow(); return;
    case H_V_ROTATE:       viewRotDeg_ = (viewRotDeg_ + 90) % 360; needsRepaint_ = true; return;
    case H_V_FLIP:         viewFlipH_ = !viewFlipH_; needsRepaint_ = true; return;
    case H_V_CHECKER:
    case H_S_CHECKER:
        settings_.checkerboardBg = !settings_.checkerboardBg;
        settings_.Save();
        NotifyViewersSettingsChanged();
        needsRepaint_ = true;
        return;
    case H_V_FIT:
        zoom_ = 1.f; customZoom_ = false; panX_ = panY_ = 0.f; needsRepaint_ = true; return;
    case H_V_ACTUAL:
        if (viewerImg_ && viewerImg_->width > 0) {
            const LayoutRects L = ComputeLayout();
            const float stW = std::max(1.f, L.stage.right - L.stage.left);
            const float stH = std::max(1.f, L.stage.bottom - L.stage.top);
            const bool swap = (viewRotDeg_ == 90 || viewRotDeg_ == 270);
            const float iw = static_cast<float>(swap ? viewerImg_->height : viewerImg_->width);
            const float ih = static_cast<float>(swap ? viewerImg_->width : viewerImg_->height);
            const float fit = std::min(stW / iw, stH / ih);
            zoom_ = std::clamp(1.f / std::max(0.01f, fit), 0.1f, 16.f);
            customZoom_ = true;
            panX_ = panY_ = 0.f;
            needsRepaint_ = true;
        }
        return;
    case H_V_FULLSCREEN: ToggleFullscreen(); return;

    case H_S_SEPARATE_WIN: {
        settings_.viewerSeparateWindow = !settings_.viewerSeparateWindow;
        settings_.Save();
        Toast(settings_.viewerSeparateWindow ? L"別ウィンドウ（複数スライドショー対応）にしました" : L"同一ウィンドウ切替モードにしました", 0);
        if (settings_.viewerSeparateWindow && mode_ == ViewMode::Viewer) {
            const int cur = viewerVisIdx_;
            const bool wasPlaying = slideshowPlaying_;
            ExitViewer();
            EnterViewer(cur, true, wasPlaying);
        }
        needsRepaint_ = true;
        return;
    }

    // Settings drawer controls
    case H_S_MINW_DEC:  settings_.minWidth = std::max(0, settings_.minWidth - 50); applyFilterChange(); return;
    case H_S_MINW_INC:  settings_.minWidth = std::min(4000, settings_.minWidth + 50); applyFilterChange(); return;
    case H_S_MINH_DEC:  settings_.minHeight = std::max(0, settings_.minHeight - 50); applyFilterChange(); return;
    case H_S_MINH_INC:  settings_.minHeight = std::min(4000, settings_.minHeight + 50); applyFilterChange(); return;
    case H_S_MINKB_DEC: settings_.minFileKB = std::max(0, settings_.minFileKB - (settings_.minFileKB > 50 ? 50 : 5)); applyFilterChange(); return;
    case H_S_MINKB_INC: settings_.minFileKB = std::min(10000, settings_.minFileKB + (settings_.minFileKB >= 50 ? 50 : 5)); applyFilterChange(); return;

    case H_S_JUMP_DEC5: settings_.jumpStep = std::max(1, settings_.jumpStep - 5); settings_.Save(); needsRepaint_ = true; return;
    case H_S_JUMP_DEC1: settings_.jumpStep = std::max(1, settings_.jumpStep - 1); settings_.Save(); needsRepaint_ = true; return;
    case H_S_JUMP_INC1: settings_.jumpStep = std::min(500, settings_.jumpStep + 1); settings_.Save(); needsRepaint_ = true; return;
    case H_S_JUMP_INC5: settings_.jumpStep = std::min(500, settings_.jumpStep + 5); settings_.Save(); needsRepaint_ = true; return;

    case H_S_CAT_UD_ROW:  settings_.catalogUpDownJump = false; settings_.Save(); needsRepaint_ = true; return;
    case H_S_CAT_UD_JUMP: settings_.catalogUpDownJump = true; settings_.Save(); needsRepaint_ = true; return;
    case H_S_SKIP_EMPTY:  settings_.skipEmptyFolders = !settings_.skipEmptyFolders; settings_.Save(); needsRepaint_ = true; return;
    case H_S_WHEEL_NAV:   settings_.wheelNavInViewer = !settings_.wheelNavInViewer; settings_.Save(); needsRepaint_ = true; return;

    case H_S_SLIDE_DEC:
        settings_.slideshowIntervalSec = std::max(0.5f, std::round((settings_.slideshowIntervalSec - 0.5f) * 10.f) / 10.f);
        settings_.Save(); needsRepaint_ = true; return;
    case H_S_SLIDE_INC:
        settings_.slideshowIntervalSec = std::min(60.f, std::round((settings_.slideshowIntervalSec + 0.5f) * 10.f) / 10.f);
        settings_.Save(); needsRepaint_ = true; return;
    case H_S_SLIDE_LOOP:    settings_.slideshowLoop = !settings_.slideshowLoop; settings_.Save(); needsRepaint_ = true; return;
    case H_S_SLIDE_SHUFFLE: settings_.slideshowShuffle = !settings_.slideshowShuffle; settings_.Save(); needsRepaint_ = true; return;
    case H_S_CONFIRM_DEL:   settings_.confirmDelete = !settings_.confirmDelete; settings_.Save(); needsRepaint_ = true; return;

    case H_S_TEMP_DISK:
        settings_.tempDiskCache = !settings_.tempDiskCache;
        thumbCache_.Configure(static_cast<size_t>(settings_.memCacheMB) * 1024ULL * 1024ULL, settings_.tempDiskCache);
        settings_.Save();
        needsRepaint_ = true;
        return;
    case H_S_MEM_128:  settings_.memCacheMB = 128; thumbCache_.Configure(128ULL * 1024 * 1024, settings_.tempDiskCache); settings_.Save(); needsRepaint_ = true; return;
    case H_S_MEM_256:  settings_.memCacheMB = 256; thumbCache_.Configure(256ULL * 1024 * 1024, settings_.tempDiskCache); settings_.Save(); needsRepaint_ = true; return;
    case H_S_MEM_512:  settings_.memCacheMB = 512; thumbCache_.Configure(512ULL * 1024 * 1024, settings_.tempDiskCache); settings_.Save(); needsRepaint_ = true; return;
    case H_S_MEM_1024: settings_.memCacheMB = 1024; thumbCache_.Configure(1024ULL * 1024 * 1024, settings_.tempDiskCache); settings_.Save(); needsRepaint_ = true; return;
    case H_S_CLEAR_CACHE:
        thumbCache_.Clear();
        ClearGpuCaches();
        preloadEngine_.Clear();
        Toast(L"一時キャッシュをすべてクリアしました", 1);
        needsRepaint_ = true;
        return;
    case H_S_REG_ASSOC:
        if (RegisterShellAssociation(true)) {
            Toast(L"標準アプリ登録＆サムネイル設定を適用しました（既定のアプリから ViXR を選択してください）", 1);
        } else {
            Toast(L"レジストリ登録に失敗しました", 2);
        }
        needsRepaint_ = true;
        return;
    case H_S_UNREG_ASSOC:
        UnregisterShellAssociation();
        Toast(L"Windows 標準アプリ登録を解除しました", 0);
        needsRepaint_ = true;
        return;
    }

    // 動的ID: ツリー展開トグル
    if (id >= H_TREE_CHEVRON && id < H_SUBFOLDER_BASE) {
        ToggleTreeNode(id - H_TREE_CHEVRON);
        return;
    }
    // 動的ID: ツリー項目クリック
    if (id >= H_TREE_BASE && id < H_TREE_CHEVRON) {
        const int idx = id - H_TREE_BASE;
        if (idx >= 0 && idx < static_cast<int>(treeNodes_.size()) && !treeNodes_[idx].isFavoriteHeader) {
            OpenFolder(treeNodes_[idx].path, true, L"", false);
        }
        return;
    }
    // 動的ID: サブフォルダカードクリック（画像 0 枚時のカタログ表示）
    if (id >= H_SUBFOLDER_BASE && id < H_GRID_BASE) {
        const int idx = id - H_SUBFOLDER_BASE;
        if (idx >= 0 && idx < static_cast<int>(subfolders_.size())) {
            selectedSubfolderIdx_ = idx;
            needsRepaint_ = true;
        }
        return;
    }
    // 動的ID: サムネイルグリッドクリック
    if (id >= H_GRID_BASE) {
        const int vis = id - H_GRID_BASE;
        if (vis >= 0 && vis < static_cast<int>(visibleIndices_.size())) {
            selectedVisIdx_ = vis;
            // 同フォルダの待機中（非再生）ビューアがあればシングルクリック連動（再生中スライドショーは邪魔しない）
            if (ViewerWindow* idle = FindIdleLinkedViewer(currentFolder_)) {
                idle->ShowIndex(vis, 1, false);
            }
            needsRepaint_ = true;
        }
    }
}

void App::OnMouseMove(float x, float y, WPARAM) {
    if (dragKind_ != DragKind::None) {
        const LayoutRects L = ComputeLayout();
        if (dragKind_ == DragKind::Splitter) {
            settings_.treeWidth = std::clamp(static_cast<int>(std::lround(dragOrigVal_ + (x - dragStartX_))), 160, 520);
            needsRepaint_ = true;
            return;
        }
        if (dragKind_ == DragKind::ThumbSlider) {
            float t = (x - thumbSliderRc_.left) / std::max(1.f, thumbSliderRc_.right - thumbSliderRc_.left);
            settings_.thumbSize = std::clamp(static_cast<int>(std::lround(80.f + std::clamp(t, 0.f, 1.f) * 280.f)), 80, 360);
            ClampScrolls(L);
            needsRepaint_ = true;
            return;
        }
        if (dragKind_ == DragKind::GridScroll) {
            const GridMetrics gm = ComputeGridMetrics(L);
            const float maxS = std::max(0.f, gm.contentH - gm.viewH);
            const float trackH = std::max(1.f, gridScrollTrackRc_.bottom - gridScrollTrackRc_.top);
            const float ratio = (y - dragStartY_) / trackH;
            gridScroll_ = gridTargetScroll_ = std::clamp(dragOrigVal_ + ratio * gm.contentH, 0.f, maxS);
            needsRepaint_ = true;
            return;
        }
        if (dragKind_ == DragKind::TreeScroll) {
            const float viewH = std::max(1.f, L.tree.bottom - L.tree.top);
            const float maxS = std::max(0.f, treeContentH_ - viewH);
            const float trackH = std::max(1.f, treeScrollTrackRc_.bottom - treeScrollTrackRc_.top);
            const float ratio = (y - dragStartY_) / trackH;
            treeScroll_ = std::clamp(dragOrigVal_ + ratio * treeContentH_, 0.f, maxS);
            needsRepaint_ = true;
            return;
        }
        if (dragKind_ == DragKind::ViewerPan) {
            if (std::hypot(x - dragStartX_, y - dragStartY_) >= 4.f) {
                viewerClickToggleOsd_ = false;
            }
            panX_ = dragOrigVal_ + (x - dragStartX_);
            panY_ = dragOrigVal2_ + (y - dragStartY_);
            needsRepaint_ = true;
            return;
        }
        if (dragKind_ == DragKind::ViewerWinPending) {
            if (std::hypot(x - dragStartX_, y - dragStartY_) >= 4.f) {
                viewerClickToggleOsd_ = false;
                dragKind_ = DragKind::None;
                pressedId_ = H_NONE;
                if (GetCapture() == hwnd_) ReleaseCapture();
                POINT sp{};
                GetCursorPos(&sp);
                SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(sp.x, sp.y));
            }
            return;
        }
    }

    const int hit = HitTestHot(x, y);
    if (mode_ == ViewMode::Viewer && hit != H_NONE && !trackingMouseLeave_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        if (TrackMouseEvent(&tme)) trackingMouseLeave_ = true;
    }
    if (hit != hoverId_) {
        hoverId_ = hit;
        needsRepaint_ = true;
    }
}

void App::OnLButtonDown(float x, float y, bool dblClick) {
    const bool wasEditingPath = pathEditActive_;
    SetFocus(hwnd_);
    const int hit = HitTestHot(x, y);
    pressedId_ = hit;
    if (wasEditingPath && hit == H_PATH_EDIT) return;

    if (hit == H_SPLITTER) {
        if (dblClick) {
            settings_.treeWidth = 248;
            settings_.Save();
        } else {
            dragKind_ = DragKind::Splitter;
            dragStartX_ = x;
            dragOrigVal_ = static_cast<float>(settings_.treeWidth);
            SetCapture(hwnd_);
        }
        needsRepaint_ = true;
        return;
    }
    if (hit == H_THUMB_SLIDER) {
        dragKind_ = DragKind::ThumbSlider;
        SetCapture(hwnd_);
        OnMouseMove(x, y, MK_LBUTTON);
        return;
    }
    if (hit == H_GRID_SCROLLBAR) {
        dragKind_ = DragKind::GridScroll;
        dragStartY_ = y;
        dragOrigVal_ = gridScroll_;
        SetCapture(hwnd_);
        return;
    }
    if (hit == H_TREE_SCROLLBAR) {
        dragKind_ = DragKind::TreeScroll;
        dragStartY_ = y;
        dragOrigVal_ = treeScroll_;
        SetCapture(hwnd_);
        return;
    }

    if (dblClick) {
        if (hit >= H_GRID_BASE) {
            const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            EnterViewer(hit - H_GRID_BASE, shiftDown, false);
            return;
        }
        if (hit >= H_SUBFOLDER_BASE && hit < H_GRID_BASE) {
            const int idx = hit - H_SUBFOLDER_BASE;
            if (idx >= 0 && idx < static_cast<int>(subfolders_.size())) {
                const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (shiftDown && settings_.viewerSeparateWindow) {
                    SpawnViewerWindow(subfolders_[idx].path, 0, false);
                } else {
                    OpenFolder(subfolders_[idx].path, true, L"", shiftDown);
                }
            }
            return;
        }
        if (hit >= H_TREE_BASE && hit < H_TREE_CHEVRON) {
            ToggleTreeNode(hit - H_TREE_BASE);
            return;
        }
        if (mode_ == ViewMode::Viewer && hit == H_NONE && !settingsOpen_) {
            viewerClickToggleOsd_ = false;
            if (!viewerOsdVisibleAtDown_) {
                lastOsdActivity_ = -10.0;
                osdAlpha_ = 0.f;
                hoverId_ = H_NONE;
            }
            if (customZoom_) {
                zoom_ = 1.f; customZoom_ = false; panX_ = panY_ = 0.f;
            } else {
                ExitViewer();
            }
            needsRepaint_ = true;
            return;
        }
    }

    if (mode_ == ViewMode::Viewer && hit == H_NONE && !settingsOpen_) {
        viewerOsdVisibleAtDown_ = (osdAlpha_ >= 0.35f);
        viewerClickToggleOsd_ = true;
        const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (!fullscreen_ && (altDown || (!customZoom_ && zoom_ <= 1.01f))) {
            dragKind_ = DragKind::ViewerWinPending;
            dragStartX_ = x;
            dragStartY_ = y;
            SetCapture(hwnd_);
        } else if (customZoom_ || zoom_ > 1.01f) {
            dragKind_ = DragKind::ViewerPan;
            dragStartX_ = x;
            dragStartY_ = y;
            dragOrigVal_ = panX_;
            dragOrigVal2_ = panY_;
            SetCapture(hwnd_);
        }
        return;
    }

    if (hit != H_NONE) {
        viewerClickToggleOsd_ = false;
        if (mode_ == ViewMode::Viewer && hit != H_EXIF_PANEL && hit != H_EXIF_COPY && hit != H_EXIF_CLOSE) {
            lastOsdActivity_ = now_;
        }
        HandleHotClick(hit);
    }
}

void App::OnLButtonUp(float, float) {
    if (dragKind_ != DragKind::None) {
        if (dragKind_ == DragKind::Splitter || dragKind_ == DragKind::ThumbSlider) settings_.Save();
        dragKind_ = DragKind::None;
        if (GetCapture() == hwnd_) ReleaseCapture();
    }
    if (viewerClickToggleOsd_) {
        viewerClickToggleOsd_ = false;
        if (mode_ == ViewMode::Viewer && !settingsOpen_) {
            if (viewerOsdVisibleAtDown_) {
                lastOsdActivity_ = -10.0;
                hoverId_ = H_NONE;
            } else {
                now_ = NowSec();
                lastOsdActivity_ = now_;
            }
        }
    }
    pressedId_ = H_NONE;
    needsRepaint_ = true;
}

void App::OnRButtonUp(float x, float y) {
    if (settingsOpen_) return;
    if (pathEditActive_) EndPathEdit(false);
    const int hit = HitTestHot(x, y);
    if (hit == H_PATH_EDIT) {
        PickFolderDialog();
        return;
    }
    POINT sp{static_cast<LONG>(std::lround(x * dpi_ / 96.f)), static_cast<LONG>(std::lround(y * dpi_ / 96.f))};
    ClientToScreen(hwnd_, &sp);

    if (mode_ == ViewMode::Viewer) {
        ShowContextMenu(sp, viewerVisIdx_);
    } else if (hit >= H_SUBFOLDER_BASE && hit < H_GRID_BASE) {
        const int idx = hit - H_SUBFOLDER_BASE;
        if (idx >= 0 && idx < static_cast<int>(subfolders_.size())) {
            selectedSubfolderIdx_ = idx;
            needsRepaint_ = true;
            ShowFolderContextMenu(sp, subfolders_[idx].path);
        }
    } else if (hit >= H_TREE_BASE && hit < H_SUBFOLDER_BASE) {
        const int idx = (hit >= H_TREE_CHEVRON) ? (hit - H_TREE_CHEVRON) : (hit - H_TREE_BASE);
        if (idx >= 0 && idx < static_cast<int>(treeNodes_.size()) && !treeNodes_[idx].isFavoriteHeader) {
            ShowFolderContextMenu(sp, treeNodes_[idx].path);
        }
    } else if (settings_.showTree && PtIn(ComputeLayout().tree, x, y)) {
        const LayoutRects L = ComputeLayout();
        const int idx = static_cast<int>(std::floor((y - L.tree.top - 8.f + treeScroll_) / 28.f));
        if (idx >= 0 && idx < static_cast<int>(treeNodes_.size()) && !treeNodes_[idx].isFavoriteHeader) {
            ShowFolderContextMenu(sp, treeNodes_[idx].path);
        }
    } else if (hit >= H_GRID_BASE) {
        ShowContextMenu(sp, hit - H_GRID_BASE);
    } else {
        ShowContextMenu(sp, selectedVisIdx_);
    }
}

void App::OnMouseWheel(float x, float y, int delta, WPARAM keys) {
    const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    const bool ctrl = (keys & MK_CONTROL) != 0;

    if (settingsOpen_ && PtIn(settingsPanelRc_, x, y)) {
        settingsScroll_ = std::clamp(settingsScroll_ - steps * 48.f, 0.f,
                                     std::max(0.f, settingsContentH_ - settingsViewH_));
        needsRepaint_ = true;
        return;
    }
    if (exifOpen_ && PtIn(exifPanelRc_, x, y)) {
        exifScroll_ = std::clamp(exifScroll_ - steps * 44.f, 0.f,
                                 std::max(0.f, exifContentH_ - exifViewH_));
        needsRepaint_ = true;
        return;
    }

    if (mode_ == ViewMode::Viewer) {
        if (ctrl || !settings_.wheelNavInViewer) {
            const float factor = (steps > 0) ? 1.18f : (1.f / 1.18f);
            zoom_ = std::clamp(zoom_ * std::pow(factor, std::abs(steps)), 0.1f, 16.f);
            customZoom_ = (std::fabs(zoom_ - 1.f) > 0.02f);
            if (!customZoom_) panX_ = panY_ = 0.f;
            needsRepaint_ = true;
        } else {
            StepViewer(steps > 0 ? -1 : +1);
        }
        return;
    }

    const LayoutRects L = ComputeLayout();
    if (ctrl) {
        settings_.thumbSize = std::clamp(settings_.thumbSize + static_cast<int>(std::lround(steps * 20.f)), 80, 360);
        ClampScrolls(L);
        settings_.Save();
        needsRepaint_ = true;
        return;
    }

    if (settings_.showTree && PtIn(L.tree, x, y)) {
        const float maxT = std::max(0.f, treeContentH_ - (L.tree.bottom - L.tree.top));
        treeScroll_ = std::clamp(treeScroll_ - steps * 56.f, 0.f, maxT);
        needsRepaint_ = true;
        return;
    }

    const GridMetrics gm = ComputeGridMetrics(L);
    const float maxG = std::max(0.f, gm.contentH - gm.viewH);
    gridTargetScroll_ = std::clamp(gridTargetScroll_ - steps * 96.f, 0.f, maxG);
    needsRepaint_ = true;
}

void App::OnKeyDown(WPARAM vk, LPARAM lParam) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool isRepeat = (lParam & (1LL << 30)) != 0;

    // グローバルショートカット
    if (vk == VK_F11 || (alt && vk == VK_RETURN)) {
        ToggleFullscreen();
        return;
    }
    if (ctrl && vk == 'O') { PickFolderDialog(); return; }
    if (ctrl && vk == 'L' && mode_ == ViewMode::Catalog) { BeginPathEdit(); return; }
    if (ctrl && vk == 'N' && !visibleIndices_.empty()) {
        const int idx = (selectedVisIdx_ >= 0 && selectedVisIdx_ < static_cast<int>(visibleIndices_.size())) ? selectedVisIdx_ : 0;
        EnterViewer(idx, true, false);
        return;
    }
    if (ctrl && vk == 'C') { CopySelectedImageToClipboard(); return; }
    if (alt && vk == VK_LEFT) { NavigateHistory(-1); return; }
    if (alt && vk == VK_RIGHT) { NavigateHistory(+1); return; }
    if (alt && vk == VK_UP) { NavigateUpFolder(); return; }
    if (vk == VK_F5) { StartScan(currentFolder_); return; }
    if (vk == VK_F9 && mode_ == ViewMode::Catalog) { HandleHotClick(H_TOGGLE_TREE); return; }
    if (vk == VK_DELETE) { DeleteCurrentOrSelected(); return; }
    if (vk == VK_F2) { RenameCurrentOrSelected(); return; }

    // PageUp / PageDown: フォルダ移動（カタログ・ビューア共通）
    if (vk == VK_PRIOR) { if (!isRepeat || !scanner_.Running()) MoveSiblingFolder(-1); return; }
    if (vk == VK_NEXT)  { if (!isRepeat || !scanner_.Running()) MoveSiblingFolder(+1); return; }

    if (vk == VK_ESCAPE) {
        if (settingsOpen_) { settingsOpen_ = false; needsRepaint_ = true; return; }
        if (exifOpen_) { exifOpen_ = false; needsRepaint_ = true; return; }
        if (fullscreen_) { ToggleFullscreen(); return; }
        if (mode_ == ViewMode::Viewer) { ExitViewer(); return; }
        return;
    }

    if (vk == 'F' && !ctrl && !alt) {
        HandleHotClick(H_FILTER_PILL);
        return;
    }
    if (vk == 'E' && !ctrl && !alt) {
        HandleHotClick(H_EXIF_TOGGLE);
        return;
    }

    if (mode_ == ViewMode::Viewer) {
        switch (vk) {
        case VK_LEFT:  StepViewer(-1, isRepeat); break;
        case VK_RIGHT: StepViewer(+1, isRepeat); break;
        case VK_UP:    JumpViewer(-1, isRepeat); break; // デフォルト 10 件ジャンプ（設定可）
        case VK_DOWN:  JumpViewer(+1, isRepeat); break;
        case VK_HOME:  SetViewerIndex(0, -1, false); break;
        case VK_END:   if (!visibleIndices_.empty()) SetViewerIndex(static_cast<int>(visibleIndices_.size()) - 1, 1, false); break;
        case VK_SPACE: ToggleSlideshow(); break;
        case VK_RETURN: ExitViewer(); break;
        case 'I':
            if (osdAlpha_ >= 0.35f) {
                lastOsdActivity_ = -10.0;
                hoverId_ = H_NONE;
            } else {
                now_ = NowSec();
                lastOsdActivity_ = now_;
            }
            needsRepaint_ = true;
            break;
        case 'R':      HandleHotClick(H_V_ROTATE); break;
        case 'H':      HandleHotClick(H_V_FLIP); break;
        case 'B':      HandleHotClick(H_V_CHECKER); break;
        case '0':      HandleHotClick(H_V_FIT); break;
        case '1':      HandleHotClick(H_V_ACTUAL); break;
        case VK_ADD:
        case VK_OEM_PLUS:
            zoom_ = std::clamp(zoom_ * 1.25f, 0.1f, 16.f); customZoom_ = true; needsRepaint_ = true; break;
        case VK_SUBTRACT:
        case VK_OEM_MINUS:
            zoom_ = std::clamp(zoom_ / 1.25f, 0.1f, 16.f); customZoom_ = (std::fabs(zoom_ - 1.f) > 0.02f);
            if (!customZoom_) panX_ = panY_ = 0.f;
            needsRepaint_ = true; break;
        }
        return;
    }

    // カタログモードのキーボード操作
    const int n = static_cast<int>(visibleIndices_.size());
    if (n == 0) {
        // 画像が 0 枚でサブフォルダ一覧を表示中のキーボード操作
        const int sn = static_cast<int>(subfolders_.size());
        if (sn == 0) return;
        if (selectedSubfolderIdx_ < 0 || selectedSubfolderIdx_ >= sn) selectedSubfolderIdx_ = 0;
        const LayoutRects L = ComputeLayout();
        const GridMetrics gm = ComputeGridMetrics(L);
        const int udStep = settings_.catalogUpDownJump ? std::max(1, settings_.jumpStep) : gm.cols;
        switch (vk) {
        case VK_LEFT:  selectedSubfolderIdx_ = std::max(0, selectedSubfolderIdx_ - 1); EnsureGridItemVisible(selectedSubfolderIdx_); needsRepaint_ = true; break;
        case VK_RIGHT: selectedSubfolderIdx_ = std::min(sn - 1, selectedSubfolderIdx_ + 1); EnsureGridItemVisible(selectedSubfolderIdx_); needsRepaint_ = true; break;
        case VK_UP:    selectedSubfolderIdx_ = std::max(0, selectedSubfolderIdx_ - udStep); EnsureGridItemVisible(selectedSubfolderIdx_); needsRepaint_ = true; break;
        case VK_DOWN:  selectedSubfolderIdx_ = std::min(sn - 1, selectedSubfolderIdx_ + udStep); EnsureGridItemVisible(selectedSubfolderIdx_); needsRepaint_ = true; break;
        case VK_HOME:  selectedSubfolderIdx_ = 0; EnsureGridItemVisible(0); needsRepaint_ = true; break;
        case VK_END:   selectedSubfolderIdx_ = sn - 1; EnsureGridItemVisible(sn - 1); needsRepaint_ = true; break;
        case VK_RETURN:
        case VK_SPACE:
            if (shift && settings_.viewerSeparateWindow) {
                SpawnViewerWindow(subfolders_[selectedSubfolderIdx_].path, 0, false);
            } else {
                OpenFolder(subfolders_[selectedSubfolderIdx_].path, true, L"", shift);
            }
            break;
        case VK_ADD:
        case VK_OEM_PLUS:
            HandleHotClick(H_THUMB_PLUS);
            break;
        case VK_SUBTRACT:
        case VK_OEM_MINUS:
            HandleHotClick(H_THUMB_MINUS);
            break;
        }
        return;
    }
    if (selectedVisIdx_ < 0) selectedVisIdx_ = 0;

    const LayoutRects L = ComputeLayout();
    const GridMetrics gm = ComputeGridMetrics(L);
    const int udStep = settings_.catalogUpDownJump ? std::max(1, settings_.jumpStep) : gm.cols;
    const int oldSel = selectedVisIdx_;

    switch (vk) {
    case VK_LEFT:
        selectedVisIdx_ = std::max(0, selectedVisIdx_ - 1);
        EnsureGridItemVisible(selectedVisIdx_);
        needsRepaint_ = true;
        break;
    case VK_RIGHT:
        selectedVisIdx_ = std::min(n - 1, selectedVisIdx_ + 1);
        EnsureGridItemVisible(selectedVisIdx_);
        needsRepaint_ = true;
        break;
    case VK_UP:
        selectedVisIdx_ = std::max(0, selectedVisIdx_ - udStep);
        EnsureGridItemVisible(selectedVisIdx_);
        needsRepaint_ = true;
        break;
    case VK_DOWN:
        selectedVisIdx_ = std::min(n - 1, selectedVisIdx_ + udStep);
        EnsureGridItemVisible(selectedVisIdx_);
        needsRepaint_ = true;
        break;
    case VK_HOME:
        selectedVisIdx_ = 0;
        EnsureGridItemVisible(selectedVisIdx_);
        needsRepaint_ = true;
        break;
    case VK_END:
        selectedVisIdx_ = n - 1;
        EnsureGridItemVisible(selectedVisIdx_);
        needsRepaint_ = true;
        break;
    case VK_RETURN:
    case VK_SPACE:
        EnterViewer(selectedVisIdx_, shift, false);
        return;
    case VK_ADD:
    case VK_OEM_PLUS:
        HandleHotClick(H_THUMB_PLUS);
        return;
    case VK_SUBTRACT:
    case VK_OEM_MINUS:
        HandleHotClick(H_THUMB_MINUS);
        return;
    }

    // 同じフォルダを表示中で再生していないビューア窓があれば連動（再生中スライドショーは邪魔しない）
    if (selectedVisIdx_ != oldSel) {
        if (auto* idle = FindIdleLinkedViewer(currentFolder_)) {
            idle->ShowIndex(selectedVisIdx_, selectedVisIdx_ > oldSel ? 1 : -1, isRepeat);
        }
    }
}

void App::OnDropFiles(HDROP drop) {
    UINT len = DragQueryFileW(drop, 0, nullptr, 0);
    std::wstring path(static_cast<size_t>(len) + 1, L'\0');
    DragQueryFileW(drop, 0, path.data(), len + 1);
    path.resize(len);
    DragFinish(drop);
    if (path.empty()) return;

    if (IsDirectoryPath(path)) {
        OpenFolder(path, true, L"", false);
    } else if (IsFilePath(path)) {
        OpenFolder(ParentDirPath(path), true, path, true);
    }
}

void App::OnTimerTick() {
    now_ = NowSec();
    const float dt = static_cast<float>(std::clamp(now_ - lastTick_, 0.001, 0.05));
    lastTick_ = now_;

    // 閉じられた独立ビューアを安全に解放し、開いている全ビューアを 16ms 駆動
    PruneClosedViewers();
    for (auto& v : viewers_) {
        if (v && !v->isClosed()) v->Tick(now_, dt);
    }

    bool dirty = needsRepaint_;

    // スムーススクロール（カタログ）
    if (mode_ == ViewMode::Catalog && std::fabs(gridTargetScroll_ - gridScroll_) > 0.3f) {
        gridScroll_ += (gridTargetScroll_ - gridScroll_) * std::min(1.f, dt * 18.f);
        if (std::fabs(gridTargetScroll_ - gridScroll_) <= 0.3f) gridScroll_ = gridTargetScroll_;
        dirty = true;
    }

    // 設定ドロワーの開閉アニメ
    const float targetSet = settingsOpen_ ? 1.f : 0.f;
    if (std::fabs(settingsT_ - targetSet) > 0.001f) {
        settingsT_ = Approach(settingsT_, targetSet, dt * 7.f);
        dirty = true;
    }

    // ホバー & トグルアニメ
    const float hovStep = dt * 9.f;
    for (auto it = hovAnim_.begin(); it != hovAnim_.end();) {
        const float tgt = (it->first == hoverId_) ? 1.f : 0.f;
        it->second = Approach(it->second, tgt, hovStep);
        if (it->second <= 0.001f && tgt == 0.f) it = hovAnim_.erase(it);
        else { if (std::fabs(it->second - tgt) > 0.001f) dirty = true; ++it; }
    }
    if (hoverId_ != H_NONE && hovAnim_.find(hoverId_) == hovAnim_.end()) {
        hovAnim_[hoverId_] = 0.01f;
        dirty = true;
    }
    for (auto& [k, v] : togAnim_) {
        bool st = false;
        switch (k) {
        case H_S_SEPARATE_WIN:  st = settings_.viewerSeparateWindow; break;
        case H_S_FILTER_TOG:    st = settings_.filterEnabled; break;
        case H_S_SKIP_EMPTY:    st = settings_.skipEmptyFolders; break;
        case H_S_SUBFOLDERS:    st = settings_.includeSubfolders; break;
        case H_S_WHEEL_NAV:     st = settings_.wheelNavInViewer; break;
        case H_S_SLIDE_LOOP:    st = settings_.slideshowLoop; break;
        case H_S_SLIDE_SHUFFLE: st = settings_.slideshowShuffle; break;
        case H_S_CHECKER:       st = settings_.checkerboardBg; break;
        case H_S_CONFIRM_DEL:   st = settings_.confirmDelete; break;
        case H_S_TEMP_DISK:     st = settings_.tempDiskCache; break;
        }
        const float tgt = st ? 1.f : 0.f;
        if (std::fabs(v - tgt) > 0.001f) {
            v = Approach(v, tgt, dt * 8.f);
            dirty = true;
        }
    }

    // 同一ウィンドウ版ビューア更新
    if (mode_ == ViewMode::Viewer) {
        // キーリピート後のデバウンス完了でフルデコード＋先読みを一気に投入
        if (pendingPreloadAt_ > 0.0 && now_ >= pendingPreloadAt_ &&
            viewerVisIdx_ >= 0 && viewerVisIdx_ < static_cast<int>(visibleIndices_.size())) {
            pendingPreloadAt_ = 0.0;
            RequestPreloadAround(viewerVisIdx_, lastTravelDir_);
            SyncCurrentViewerImage();
            dirty = true;
        }
        // フル画像デコード待ち（スピナー表示中）はキャッシュ同期＋取りこぼし自己回復＋スピナー描画を継続
        if (!viewerBmp_ && !viewerSvg_ && !(viewerImg_ && viewerImg_->failed) &&
            viewerVisIdx_ >= 0 && viewerVisIdx_ < static_cast<int>(visibleIndices_.size())) {
            const ImageEntry& curE = allEntries_[visibleIndices_[viewerVisIdx_]];
            if (pendingPreloadAt_ == 0.0 && !preloadEngine_.IsTracked(curE.cacheKey)) {
                RequestPreloadAround(viewerVisIdx_, lastTravelDir_);
            }
            SyncCurrentViewerImage();
            dirty = true;
        }

        const bool keepOsd = settingsOpen_ || hoverId_ != H_NONE || (now_ - lastOsdActivity_ < 2.8);
        const float tgtOsd = keepOsd ? 1.f : 0.f;
        if (std::fabs(osdAlpha_ - tgtOsd) > 0.005f) {
            osdAlpha_ = Approach(osdAlpha_, tgtOsd, dt * (keepOsd ? 7.f : 2.5f));
            dirty = true;
        }

        // アニメーション GIF フレーム進行
        if (viewerImg_ && !viewerImg_->isSvg && viewerImg_->frames.size() > 1 && now_ >= gifNextFrameAt_) {
            gifFrameIdx_ = (gifFrameIdx_ + 1) % viewerImg_->frames.size();
            UploadViewerFrame(viewerImg_->frames[gifFrameIdx_]);
            gifNextFrameAt_ = now_ + std::max(20, viewerImg_->frames[gifFrameIdx_].delayMs) / 1000.0;
            dirty = true;
        }

        // 自動スライドショー進行
        if (slideshowPlaying_ && !visibleIndices_.empty() && now_ >= slideshowNextAt_) {
            const int n = static_cast<int>(visibleIndices_.size());
            if (settings_.slideshowShuffle && n > 1) {
                std::uniform_int_distribution<int> dist(0, n - 1);
                int pick = dist(rng_);
                if (pick == viewerVisIdx_) pick = (pick + 1) % n;
                SetViewerIndex(pick, 1, false);
            } else {
                if (!settings_.slideshowLoop && viewerVisIdx_ + 1 >= n) {
                    slideshowPlaying_ = false;
                    Toast(L"スライドショーが終了しました", 0);
                } else {
                    StepViewer(+1, false);
                }
            }
            dirty = true;
        }
    }

    // スキャン中スピナーやトースト表示中は再描画
    if (scanner_.Running() || (now_ - toastAt_ < 2.8)) {
        dirty = true;
    }

    if (dirty) {
        needsRepaint_ = false;
        Paint();
    }
}

bool App::SaveScreenshotBmp(const std::wstring& path) {
    if (!d3dDevice_ || !d3dCtx_ || !swapChain_) return false;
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
    if (FAILED(d3dDevice_->CreateTexture2D(&desc, nullptr, &stage))) return false;
    d3dCtx_->CopyResource(stage.Get(), back.Get());

    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(d3dCtx_->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;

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
    d3dCtx_->Unmap(stage.Get(), 0);
    return ok;
}

// ---------------------------------------------------------------------------
// ウィンドウプロシージャ
// ---------------------------------------------------------------------------

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<App*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleMessage(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT App::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            if (IsZoomed(hwnd_) && !fullscreen_) {
                HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(mon, &mi)) {
                    p->rgrc[0] = mi.rcWork;
                }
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
        if (!fullscreen_ && !settingsOpen_ && !pathEditActive_) {
            const int hit = HitTestHot(cx, cy);
            if (mode_ == ViewMode::Catalog) {
                const LayoutRects L = ComputeLayout();
                if (hit == H_NONE && (cy < 46.f || PtIn(L.toolbar, cx, cy) || PtIn(L.status, cx, cy))) {
                    return HTCAPTION;
                }
            } else {
                // ビューアモード: ズーム時のみ上部 48px を HTCAPTION（未ズーム時は全面クリックで OSD 切替＆ドラッグで移動）
                if ((customZoom_ || zoom_ > 1.01f) && hit == H_NONE && cy < 48.f) {
                    return HTCAPTION;
                }
            }
        }
        return HTCLIENT;
    }
    case WM_MOUSELEAVE:
        trackingMouseLeave_ = false;
        if (hoverId_ != H_NONE) {
            hoverId_ = H_NONE;
            needsRepaint_ = true;
        }
        return 0;
    case WM_CTLCOLOREDIT:
        if (pathEditHwnd_ && reinterpret_cast<HWND>(lParam) == pathEditHwnd_ && pathEditBrush_) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(0xEC, 0xEE, 0xF5));
            SetBkColor(hdc, RGB(0x18, 0x1C, 0x28));
            return reinterpret_cast<LRESULT>(pathEditBrush_);
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) == kInlinePathEditId) {
            const WORD code = HIWORD(wParam);
            if (code == 1) EndPathEdit(true);
            else if (code == 2 || code == EN_KILLFOCUS) EndPathEdit(false);
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lParam);
        mm->ptMinTrackSize.x = static_cast<LONG>(std::lround(kMinWinW * dpi_ / 96.f));
        mm->ptMinTrackSize.y = static_cast<LONG>(std::lround(kMinWinH * dpi_ / 96.f));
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
            if (pathEditActive_) EndPathEdit(false);
            ClampScrolls(ComputeLayout());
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
        if (pathEditFont_) { DeleteObject(pathEditFont_); pathEditFont_ = nullptr; }
        if (pathEditActive_) EndPathEdit(false);
        ApplyWindowIcons();
        needsRepaint_ = true;
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT) {
            if (dragKind_ == DragKind::Splitter || hoverId_ == H_SPLITTER) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (dragKind_ == DragKind::ViewerPan) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        Paint();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kTimerAnim) OnTimerTick();
        return 0;
    case WM_MOUSEMOVE: {
        const float x = GET_X_LPARAM(lParam) * 96.f / dpi_;
        const float y = GET_Y_LPARAM(lParam) * 96.f / dpi_;
        OnMouseMove(x, y, wParam);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const float x = GET_X_LPARAM(lParam) * 96.f / dpi_;
        const float y = GET_Y_LPARAM(lParam) * 96.f / dpi_;
        OnLButtonDown(x, y, false);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const float x = GET_X_LPARAM(lParam) * 96.f / dpi_;
        const float y = GET_Y_LPARAM(lParam) * 96.f / dpi_;
        OnLButtonDown(x, y, true);
        return 0;
    }
    case WM_LBUTTONUP: {
        const float x = GET_X_LPARAM(lParam) * 96.f / dpi_;
        const float y = GET_Y_LPARAM(lParam) * 96.f / dpi_;
        OnLButtonUp(x, y);
        return 0;
    }
    case WM_RBUTTONUP: {
        const float x = GET_X_LPARAM(lParam) * 96.f / dpi_;
        const float y = GET_Y_LPARAM(lParam) * 96.f / dpi_;
        OnRButtonUp(x, y);
        return 0;
    }
    case WM_XBUTTONUP: {
        const WORD btn = GET_XBUTTON_WPARAM(wParam);
        if (btn == XBUTTON1) NavigateHistory(-1);
        else if (btn == XBUTTON2) NavigateHistory(+1);
        return TRUE;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd_, &pt);
        OnMouseWheel(pt.x * 96.f / dpi_, pt.y * 96.f / dpi_, GET_WHEEL_DELTA_WPARAM(wParam), GET_KEYSTATE_WPARAM(wParam));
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
    case WM_APP_THUMB_READY: {
        std::vector<ThumbReadyItem> done;
        thumbEngine_.DrainCompleted(done);
        for (const auto& item : done) {
            if (item.generation != scanGen_) continue;
            if (item.entryIndex >= 0 && item.entryIndex < static_cast<int>(allEntries_.size())) {
                ImageEntry& e = allEntries_[item.entryIndex];
                if (item.origWidth > 0 && item.origHeight > 0 && !e.dimsKnown) {
                    e.width = item.origWidth;
                    e.height = item.origHeight;
                    e.dimsKnown = true;
                }
            }
        }
        needsRepaint_ = true;
        return 0;
    }
    case WM_APP_IMAGE_READY:
        preloadEngine_.ConsumeNotify();
        SyncCurrentViewerImage();
        needsRepaint_ = true;
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd_);
        return 0;
    case WM_DESTROY:
        if (!viewers_.empty()) {
            viewers_.front()->SaveGeometryIfPrimary();
            viewers_.clear();
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}
