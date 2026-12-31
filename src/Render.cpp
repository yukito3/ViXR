#include "App.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace D2D1;

namespace {

inline D2D1_COLOR_F C(uint32_t rgb, float a = 1.f) { return ColorF(rgb, a); }
inline D2D1_RECT_F Inflate(const D2D1_RECT_F& r, float d) { return RectF(r.left - d, r.top - d, r.right + d, r.bottom + d); }
inline float Clamp01(float v) { return std::clamp(v, 0.f, 1.f); }
inline float EaseOut(float t) {
    t = Clamp01(t);
    return 1.f - (1.f - t) * (1.f - t) * (1.f - t);
}

// Segoe Fluent Icons / Segoe MDL2 Assets グリフ
constexpr const wchar_t* IC_CLOSE       = L"\xE8BB";
constexpr const wchar_t* IC_MINIMIZE    = L"\xE921";
constexpr const wchar_t* IC_MAXIMIZE    = L"\xE922";
constexpr const wchar_t* IC_RESTORE     = L"\xE923";
constexpr const wchar_t* IC_SETTINGS    = L"\xE713";
constexpr const wchar_t* IC_FOLDER      = L"\xE8B7";
constexpr const wchar_t* IC_FOLDER_OPEN = L"\xE838";
constexpr const wchar_t* IC_DRIVE       = L"\xEDA2";
constexpr const wchar_t* IC_FILTER      = L"\xE71C";
constexpr const wchar_t* IC_PLAY        = L"\xE768";
constexpr const wchar_t* IC_PAUSE       = L"\xE769";
constexpr const wchar_t* IC_BACK        = L"\xE72B";
constexpr const wchar_t* IC_FWD         = L"\xE72A";
constexpr const wchar_t* IC_UP          = L"\xE74A";
constexpr const wchar_t* IC_CHEV_RIGHT  = L"\xE76C";
constexpr const wchar_t* IC_CHEV_DOWN   = L"\xE70D";
constexpr const wchar_t* IC_CHEV_LEFT   = L"\xE76B";
constexpr const wchar_t* IC_STAR_OUT    = L"\xE734";
constexpr const wchar_t* IC_STAR_FILL   = L"\xE735";
constexpr const wchar_t* IC_TREE        = L"\xE8FD";
constexpr const wchar_t* IC_SUBFOLDER   = L"\xE8F4";
constexpr const wchar_t* IC_SORT_ASC    = L"\xE74A";
constexpr const wchar_t* IC_SORT_DESC   = L"\xE74B";
constexpr const wchar_t* IC_ROTATE      = L"\xE7AD";
constexpr const wchar_t* IC_FLIP        = L"\xE7A1";
constexpr const wchar_t* IC_FIT         = L"\xE740";
constexpr const wchar_t* IC_FULLSCREEN  = L"\xE740";
constexpr const wchar_t* IC_GRID        = L"\xF0E2";
constexpr const wchar_t* IC_CHECK       = L"\xE73E";
constexpr const wchar_t* IC_WARNING     = L"\xE7BA";
constexpr const wchar_t* IC_INFO        = L"\xE946";
constexpr const wchar_t* IC_IMAGE       = L"\xEB9F";
constexpr const wchar_t* IC_TRASH       = L"\xE74D";
constexpr const wchar_t* IC_SKIP_BACK   = L"\xE892";
constexpr const wchar_t* IC_SKIP_FWD    = L"\xE893";
constexpr const wchar_t* IC_PIN         = L"\xE718";

} // namespace

// ---------------------------------------------------------------------------
// 描画ヘルパー
// ---------------------------------------------------------------------------

ID2D1SolidColorBrush* App::B(D2D1_COLOR_F c) {
    curBrush_->SetColor(c);
    return curBrush_;
}

void App::FillAccent(const D2D1_ROUNDED_RECT& rr, float opacity) {
    curAccent_->SetStartPoint(Point2F(rr.rect.left, rr.rect.top));
    curAccent_->SetEndPoint(Point2F(rr.rect.right, rr.rect.bottom));
    curAccent_->SetOpacity(opacity);
    curDc_->FillRoundedRectangle(rr, curAccent_);
}

void App::DrawAccentBorder(const D2D1_ROUNDED_RECT& rr, float strokeW, float opacity) {
    curAccent_->SetStartPoint(Point2F(rr.rect.left, rr.rect.top));
    curAccent_->SetEndPoint(Point2F(rr.rect.right, rr.rect.bottom));
    curAccent_->SetOpacity(opacity);
    curDc_->DrawRoundedRectangle(rr, curAccent_, strokeW);
}

void App::Txt(const std::wstring& s, const D2D1_RECT_F& rc, IDWriteTextFormat* f,
              D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align) {
    if (!f || s.empty() || rc.right <= rc.left) return;
    f->SetTextAlignment(align);
    curDc_->DrawText(s.c_str(), static_cast<UINT32>(s.size()), f, rc, B(col), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void App::Ico(const wchar_t* glyph, const D2D1_RECT_F& rc, IDWriteTextFormat* f, D2D1_COLOR_F col) {
    if (!f || !glyph) return;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    curDc_->DrawText(glyph, static_cast<UINT32>(wcslen(glyph)), f, rc, B(col), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float App::TextW(const std::wstring& s, IDWriteTextFormat* f) {
    if (!f || s.empty()) return 0.f;
    ComPtr<IDWriteTextLayout> lay;
    if (FAILED(dw_->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f, 4096.f, 64.f, &lay))) return 0.f;
    DWRITE_TEXT_METRICS m{};
    lay->GetMetrics(&m);
    return std::ceil(m.widthIncludingTrailingWhitespace);
}

void App::AddHot(const D2D1_RECT_F& rc, int id) {
    D2D1_RECT_F r = rc;
    if (hotClipOn_) {
        r.left = std::max(r.left, hotClip_.left);
        r.top = std::max(r.top, hotClip_.top);
        r.right = std::min(r.right, hotClip_.right);
        r.bottom = std::min(r.bottom, hotClip_.bottom);
        if (r.right <= r.left || r.bottom <= r.top) return;
    }
    hots_.push_back(HotRect{r, id});
}

float App::Hov(int id) const {
    auto it = hovAnim_.find(id);
    float v = (it == hovAnim_.end()) ? 0.f : it->second;
    if (pressedId_ == id) v = 1.f;
    return v;
}

float App::Tog(int id, bool state) {
    return togAnim_.try_emplace(id, state ? 1.f : 0.f).first->second;
}

void App::DrawSpinner(float cx, float cy, float r, D2D1_COLOR_F col) {
    const int n = 10;
    const float phase = static_cast<float>(std::fmod(now_ * 1.4, 1.0)) * n;
    for (int i = 0; i < n; ++i) {
        const float a = 6.2831853f * i / n;
        const float k = std::fmod(i - phase + n, static_cast<float>(n)) / n;
        D2D1_COLOR_F c = col;
        c.a *= 0.15f + 0.85f * k;
        curDc_->FillEllipse(Ellipse(Point2F(cx + std::cos(a) * r, cy + std::sin(a) * r), r * 0.2f, r * 0.2f), B(c));
    }
}

void App::DrawAppLogo(const D2D1_RECT_F& rc) {
    FillAccent(RoundedRect(rc, 7.f, 7.f), 1.f);
    Ico(IC_IMAGE, rc, fIconS_.Get(), C(0xFFFFFF));
}

void App::DrawCheckerboard(const D2D1_RECT_F& rc, float cellSize) {
    curDc_->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_ALIASED);
    curDc_->FillRectangle(rc, B(C(0x191C26)));
    const int nx = static_cast<int>(std::ceil((rc.right - rc.left) / cellSize));
    const int ny = static_cast<int>(std::ceil((rc.bottom - rc.top) / cellSize));
    auto* br = B(C(0x252A38));
    for (int iy = 0; iy < ny; ++iy) {
        for (int ix = (iy & 1); ix < nx; ix += 2) {
            curDc_->FillRectangle(RectF(rc.left + ix * cellSize, rc.top + iy * cellSize,
                                        rc.left + (ix + 1) * cellSize, rc.top + (iy + 1) * cellSize), br);
        }
    }
    curDc_->PopAxisAlignedClip();
}

void App::DrawSegmented(const D2D1_RECT_F& rc, const std::vector<std::pair<std::wstring, int>>& items, int selId) {
    curDc_->FillRoundedRectangle(RoundedRect(rc, 8.f, 8.f), B(C(0xFFFFFF, 0.06f)));
    const float pad = 2.5f;
    const float w = (rc.right - rc.left - pad * 2.f) / static_cast<float>(items.size());
    float x = rc.left + pad;
    for (const auto& [label, id] : items) {
        const D2D1_RECT_F seg = RectF(x, rc.top + pad, x + w, rc.bottom - pad);
        const bool sel = (id == selId);
        const float hv = Hov(id);
        if (sel) curDc_->FillRoundedRectangle(RoundedRect(seg, 6.f, 6.f), B(C(0xFFFFFF, 0.16f)));
        else if (hv > 0.f) curDc_->FillRoundedRectangle(RoundedRect(seg, 6.f, 6.f), B(C(0xFFFFFF, 0.06f * hv)));
        Txt(label, seg, fSmallB_.Get(), C(sel ? Theme::kText : Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHot(seg, id);
        x += w;
    }
}

float App::DrawChip(float x, float y, const wchar_t* icon, D2D1_COLOR_F iconCol, bool spinner,
                    const std::wstring& bold, const std::wstring& text, int hotId, bool alignRight) {
    const float h = 30.f, pad = 11.f;
    const bool lead = (icon != nullptr) || spinner;
    const float bw = TextW(bold, fSmallB_.Get());
    const float tw = TextW(text, fSmall_.Get());
    const bool iconOnly = lead && !spinner && bw <= 0.f && tw <= 0.f;
    const float w = iconOnly ? 32.f : (pad + (lead ? 20.f : 0.f) + bw + (bw > 0.f && tw > 0.f ? 7.f : 0.f) + tw + pad);
    const float left = alignRight ? (x - w) : x;
    const D2D1_RECT_F rc = RectF(left, y, left + w, y + h);
    const float hv = hotId ? Hov(hotId) : 0.f;
    const float a = (mode_ == ViewMode::Viewer) ? osdAlpha_ : 1.f;

    curDc_->FillRoundedRectangle(RoundedRect(rc, h / 2.f, h / 2.f), B(C(0x0A0C12, (0.76f + 0.14f * hv) * a)));
    curDc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), h / 2.f, h / 2.f), B(C(0xFFFFFF, (0.11f + 0.12f * hv) * a)), 1.f);

    if (iconOnly) {
        D2D1_COLOR_F ic = iconCol; ic.a *= a;
        Ico(icon, rc, fIconS_.Get(), ic);
    } else {
        float cx = left + pad;
        if (spinner) {
            D2D1_COLOR_F sc = C(Theme::kAccent2, a);
            DrawSpinner(cx + 7.f, y + h / 2.f, 6.f, sc);
            cx += 20.f;
        } else if (icon) {
            D2D1_COLOR_F ic = iconCol; ic.a *= a;
            Ico(icon, RectF(cx - 3.f, y, cx + 17.f, y + h), fIconS_.Get(), ic);
            cx += 20.f;
        }
        if (bw > 0.f) {
            Txt(bold, RectF(cx, y, cx + bw + 2.f, y + h), fSmallB_.Get(), C(Theme::kText, a));
            cx += bw + 7.f;
        }
        if (tw > 0.f) {
            Txt(text, RectF(cx, y, cx + tw + 2.f, y + h), fSmall_.Get(), C(0xC9CEDB, a));
        }
    }
    if (hotId && a > 0.2f) AddHot(rc, hotId);
    return alignRight ? (left - 6.f) : (rc.right + 6.f);
}

// ---------------------------------------------------------------------------
// 画面全体の描画
// ---------------------------------------------------------------------------

void App::Paint() {
    if (!dc_ || !swapChain_) {
        if (!CreateSwapChainResources()) return;
    }
    now_ = NowSec();
    RenderScene(dc_.Get());

    HRESULT hr = swapChain_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        CreateSwapChainResources();
    }
}

void App::RenderScene(ID2D1DeviceContext5* dc) {
    curDc_ = dc;
    curBrush_ = brush_.Get();
    curAccent_ = accent_.Get();

    const LayoutRects L = ComputeLayout();
    ClampScrolls(L);

    curDc_->BeginDraw();
    curDc_->SetTransform(Matrix3x2F::Identity());
    curDc_->Clear(C(mode_ == ViewMode::Viewer ? Theme::kStageBg : Theme::kBg));
    hots_.clear();
    hotClipOn_ = false;

    if (mode_ == ViewMode::Catalog) {
        DrawCatalog(L);
        DrawTitleBar(L);
        DrawStatusBar(L);
    } else {
        DrawViewer(L);
        DrawViewerOsd(L);
    }

    DrawExifPanel(L);
    DrawSettingsDrawer(L);
    DrawToast(L);

    HRESULT hr = curDc_->EndDraw();
    curDc_ = nullptr;
    curBrush_ = nullptr;
    curAccent_ = nullptr;
    if (hr == D2DERR_RECREATE_TARGET) {
        CreateSwapChainResources();
    }
}

// ---------------------------------------------------------------------------
// カスタムタイトルバー（カタログモード）
// ---------------------------------------------------------------------------

void App::DrawTitleBar(const LayoutRects& L) {
    const float h = L.title.bottom;
    curDc_->FillRectangle(L.title, B(C(Theme::kBar)));
    curDc_->DrawLine(Point2F(0, h - 0.5f), Point2F(L.W, h - 0.5f), B(C(0xFFFFFF, 0.07f)));

    // アプリロゴ & タイトル
    DrawAppLogo(RectF(12.f, (h - 24.f) / 2.f, 36.f, (h + 24.f) / 2.f));
    float x = 44.f;
    const std::wstring appName = L"ViXR";
    const float nw = TextW(appName, fTitle_.Get());
    Txt(appName, RectF(x, 0, x + nw + 4.f, h), fTitle_.Get(), C(Theme::kText));
    x += nw + 14.f;

    auto iconBtn = [&](float bx, const wchar_t* glyph, int id, bool active = false, bool enabled = true, bool redHover = false) -> float {
        const D2D1_RECT_F rc = RectF(bx, 8.f, bx + 30.f, h - 8.f);
        const float hv = enabled ? Hov(id) : 0.f;
        if (redHover && hv > 0.f) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(Theme::kRed, 0.88f * hv)));
        } else if (active) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(Theme::kAccent1, 0.28f)));
        } else if (hv > 0.f) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(0xFFFFFF, 0.08f * hv)));
        }
        const uint32_t col = !enabled ? Theme::kText3 : (redHover && hv > 0.5f ? 0xFFFFFF : (active ? Theme::kText : Theme::kText2));
        Ico(glyph, rc, fIconS_.Get(), C(col));
        if (enabled) AddHot(rc, id);
        return bx + 32.f;
    };

    // ナビゲーションボタン（戻る / 進む / 上へ / 前後フォルダ）
    x = iconBtn(x, IC_BACK, H_NAV_BACK, false, historyPos_ > 0);
    x = iconBtn(x, IC_FWD, H_NAV_FWD, false, historyPos_ + 1 < static_cast<int>(history_.size()));
    x = iconBtn(x, IC_UP, H_NAV_UP, false, !ParentDirPath(currentFolder_).empty());
    x += 4.f;
    x = iconBtn(x, IC_SKIP_BACK, H_FOLDER_PREV, false, true);
    x = iconBtn(x, IC_SKIP_FWD, H_FOLDER_NEXT, false, true);
    x += 6.f;

    // 右側ボタン群
    float rx = L.W - 8.f;
    auto rightBtn = [&](const wchar_t* glyph, int id, bool active = false, bool redHover = false) {
        rx -= 34.f;
        const D2D1_RECT_F rc = RectF(rx, 8.f, rx + 32.f, h - 8.f);
        const float hv = Hov(id);
        if (redHover && hv > 0.f) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(Theme::kRed, 0.90f * hv)));
        } else if (active) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(Theme::kAccent1, 0.28f)));
        } else if (hv > 0.f) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(0xFFFFFF, 0.08f * hv)));
        }
        const uint32_t col = (redHover && hv > 0.5f) ? 0xFFFFFF : (active ? Theme::kText : Theme::kText2);
        Ico(glyph, rc, (id == H_CLOSE || id == H_MAXIMIZE || id == H_MINIMIZE) ? fIconXS_.Get() : fIconS_.Get(), C(col));
        AddHot(rc, id);
        rx -= 2.f;
    };

    rightBtn(IC_CLOSE, H_CLOSE, false, true);
    rightBtn(IsZoomed(hwnd_) ? IC_RESTORE : IC_MAXIMIZE, H_MAXIMIZE);
    rightBtn(IC_MINIMIZE, H_MINIMIZE);
    rx -= 6.f;
    rightBtn(IC_SETTINGS, H_SETTINGS, settingsOpen_);

    // 除外フィルタ状態ピル
    {
        std::wstring fLabel;
        if (settings_.filterEnabled) {
            wchar_t fb[96];
            swprintf_s(fb, L"除外 ON  ≥%d×%d / %dKB", settings_.minWidth, settings_.minHeight, settings_.minFileKB);
            fLabel = fb;
        } else {
            fLabel = L"除外 OFF";
        }
        const float fw = TextW(fLabel, fSmallB_.Get()) + 34.f;
        if (rx - fw - 12.f > x + 150.f) {
            rx -= fw + 6.f;
            const D2D1_RECT_F pill = RectF(rx, 9.f, rx + fw, h - 9.f);
            const float hv = Hov(H_FILTER_PILL);
            if (settings_.filterEnabled) {
                curDc_->FillRoundedRectangle(RoundedRect(pill, 14.f, 14.f), B(C(Theme::kAccent2, 0.16f + 0.08f * hv)));
                curDc_->DrawRoundedRectangle(RoundedRect(Inflate(pill, -0.5f), 14.f, 14.f), B(C(Theme::kAccent2, 0.55f)), 1.f);
            } else {
                curDc_->FillRoundedRectangle(RoundedRect(pill, 14.f, 14.f), B(C(0xFFFFFF, 0.06f + 0.05f * hv)));
            }
            Ico(IC_FILTER, RectF(pill.left + 6.f, pill.top, pill.left + 26.f, pill.bottom), fIconXS_.Get(),
                C(settings_.filterEnabled ? Theme::kAccent2 : Theme::kText3));
            Txt(fLabel, RectF(pill.left + 26.f, pill.top, pill.right - 8.f, pill.bottom), fSmallB_.Get(),
                C(settings_.filterEnabled ? Theme::kText : Theme::kText2));
            AddHot(pill, H_FILTER_PILL);
            rx -= 6.f;
        }
    }

    // お気に入り星ボタン
    const bool isFav = settings_.IsFavorite(currentFolder_);
    {
        rx -= 30.f;
        const D2D1_RECT_F starRc = RectF(rx, 9.f, rx + 28.f, h - 9.f);
        const float hv = Hov(H_FAV_STAR);
        if (hv > 0.f) curDc_->FillRoundedRectangle(RoundedRect(starRc, 7.f, 7.f), B(C(0xFFFFFF, 0.08f * hv)));
        Ico(isFav ? IC_STAR_FILL : IC_STAR_OUT, starRc, fIconS_.Get(), C(isFav ? Theme::kAmber : Theme::kText3));
        AddHot(starRc, H_FAV_STAR);
        rx -= 6.f;
    }

    // 案C: フォルダアイコンクリックでインラインテキストボックス化、パス文字列自体はスタティック表示（掴んでウィンドウ移動可能）
    const float pathMaxW = rx - x - 6.f;
    if (pathMaxW > 60.f) {
        const D2D1_RECT_F iconRc = RectF(x, 8.f, x + 30.f, h - 8.f);
        const float hv = Hov(H_PATH_EDIT);
        if (pathEditActive_) {
            curDc_->FillRoundedRectangle(RoundedRect(iconRc, 7.f, 7.f), B(C(Theme::kAccent1, 0.28f)));
        } else {
            curDc_->FillRoundedRectangle(RoundedRect(iconRc, 7.f, 7.f), B(C(0xFFFFFF, 0.06f + 0.09f * hv)));
            curDc_->DrawRoundedRectangle(RoundedRect(Inflate(iconRc, -0.5f), 7.f, 7.f), B(C(0xFFFFFF, 0.08f + 0.12f * hv)), 1.f);
        }
        Ico(IC_FOLDER_OPEN, iconRc, fIconS_.Get(), C(Theme::kAccent2));
        AddHot(iconRc, H_PATH_EDIT);

        // パス文字列エリア（編集枠の位置として記録。通常時はホット領域にしない＝ドラッグ移動可能！）
        const D2D1_RECT_F textArea = RectF(iconRc.right + 6.f, 8.f, x + pathMaxW, h - 8.f);
        pathEditRc_ = textArea;
        if (pathEditActive_) {
            curDc_->FillRoundedRectangle(RoundedRect(textArea, 8.f, 8.f), B(C(0x181C28)));
            DrawAccentBorder(RoundedRect(Inflate(textArea, -0.5f), 8.f, 8.f), 1.4f, 0.9f);
        } else {
            Txt(currentFolder_, RectF(textArea.left + 4.f, textArea.top, textArea.right - 4.f, textArea.bottom),
                fSmall_.Get(), C(Theme::kText2));
        }
    } else {
        pathEditRc_ = RectF(0, 0, 0, 0);
    }
}

// ---------------------------------------------------------------------------
// カタログ画面（左ツリー＋スプリッタ＋サブツールバー＋仮想サムネイルグリッド）
// ---------------------------------------------------------------------------

void App::DrawCatalog(const LayoutRects& L) {
    if (settings_.showTree && L.tree.right > L.tree.left) {
        DrawFolderTree(L);
        // スプリッタ
        const float hv = Hov(H_SPLITTER);
        curDc_->FillRectangle(L.splitter, B(C(Theme::kBg)));
        const float midX = (L.splitter.left + L.splitter.right) * 0.5f;
        curDc_->DrawLine(Point2F(midX, L.splitter.top), Point2F(midX, L.splitter.bottom),
                         B(C(hv > 0.f ? Theme::kAccent2 : 0xFFFFFF, hv > 0.f ? 0.65f : 0.08f)), hv > 0.f ? 2.f : 1.f);
        AddHot(L.splitter, H_SPLITTER);
    }
    DrawCatalogToolbar(L);
    DrawThumbnailGrid(L);
}

void App::DrawFolderTree(const LayoutRects& L) {
    curDc_->FillRectangle(L.tree, B(C(Theme::kPanel)));
    curDc_->PushAxisAlignedClip(L.tree, D2D1_ANTIALIAS_MODE_ALIASED);
    hotClip_ = L.tree;
    hotClipOn_ = true;

    const float rowH = 28.f;
    const float padTop = 8.f;
    const float sbW = 8.f;
    treeContentH_ = padTop * 2.f + static_cast<float>(treeNodes_.size()) * rowH;

    const std::wstring curLower = ToLowerW(currentFolder_);
    const int firstIdx = std::max(0, static_cast<int>(std::floor((treeScroll_ - padTop) / rowH)));
    const int lastIdx = std::min(static_cast<int>(treeNodes_.size()) - 1,
                                 static_cast<int>(std::ceil((treeScroll_ + (L.tree.bottom - L.tree.top) - padTop) / rowH)));

    for (int i = firstIdx; i <= lastIdx; ++i) {
        const TreeNode& n = treeNodes_[i];
        const float y = L.tree.top + padTop + i * rowH - treeScroll_;
        const D2D1_RECT_F rowRc = RectF(L.tree.left + 6.f, y, L.tree.right - sbW - 4.f, y + rowH - 2.f);

        if (n.isFavoriteHeader) {
            Ico(IC_STAR_FILL, RectF(rowRc.left + 4.f, rowRc.top, rowRc.left + 22.f, rowRc.bottom), fIconXS_.Get(), C(Theme::kAmber));
            Txt(n.label, RectF(rowRc.left + 24.f, rowRc.top, rowRc.right, rowRc.bottom), fTiny_.Get(), C(Theme::kText3));
            continue;
        }

        const bool isCurrent = (!n.isFavoriteItem && ToLowerW(n.path) == curLower) ||
                               (n.isFavoriteItem && ToLowerW(n.path) == curLower);
        const int id = H_TREE_BASE + i;
        const float hv = Hov(id);
        if (isCurrent) {
            curDc_->FillRoundedRectangle(RoundedRect(rowRc, 7.f, 7.f), B(C(Theme::kAccent1, 0.24f)));
            DrawAccentBorder(RoundedRect(Inflate(rowRc, -0.5f), 7.f, 7.f), 1.f, 0.55f);
        } else if (hv > 0.f) {
            curDc_->FillRoundedRectangle(RoundedRect(rowRc, 7.f, 7.f), B(C(0xFFFFFF, 0.06f * hv)));
        }

        const float indent = n.isFavoriteItem ? 10.f : (8.f + n.depth * 14.f);
        float cx = rowRc.left + indent;

        if (!n.isFavoriteItem) {
            const D2D1_RECT_F chevRc = RectF(cx - 2.f, rowRc.top, cx + 16.f, rowRc.bottom);
            if (n.hasChildren) {
                Ico(n.expanded ? IC_CHEV_DOWN : IC_CHEV_RIGHT, chevRc, fIconXS_.Get(), C(Theme::kText3));
                AddHot(chevRc, H_TREE_CHEVRON + i);
            }
            cx += 16.f;
        }

        const wchar_t* glyph = n.isFavoriteItem ? IC_STAR_FILL : (n.isDrive ? IC_DRIVE : (n.expanded ? IC_FOLDER_OPEN : IC_FOLDER));
        const uint32_t gCol = n.isFavoriteItem ? Theme::kAmber : (isCurrent ? Theme::kAccent2 : Theme::kText2);
        Ico(glyph, RectF(cx, rowRc.top, cx + 18.f, rowRc.bottom), fIconXS_.Get(), C(gCol));
        cx += 22.f;

        Txt(n.label, RectF(cx, rowRc.top, rowRc.right - 6.f, rowRc.bottom),
            isCurrent ? fSmallB_.Get() : fSmall_.Get(), C(isCurrent ? Theme::kText : Theme::kText2));

        // シェブロン以外の行全体をクリック対象に
        AddHot(RectF(n.isFavoriteItem ? rowRc.left : (rowRc.left + indent + 16.f), rowRc.top, rowRc.right, rowRc.bottom), id);
    }

    // ツリー用スクロールバー
    const float viewH = L.tree.bottom - L.tree.top;
    if (treeContentH_ > viewH + 1.f) {
        const D2D1_RECT_F track = RectF(L.tree.right - 8.f, L.tree.top + 4.f, L.tree.right - 2.f, L.tree.bottom - 4.f);
        treeScrollTrackRc_ = track;
        const float trackH = track.bottom - track.top;
        const float thumbH = std::max(28.f, trackH * (viewH / treeContentH_));
        const float ratio = treeScroll_ / std::max(1.f, treeContentH_ - viewH);
        const float ty = track.top + ratio * (trackH - thumbH);
        const D2D1_RECT_F th = RectF(track.left, ty, track.right, ty + thumbH);
        const float hv = Hov(H_TREE_SCROLLBAR);
        curDc_->FillRoundedRectangle(RoundedRect(th, 3.f, 3.f), B(C(0xFFFFFF, 0.16f + 0.18f * hv)));
        AddHot(track, H_TREE_SCROLLBAR);
    }

    hotClipOn_ = false;
    curDc_->PopAxisAlignedClip();
}

void App::DrawCatalogToolbar(const LayoutRects& L) {
    const D2D1_RECT_F tb = L.toolbar;
    curDc_->FillRectangle(tb, B(C(Theme::kBg)));
    curDc_->DrawLine(Point2F(tb.left, tb.bottom - 0.5f), Point2F(tb.right, tb.bottom - 0.5f), B(C(0xFFFFFF, 0.06f)));

    float x = tb.left + 12.f;
    const float cy = (tb.top + tb.bottom) * 0.5f;

    auto drawToggleBtn = [&](const D2D1_RECT_F& rc, const wchar_t* glyph, const std::wstring& lbl, bool on, int id) {
        const float hv = Hov(id);
        if (on) {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(Theme::kAccent1, 0.22f + 0.10f * hv)));
            curDc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), 7.f, 7.f),
                                         B(C(Theme::kAccent2, 0.55f + 0.20f * hv)), 1.f);
        } else {
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(0xFFFFFF, 0.06f + 0.08f * hv)));
            curDc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), 7.f, 7.f),
                                         B(C(0xFFFFFF, 0.08f + 0.08f * hv)), 1.f);
        }
        Ico(glyph, RectF(rc.left + 6.f, rc.top, rc.left + 22.f, rc.bottom), fIconXS_.Get(),
            C(on ? Theme::kAccent2 : Theme::kText2));
        Txt(lbl, RectF(rc.left + 23.f, rc.top, rc.right - 6.f, rc.bottom), fSmallB_.Get(),
            C(on ? Theme::kText : Theme::kText2));
        AddHot(rc, id);
    };

    // 左端: フォルダツリー表示 & サブフォルダ含有トグルボタン
    {
        const float tw = 70.f;
        drawToggleBtn(RectF(x, cy - 13.f, x + tw, cy + 13.f), IC_TREE, L"ツリー", settings_.showTree, H_TOGGLE_TREE);
        x += tw + 6.f;
        const float sw = 98.f;
        drawToggleBtn(RectF(x, cy - 13.f, x + sw, cy + 13.f), IC_SUBFOLDER, L"サブフォルダ", settings_.includeSubfolders, H_TOGGLE_SUBFOLDERS);
        x += sw + 12.f;
    }

    // 件数バッジ＋プログレッシブスキャン中スピナー
    if (!visibleIndices_.empty()) {
        std::wstring cnt = std::to_wstring(visibleIndices_.size()) + L" 枚";
        const float cw = TextW(cnt, fSmallB_.Get());
        Txt(cnt, RectF(x, tb.top, x + cw + 4.f, tb.bottom), fSmallB_.Get(), C(Theme::kText));
        x += cw + 8.f;
        if (excludedCount_ > 0) {
            std::wstring ex = L"除外 " + std::to_wstring(excludedCount_);
            const float ew = TextW(ex, fTiny_.Get()) + 14.f;
            const D2D1_RECT_F er = RectF(x, cy - 10.f, x + ew, cy + 10.f);
            curDc_->FillRoundedRectangle(RoundedRect(er, 10.f, 10.f), B(C(Theme::kAmber, 0.16f)));
            Txt(ex, er, fTiny_.Get(), C(Theme::kAmber), DWRITE_TEXT_ALIGNMENT_CENTER);
            x += ew + 8.f;
        }
        if (scanner_.Running()) {
            DrawSpinner(x + 7.f, cy, 5.5f, C(Theme::kAccent2));
            x += 18.f;
            std::wstring s = L"読込中…";
            const float sw = TextW(s, fTiny_.Get());
            Txt(s, RectF(x, tb.top, x + sw + 4.f, tb.bottom), fTiny_.Get(), C(Theme::kText3));
            x += sw + 8.f;
        }
    } else if (scanner_.Running()) {
        DrawSpinner(x + 8.f, cy, 6.f, C(Theme::kAccent2));
        x += 22.f;
        std::wstring s = L"スキャン中… (" + std::to_wstring(scanner_.ScannedCount()) + L")";
        const float sw = TextW(s, fSmall_.Get());
        Txt(s, RectF(x, tb.top, x + sw + 4.f, tb.bottom), fSmall_.Get(), C(Theme::kText2));
        x += sw + 12.f;
    } else {
        std::wstring cnt = !subfolders_.empty()
                               ? (L"サブフォルダ " + std::to_wstring(subfolders_.size()) + L" 件")
                               : L"0 枚";
        const float cw = TextW(cnt, fSmallB_.Get());
        Txt(cnt, RectF(x, tb.top, x + cw + 4.f, tb.bottom), fSmallB_.Get(),
            C(!subfolders_.empty() ? Theme::kAccent2 : Theme::kText));
        x += cw + 8.f;
        if (excludedCount_ > 0) {
            std::wstring ex = L"除外 " + std::to_wstring(excludedCount_);
            const float ew = TextW(ex, fTiny_.Get()) + 14.f;
            const D2D1_RECT_F er = RectF(x, cy - 10.f, x + ew, cy + 10.f);
            curDc_->FillRoundedRectangle(RoundedRect(er, 10.f, 10.f), B(C(Theme::kAmber, 0.16f)));
            Txt(ex, er, fTiny_.Get(), C(Theme::kAmber), DWRITE_TEXT_ALIGNMENT_CENTER);
            x += ew + 10.f;
        }
    }

    // 右側から配置: EXIF 表示有無 → スライドショー開始ボタン → サムネイルサイズスライダー → ソート
    float rx = tb.right - 12.f;

    // 右端: EXIF 表示有無トグルボタン
    {
        const float ew = 64.f;
        drawToggleBtn(RectF(rx - ew, cy - 13.f, rx, cy + 13.f), IC_INFO, L"EXIF", exifOpen_, H_EXIF_TOGGLE);
        rx -= ew + 10.f;
    }

    // スライドショー開始ボタン（別ウィンドウ時は押すたびに独立スライドショー窓を追加起動）
    {
        int activeViewers = 0;
        for (const auto& v : viewers_) {
            if (v && !v->isClosed()) ++activeViewers;
        }
        const std::wstring label = (settings_.viewerSeparateWindow && activeViewers > 0)
                                       ? (L"新規スライド (" + std::to_wstring(activeViewers) + L")")
                                       : L"スライドショー";
        const float w = (settings_.viewerSeparateWindow && activeViewers > 0) ? 132.f : 112.f;
        const D2D1_RECT_F rc = RectF(rx - w, cy - 13.f, rx, cy + 13.f);
        const bool en = !visibleIndices_.empty();
        const float hv = en ? Hov(H_START_SLIDE) : 0.f;
        if (en) FillAccent(RoundedRect(rc, 8.f, 8.f), 0.86f + 0.14f * hv);
        else curDc_->FillRoundedRectangle(RoundedRect(rc, 8.f, 8.f), B(C(0xFFFFFF, 0.06f)));
        Ico(IC_PLAY, RectF(rc.left + 8.f, rc.top, rc.left + 26.f, rc.bottom), fIconXS_.Get(), C(en ? 0xFFFFFF : Theme::kText3));
        Txt(label, RectF(rc.left + 26.f, rc.top, rc.right - 6.f, rc.bottom), fSmallB_.Get(), C(en ? 0xFFFFFF : Theme::kText3));
        if (en) AddHot(rc, H_START_SLIDE);
        rx -= w + 12.f;
    }

    // サムネイルサイズ調整（- [スライダー] + 180px）
    if (rx - x > 210.f) {
        std::wstring pxTxt = std::to_wstring(settings_.thumbSize) + L"px";
        const float pw = 40.f;
        Txt(pxTxt, RectF(rx - pw, tb.top, rx, tb.bottom), fTiny_.Get(), C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_TRAILING);
        rx -= pw + 4.f;

        auto tinyBtn = [&](const wchar_t* lbl, int id) {
            rx -= 22.f;
            const D2D1_RECT_F brc = RectF(rx, cy - 11.f, rx + 22.f, cy + 11.f);
            const float hv = Hov(id);
            curDc_->FillRoundedRectangle(RoundedRect(brc, 6.f, 6.f), B(C(0xFFFFFF, 0.06f + 0.08f * hv)));
            Txt(lbl, brc, fSmallB_.Get(), C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHot(brc, id);
            rx -= 4.f;
        };

        tinyBtn(L"+", H_THUMB_PLUS);

        // スライダー本体
        const float slW = 88.f;
        rx -= slW;
        const D2D1_RECT_F slRc = RectF(rx, cy - 10.f, rx + slW, cy + 10.f);
        thumbSliderRc_ = slRc;
        const float t = std::clamp((settings_.thumbSize - 80.f) / 280.f, 0.f, 1.f);
        const D2D1_RECT_F track = RectF(slRc.left, cy - 2.f, slRc.right, cy + 2.f);
        curDc_->FillRoundedRectangle(RoundedRect(track, 2.f, 2.f), B(C(0xFFFFFF, 0.14f)));
        FillAccent(RoundedRect(RectF(track.left, track.top, track.left + slW * t, track.bottom), 2.f, 2.f), 1.f);
        curDc_->FillEllipse(Ellipse(Point2F(track.left + slW * t, cy), 6.f, 6.f), B(C(0xFFFFFF)));
        AddHot(slRc, H_THUMB_SLIDER);
        rx -= 4.f;

        tinyBtn(L"−", H_THUMB_MINUS);
        rx -= 8.f;
    }

    // ソート切替
    if (rx - x > 220.f) {
        // 昇順・降順ボタン
        rx -= 26.f;
        const D2D1_RECT_F dirRc = RectF(rx, cy - 12.f, rx + 26.f, cy + 12.f);
        const float hv = Hov(H_SORT_DIR);
        curDc_->FillRoundedRectangle(RoundedRect(dirRc, 7.f, 7.f), B(C(0xFFFFFF, 0.06f + 0.08f * hv)));
        Ico(settings_.sortDesc ? IC_SORT_DESC : IC_SORT_ASC, dirRc, fIconXS_.Get(), C(Theme::kAccent2));
        AddHot(dirRc, H_SORT_DIR);
        rx -= 6.f;

        const float segW = 200.f;
        const D2D1_RECT_F segRc = RectF(rx - segW, cy - 13.f, rx, cy + 13.f);
        const int selSort = H_SORT_NAME + static_cast<int>(settings_.sortField);
        DrawSegmented(segRc, {
            {L"名前", H_SORT_NAME},
            {L"日時", H_SORT_MODIFIED},
            {L"サイズ", H_SORT_SIZE},
            {L"解像度", H_SORT_RES},
        }, selSort);
    }
}

void App::DrawThumbnailGrid(const LayoutRects& L) {
    curDc_->FillRectangle(L.grid, B(C(Theme::kStageBg)));
    curDc_->PushAxisAlignedClip(L.grid, D2D1_ANTIALIAS_MODE_ALIASED);
    hotClip_ = L.grid;
    hotClipOn_ = true;

    const int n = static_cast<int>(visibleIndices_.size());
    if (n == 0) {
        if (!scanner_.Running() && !subfolders_.empty()) {
            const int sn = static_cast<int>(subfolders_.size());
            const GridMetrics gm = ComputeGridMetrics(L);
            const int firstRow = std::max(0, static_cast<int>(std::floor((gridScroll_ - gm.padY) / (gm.cellH + gm.gap))));
            const int lastRow = std::min(gm.rows - 1,
                                         static_cast<int>(std::ceil((gridScroll_ + gm.viewH - gm.padY) / (gm.cellH + gm.gap))));

            // 可視サブフォルダのカバーサムネイル描画
            for (int r = firstRow; r <= lastRow; ++r) {
                const float cy = L.grid.top + gm.padY + r * (gm.cellH + gm.gap) - gridScroll_;
                for (int c = 0; c < gm.cols; ++c) {
                    const int si = r * gm.cols + c;
                    if (si >= sn) break;
                    const SubfolderCard& sf = subfolders_[si];

                    const float cx = L.grid.left + gm.padX + c * (gm.cellW + gm.gap);
                    const D2D1_RECT_F card = RectF(cx, cy, cx + gm.cellW, cy + gm.cellH);
                    const int hotId = H_SUBFOLDER_BASE + si;
                    const bool sel = (si == selectedSubfolderIdx_);
                    const float hv = Hov(hotId);

                    curDc_->FillRoundedRectangle(RoundedRect(card, 10.f, 10.f),
                                                 B(C(Theme::kCard, sel ? 1.f : (0.88f + 0.12f * hv))));

                    const D2D1_RECT_F imgBox = RectF(card.left + 6.f, card.top + 6.f, card.right - 6.f, card.bottom - 34.f);
                    curDc_->FillRoundedRectangle(RoundedRect(imgBox, 7.f, 7.f), B(C(0x0B0D13)));

                    bool drewCover = false;
                    if (!sf.coverPath.empty()) {
                        if (sf.coverIsSvg) {
                            if (ID2D1SvgDocument* svg = GetOrCreateThumbSvg(sf.coverKey, sf.coverPath)) {
                                const D2D1_SIZE_F vp = svg->GetViewportSize();
                                const float bw = imgBox.right - imgBox.left;
                                const float bh = imgBox.bottom - imgBox.top;
                                const float s = std::min(bw / std::max(1.f, vp.width), bh / std::max(1.f, vp.height));
                                const float dw = vp.width * s, dh = vp.height * s;
                                const float ox = imgBox.left + (bw - dw) * 0.5f;
                                const float oy = imgBox.top + (bh - dh) * 0.5f;
                                curDc_->PushAxisAlignedClip(imgBox, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                                D2D1_MATRIX_3X2_F oldM;
                                curDc_->GetTransform(&oldM);
                                curDc_->SetTransform(Matrix3x2F::Scale(s, s) * Matrix3x2F::Translation(ox, oy));
                                curDc_->DrawSvgDocument(svg);
                                curDc_->SetTransform(oldM);
                                curDc_->PopAxisAlignedClip();
                                drewCover = true;
                            }
                        } else {
                            DecodedBitmapPtr cached;
                            const bool ready = thumbEngine_.RequestOrGet(scanGen_, -1, sf.coverKey, sf.coverPath,
                                                                         r - firstRow, cached);
                            ID2D1Bitmap1* bmp = ready ? GetOrUploadGpuThumb(sf.coverKey, cached) : nullptr;
                            if (bmp) {
                                const D2D1_SIZE_U psz = bmp->GetPixelSize();
                                const float bw = imgBox.right - imgBox.left;
                                const float bh = imgBox.bottom - imgBox.top;
                                const float s = std::min(bw / std::max(1.f, static_cast<float>(psz.width)),
                                                         bh / std::max(1.f, static_cast<float>(psz.height)));
                                const float dw = psz.width * s, dh = psz.height * s;
                                const D2D1_RECT_F dest = RectF(imgBox.left + (bw - dw) * 0.5f,
                                                               imgBox.top + (bh - dh) * 0.5f,
                                                               imgBox.left + (bw + dw) * 0.5f,
                                                               imgBox.top + (bh + dh) * 0.5f);
                                curDc_->DrawBitmap(bmp, dest, 1.f, D2D1_INTERPOLATION_MODE_LINEAR);
                                drewCover = true;
                            }
                        }
                    }

                    if (!drewCover) {
                        // カバー画像がない（または読込中）場合は視認性の高いフォルダアイコンを表示
                        const float icx = (imgBox.left + imgBox.right) * 0.5f;
                        const float icy = (imgBox.top + imgBox.bottom) * 0.5f;
                        const D2D1_RECT_F glow = RectF(icx - 30.f, icy - 26.f, icx + 30.f, icy + 26.f);
                        curDc_->FillRoundedRectangle(RoundedRect(glow, 12.f, 12.f),
                                                     B(C(Theme::kAccent1, 0.14f + 0.08f * hv)));
                        Ico(IC_FOLDER, imgBox, fIconL_.Get(), C(sf.imageCount > 0 ? Theme::kAccent2 : Theme::kText2));
                    }

                    // 左上に小さなフォルダバッジ
                    {
                        const D2D1_RECT_F brc = RectF(imgBox.left + 5.f, imgBox.top + 5.f,
                                                      imgBox.left + (gm.cellW >= 120.f ? 62.f : 26.f), imgBox.top + 22.f);
                        curDc_->FillRoundedRectangle(RoundedRect(brc, 5.f, 5.f), B(C(0x0A0B10, 0.78f)));
                        Ico(IC_FOLDER, RectF(brc.left + 2.f, brc.top, brc.left + 20.f, brc.bottom),
                            fIconXS_.Get(), C(Theme::kAccent2));
                        if (gm.cellW >= 120.f) {
                            Txt(L"FOLDER", RectF(brc.left + 18.f, brc.top, brc.right - 3.f, brc.bottom),
                                fTiny_.Get(), C(Theme::kText2));
                        }
                    }

                    // フォルダ名＋件数サブテキスト
                    Txt(sf.name, RectF(card.left + 8.f, card.bottom - 31.f, card.right - 8.f, card.bottom - 14.f),
                        sel ? fSmallB_.Get() : fSmall_.Get(), C(sel ? Theme::kText : Theme::kText2));
                    std::wstring sub;
                    if (sf.imageCount < 0) {
                        sub = L"フォルダ";
                    } else if (sf.imageCount > 0 && sf.subDirCount > 0) {
                        sub = std::to_wstring(sf.imageCount) + L" 枚  ·  " + std::to_wstring(sf.subDirCount) + L" フォルダ";
                    } else if (sf.imageCount > 0) {
                        sub = std::to_wstring(sf.imageCount) + L" 枚";
                    } else if (sf.subDirCount > 0) {
                        sub = std::to_wstring(sf.subDirCount) + L" フォルダ";
                    } else {
                        sub = L"画像なし";
                    }
                    Txt(sub, RectF(card.left + 8.f, card.bottom - 15.f, card.right - 8.f, card.bottom - 2.f),
                        fTiny_.Get(), C(sf.imageCount > 0 ? Theme::kAccent2 : Theme::kText3));

                    if (sel) {
                        DrawAccentBorder(RoundedRect(Inflate(card, -0.75f), 10.f, 10.f), 2.f, 1.f);
                    } else {
                        curDc_->DrawRoundedRectangle(RoundedRect(Inflate(card, -0.5f), 10.f, 10.f),
                                                     B(C(0xFFFFFF, 0.06f + 0.14f * hv)), 1.f);
                    }
                    AddHot(card, hotId);
                }
            }

            if (gm.contentH > gm.viewH + 1.f) {
                const D2D1_RECT_F track = RectF(L.grid.right - 10.f, L.grid.top + 6.f, L.grid.right - 3.f, L.grid.bottom - 6.f);
                gridScrollTrackRc_ = track;
                const float trackH = track.bottom - track.top;
                const float thumbH = std::max(32.f, trackH * (gm.viewH / gm.contentH));
                const float ratio = gridScroll_ / std::max(1.f, gm.contentH - gm.viewH);
                const float ty = track.top + ratio * (trackH - thumbH);
                const float hv = Hov(H_GRID_SCROLLBAR);
                curDc_->FillRoundedRectangle(RoundedRect(RectF(track.left, ty, track.right, ty + thumbH), 3.5f, 3.5f),
                                             B(C(0xFFFFFF, 0.18f + 0.22f * hv)));
                AddHot(track, H_GRID_SCROLLBAR);
            }

            hotClipOn_ = false;
            curDc_->PopAxisAlignedClip();
            return;
        }

        const float cx = (L.grid.left + L.grid.right) * 0.5f;
        const float cy = (L.grid.top + L.grid.bottom) * 0.5f;
        if (scanner_.Running()) {
            DrawSpinner(cx, cy - 16.f, 14.f, C(Theme::kAccent2));
            Txt(L"画像をスキャンしています…", RectF(L.grid.left, cy + 12.f, L.grid.right, cy + 38.f),
                fBody_.Get(), C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            Ico(IC_IMAGE, RectF(cx - 32.f, cy - 72.f, cx + 32.f, cy - 22.f), fIconL_.Get(), C(Theme::kText3));
            std::wstring msg = excludedCount_ > 0
                                   ? L"フィルタ条件に一致する画像がありません（除外 " + std::to_wstring(excludedCount_) + L" 枚）"
                                   : L"このフォルダには対応画像がありません";
            Txt(msg, RectF(L.grid.left + 20.f, cy - 12.f, L.grid.right - 20.f, cy + 16.f),
                fBody_.Get(), C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
            Txt(L"PageUp / PageDown で前後のフォルダへ移動、またはフォルダ・画像をドラッグ＆ドロップできます",
                RectF(L.grid.left + 20.f, cy + 18.f, L.grid.right - 20.f, cy + 42.f),
                fSmall_.Get(), C(Theme::kText3), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        hotClipOn_ = false;
        curDc_->PopAxisAlignedClip();
        return;
    }

    const GridMetrics gm = ComputeGridMetrics(L);
    const int firstRow = std::max(0, static_cast<int>(std::floor((gridScroll_ - gm.padY) / (gm.cellH + gm.gap))));
    const int lastRow = std::min(gm.rows - 1,
                                 static_cast<int>(std::ceil((gridScroll_ + gm.viewH - gm.padY) / (gm.cellH + gm.gap))));

    // 可視範囲＋前後 2 行をプリフェッチ要求（非可視行は低優先度）
    const int reqStartRow = std::max(0, firstRow - 2);
    const int reqEndRow = std::min(gm.rows - 1, lastRow + 2);
    for (int r = reqStartRow; r <= reqEndRow; ++r) {
        if (r >= firstRow && r <= lastRow) continue; // 可視行は下の描画ループ内で優先度 0 要求
        for (int c = 0; c < gm.cols; ++c) {
            const int vi = r * gm.cols + c;
            if (vi >= n) break;
            const int ei = visibleIndices_[vi];
            const ImageEntry& e = allEntries_[ei];
            if (!e.isSvg) {
                DecodedBitmapPtr cached;
                thumbEngine_.RequestOrGet(scanGen_, ei, e.cacheKey, e.path, 20 + std::abs(r - firstRow), cached);
            }
        }
    }

    // 可視セル描画
    for (int r = firstRow; r <= lastRow; ++r) {
        const float cy = L.grid.top + gm.padY + r * (gm.cellH + gm.gap) - gridScroll_;
        for (int c = 0; c < gm.cols; ++c) {
            const int vi = r * gm.cols + c;
            if (vi >= n) break;
            const int ei = visibleIndices_[vi];
            const ImageEntry& e = allEntries_[ei];

            const float cx = L.grid.left + gm.padX + c * (gm.cellW + gm.gap);
            const D2D1_RECT_F card = RectF(cx, cy, cx + gm.cellW, cy + gm.cellH);
            const int hotId = H_GRID_BASE + vi;
            const bool sel = (vi == selectedVisIdx_);
            const float hv = Hov(hotId);

            // カード背景
            curDc_->FillRoundedRectangle(RoundedRect(card, 10.f, 10.f),
                                         B(C(Theme::kCard, sel ? 1.f : (0.88f + 0.12f * hv))));

            // 画像ボックス
            const D2D1_RECT_F imgBox = RectF(card.left + 6.f, card.top + 6.f, card.right - 6.f, card.bottom - 34.f);
            const D2D1_ROUNDED_RECT imgRR = RoundedRect(imgBox, 7.f, 7.f);
            curDc_->FillRoundedRectangle(imgRR, B(C(0x0B0D13)));

            if (e.isSvg) {
                if (ID2D1SvgDocument* svg = GetOrCreateThumbSvg(e.cacheKey, e.path)) {
                    const D2D1_SIZE_F vp = svg->GetViewportSize();
                    const float bw = imgBox.right - imgBox.left;
                    const float bh = imgBox.bottom - imgBox.top;
                    const float s = std::min(bw / std::max(1.f, vp.width), bh / std::max(1.f, vp.height));
                    const float dw = vp.width * s, dh = vp.height * s;
                    const float ox = imgBox.left + (bw - dw) * 0.5f;
                    const float oy = imgBox.top + (bh - dh) * 0.5f;
                    if (settings_.checkerboardBg) DrawCheckerboard(RectF(ox, oy, ox + dw, oy + dh), 6.f);
                    curDc_->PushAxisAlignedClip(imgBox, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    D2D1_MATRIX_3X2_F oldM;
                    curDc_->GetTransform(&oldM);
                    curDc_->SetTransform(Matrix3x2F::Scale(s, s) * Matrix3x2F::Translation(ox, oy));
                    curDc_->DrawSvgDocument(svg);
                    curDc_->SetTransform(oldM);
                    curDc_->PopAxisAlignedClip();
                } else {
                    Ico(IC_IMAGE, imgBox, fIcon_.Get(), C(Theme::kText3));
                }
            } else {
                DecodedBitmapPtr cached;
                const bool ready = thumbEngine_.RequestOrGet(scanGen_, ei, e.cacheKey, e.path, r - firstRow, cached);
                ID2D1Bitmap1* bmp = ready ? GetOrUploadGpuThumb(e.cacheKey, cached) : nullptr;
                if (bmp) {
                    const D2D1_SIZE_U psz = bmp->GetPixelSize();
                    const float bw = imgBox.right - imgBox.left;
                    const float bh = imgBox.bottom - imgBox.top;
                    const float s = std::min(bw / std::max(1.f, static_cast<float>(psz.width)),
                                             bh / std::max(1.f, static_cast<float>(psz.height)));
                    const float dw = psz.width * s, dh = psz.height * s;
                    const D2D1_RECT_F dest = RectF(imgBox.left + (bw - dw) * 0.5f,
                                                   imgBox.top + (bh - dh) * 0.5f,
                                                   imgBox.left + (bw + dw) * 0.5f,
                                                   imgBox.top + (bh + dh) * 0.5f);
                    if (settings_.checkerboardBg) DrawCheckerboard(dest, 6.f);
                    curDc_->DrawBitmap(bmp, dest, 1.f, D2D1_INTERPOLATION_MODE_LINEAR);
                } else {
                    DrawSpinner((imgBox.left + imgBox.right) * 0.5f, (imgBox.top + imgBox.bottom) * 0.5f, 8.f, C(Theme::kText3));
                }
            }

            // 拡張子ミニバッジ（WebP / AVIF / GIF / SVG 等がひと目で分かる）
            if (e.ext.size() > 1 && gm.cellW >= 120.f) {
                std::wstring badge = e.ext.substr(1);
                CharUpperBuffW(badge.data(), static_cast<DWORD>(badge.size()));
                const float bw = TextW(badge, fTiny_.Get()) + 10.f;
                const D2D1_RECT_F brc = RectF(imgBox.right - bw - 4.f, imgBox.top + 4.f, imgBox.right - 4.f, imgBox.top + 20.f);
                curDc_->FillRoundedRectangle(RoundedRect(brc, 5.f, 5.f), B(C(0x0A0B10, 0.72f)));
                Txt(badge, brc, fTiny_.Get(), C(e.isGif || e.isSvg ? Theme::kAccent2 : Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            // ファイル名 + 解像度
            Txt(e.name, RectF(card.left + 8.f, card.bottom - 31.f, card.right - 8.f, card.bottom - 14.f),
                sel ? fSmallB_.Get() : fSmall_.Get(), C(sel ? Theme::kText : Theme::kText2));
            std::wstring sub;
            if (e.dimsKnown) {
                sub = std::to_wstring(e.width) + L"×" + std::to_wstring(e.height) + L"  ·  " + FormatFileSize(e.fileSize);
            } else {
                sub = FormatFileSize(e.fileSize);
            }
            Txt(sub, RectF(card.left + 8.f, card.bottom - 15.f, card.right - 8.f, card.bottom - 2.f),
                fTiny_.Get(), C(Theme::kText3));

            // 選択・ホバー枠
            if (sel) {
                DrawAccentBorder(RoundedRect(Inflate(card, -0.75f), 10.f, 10.f), 2.f, 1.f);
            } else {
                curDc_->DrawRoundedRectangle(RoundedRect(Inflate(card, -0.5f), 10.f, 10.f),
                                             B(C(0xFFFFFF, 0.06f + 0.14f * hv)), 1.f);
            }
            AddHot(card, hotId);
        }
    }

    // グリッドスクロールバー
    if (gm.contentH > gm.viewH + 1.f) {
        const D2D1_RECT_F track = RectF(L.grid.right - 10.f, L.grid.top + 6.f, L.grid.right - 3.f, L.grid.bottom - 6.f);
        gridScrollTrackRc_ = track;
        const float trackH = track.bottom - track.top;
        const float thumbH = std::max(32.f, trackH * (gm.viewH / gm.contentH));
        const float ratio = gridScroll_ / std::max(1.f, gm.contentH - gm.viewH);
        const float ty = track.top + ratio * (trackH - thumbH);
        const float hv = Hov(H_GRID_SCROLLBAR);
        curDc_->FillRoundedRectangle(RoundedRect(RectF(track.left, ty, track.right, ty + thumbH), 3.5f, 3.5f),
                                     B(C(0xFFFFFF, 0.18f + 0.22f * hv)));
        AddHot(track, H_GRID_SCROLLBAR);
    }

    hotClipOn_ = false;
    curDc_->PopAxisAlignedClip();
}

void App::DrawStatusBar(const LayoutRects& L) {
    const D2D1_RECT_F sb = L.status;
    curDc_->FillRectangle(sb, B(C(Theme::kBar)));
    curDc_->DrawLine(Point2F(0, sb.top + 0.5f), Point2F(L.W, sb.top + 0.5f), B(C(0xFFFFFF, 0.07f)));

    std::wstring left;
    if (selectedVisIdx_ >= 0 && selectedVisIdx_ < static_cast<int>(visibleIndices_.size())) {
        const ImageEntry& e = allEntries_[visibleIndices_[selectedVisIdx_]];
        left = std::to_wstring(selectedVisIdx_ + 1) + L" / " + std::to_wstring(visibleIndices_.size()) +
               L"   ·   " + e.name;
        if (e.dimsKnown) left += L"   ·   " + std::to_wstring(e.width) + L"×" + std::to_wstring(e.height);
        left += L"   ·   " + FormatFileSize(e.fileSize);
    } else if (visibleIndices_.empty() && selectedSubfolderIdx_ >= 0 &&
               selectedSubfolderIdx_ < static_cast<int>(subfolders_.size())) {
        const SubfolderCard& sf = subfolders_[selectedSubfolderIdx_];
        left = std::to_wstring(selectedSubfolderIdx_ + 1) + L" / " + std::to_wstring(subfolders_.size()) +
               L"   ·   " + sf.name;
        if (sf.imageCount > 0) left += L"   ·   画像 " + std::to_wstring(sf.imageCount) + L" 枚";
        if (sf.subDirCount > 0) left += L"   ·   サブフォルダ " + std::to_wstring(sf.subDirCount) + L" 件";
        left += L"   ·   Enter/ダブルクリックで開く";
    } else {
        left = currentFolder_;
    }

    wchar_t rightBuf[160];
    swprintf_s(rightBuf, L"←→ めくり  ↑↓ ジャンプ(%d)  PgUp/Dn フォルダ   |   一時キャッシュ %.0fMB",
               settings_.jumpStep,
               (thumbCache_.MemoryBytes() + thumbCache_.DiskBytes()) / (1024.0 * 1024.0));
    const std::wstring right = rightBuf;
    const float rw = TextW(right, fTiny_.Get());

    Txt(left, RectF(12.f, sb.top, std::max(100.f, L.W - rw - 28.f), sb.bottom), fSmall_.Get(), C(Theme::kText2));
    Txt(right, RectF(L.W - rw - 14.f, sb.top, L.W - 12.f, sb.bottom), fTiny_.Get(), C(Theme::kText3), DWRITE_TEXT_ALIGNMENT_TRAILING);
}

// ---------------------------------------------------------------------------
// スライド／ビューアモード
// ---------------------------------------------------------------------------

void App::DrawViewer(const LayoutRects& L) {
    const D2D1_RECT_F st = L.stage;
    const float stW = std::max(1.f, st.right - st.left);
    const float stH = std::max(1.f, st.bottom - st.top);
    curDc_->FillRectangle(st, B(C(Theme::kStageBg)));
    curDc_->PushAxisAlignedClip(st, D2D1_ANTIALIAS_MODE_ALIASED);

    if (viewerVisIdx_ < 0 || viewerVisIdx_ >= static_cast<int>(visibleIndices_.size())) {
        if (scanner_.Running()) {
            DrawSpinner(st.left + stW * 0.5f, st.top + stH * 0.5f, 15.f, C(Theme::kAccent2));
        }
        curDc_->PopAxisAlignedClip();
        return;
    }
    const ImageEntry& e = allEntries_[visibleIndices_[viewerVisIdx_]];

    if (viewerImg_ && viewerImg_->failed) {
        const float cx = st.left + stW * 0.5f, cy = st.top + stH * 0.5f;
        Ico(IC_WARNING, RectF(cx - 28.f, cy - 64.f, cx + 28.f, cy - 16.f), fIconL_.Get(), C(Theme::kAmber));
        Txt(viewerImg_->error.empty() ? L"画像を読み込めませんでした" : viewerImg_->error,
            RectF(st.left + 24.f, cy - 8.f, st.right - 24.f, cy + 20.f), fBodyB_.Get(), C(Theme::kText), DWRITE_TEXT_ALIGNMENT_CENTER);
        Txt(e.name, RectF(st.left + 24.f, cy + 22.f, st.right - 24.f, cy + 44.f), fSmall_.Get(), C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
        curDc_->PopAxisAlignedClip();
        return;
    }

    // フル画像がまだデコード中の間は、サムネイルを即時プレースホルダ表示
    ID2D1Bitmap1* drawBmp = viewerBmp_.Get();
    ID2D1SvgDocument* drawSvg = viewerSvg_.Get();
    bool isPlaceholder = false;
    if (!drawBmp && !drawSvg) {
        if (auto thumb = thumbCache_.Get(e.cacheKey)) {
            drawBmp = GetOrUploadGpuThumb(e.cacheKey, thumb);
            isPlaceholder = (drawBmp != nullptr);
        }
    }

    if (!drawBmp && !drawSvg) {
        const float cx = st.left + stW * 0.5f, cy = st.top + stH * 0.5f;
        DrawSpinner(cx, cy, 15.f, C(Theme::kAccent2));
        if (now_ - viewerWaitSince_ > 1.2) {
            wchar_t stBuf[96];
            swprintf_s(stBuf, L"画像を読み込み中…（実行 %d / 待機 %d）",
                       preloadEngine_.ActiveDecodeCount(), preloadEngine_.QueuedCount());
            Txt(stBuf, RectF(st.left + 24.f, cy + 28.f, st.right - 24.f, cy + 52.f),
                fSmall_.Get(), C(Theme::kText3), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        curDc_->PopAxisAlignedClip();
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

    const bool rotSwap = (viewRotDeg_ == 90 || viewRotDeg_ == 270);
    const float effW = rotSwap ? srcH : srcW;
    const float effH = rotSwap ? srcW : srcH;
    const float fitScale = std::min(stW / effW, stH / effH);
    const float scale = fitScale * zoom_;

    const float cx = st.left + stW * 0.5f + panX_;
    const float cy = st.top + stH * 0.5f + panY_;

    D2D1_MATRIX_3X2_F xf =
        Matrix3x2F::Translation(-srcW * 0.5f, -srcH * 0.5f) *
        Matrix3x2F::Scale(viewFlipH_ ? -scale : scale, scale) *
        Matrix3x2F::Rotation(static_cast<float>(viewRotDeg_)) *
        Matrix3x2F::Translation(cx, cy);

    if (settings_.checkerboardBg) {
        const float halfW = effW * scale * 0.5f;
        const float halfH = effH * scale * 0.5f;
        DrawCheckerboard(RectF(cx - halfW, cy - halfH, cx + halfW, cy + halfH), 12.f);
    }

    curDc_->SetTransform(xf);
    if (drawSvg) {
        curDc_->DrawSvgDocument(drawSvg);
    } else {
        const auto interp = (!isPlaceholder && scale < 1.f)
                                ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
                                : D2D1_INTERPOLATION_MODE_LINEAR;
        curDc_->DrawBitmap(drawBmp, RectF(0, 0, srcW, srcH), 1.f, interp);
    }
    curDc_->SetTransform(Matrix3x2F::Identity());

    if (isPlaceholder) {
        DrawSpinner(st.right - 28.f, st.bottom - 68.f, 8.f, C(Theme::kAccent2, 0.8f));
    }
    curDc_->PopAxisAlignedClip();
}

void App::DrawViewerOsd(const LayoutRects& L) {
    if (osdAlpha_ <= 0.02f) return;
    const float a = osdAlpha_;
    const float stW = std::max(1.f, L.stage.right - L.stage.left);
    const float stH = std::max(1.f, L.stage.bottom - L.stage.top);

    // 上部左右のフローティングチップ
    float lx = 14.f;
    const float topY = 14.f;
    lx = DrawChip(lx, topY, IC_GRID, C(Theme::kAccent2), false, L"カタログ", L"Esc", H_V_BACK_CATALOG, false);
    lx = DrawChip(lx, topY, IC_SKIP_BACK, C(Theme::kText2), false, L"", L"", H_V_FOLDER_PREV, false);
    lx = DrawChip(lx, topY, IC_FOLDER, C(Theme::kText2), false, FileNamePart(currentFolder_), L"", H_NONE, false);
    lx = DrawChip(lx, topY, IC_SKIP_FWD, C(Theme::kText2), false, L"", L"", H_V_FOLDER_NEXT, false);

    float rx = stW - 14.f;
    rx = DrawChip(rx, topY, IC_CLOSE, C(Theme::kText2), false, L"", L"", H_V_CLOSE_VIEWER, true);
    rx = DrawChip(rx, topY, IC_SETTINGS, C(settingsOpen_ ? Theme::kAccent2 : Theme::kText2), false, L"", L"", H_SETTINGS, true);
    rx = DrawChip(rx, topY, IC_FULLSCREEN, C(fullscreen_ ? Theme::kAccent2 : Theme::kText2), false,
                  fullscreen_ ? L"解除" : L"全画面", L"", H_V_FULLSCREEN, true);
    rx = DrawChip(rx, topY, IC_INFO, C(exifOpen_ ? Theme::kAccent2 : Theme::kText2), false,
                  (stW >= 820.f) ? L"EXIF" : L"", L"", H_EXIF_TOGGLE, true);
    rx = DrawChip(rx, topY, IC_ROTATE, C(viewRotDeg_ ? Theme::kAccent2 : Theme::kText2), false,
                  viewRotDeg_ ? (std::to_wstring(viewRotDeg_) + L"°") : L"", L"", H_V_ROTATE, true);
    rx = DrawChip(rx, topY, IC_FLIP, C(viewFlipH_ ? Theme::kAccent2 : Theme::kText2), false, L"", L"", H_V_FLIP, true);
    if (customZoom_) {
        wchar_t zb[32];
        swprintf_s(zb, L"×%.1f", zoom_);
        rx = DrawChip(rx, topY, IC_FIT, C(Theme::kAccent2), false, zb, L"フィット", H_V_FIT, true);
    }

    // 左右エッジの控えめなナビゲーション矢印
    if (stW > 420.f) {
        auto edgeArrow = [&](const D2D1_RECT_F& rc, const wchar_t* glyph, int id) {
            const float hv = Hov(id);
            curDc_->FillRoundedRectangle(RoundedRect(rc, 20.f, 20.f), B(C(0x0A0C12, (0.45f + 0.35f * hv) * a)));
            Ico(glyph, rc, fIcon_.Get(), C(Theme::kText, (0.75f + 0.25f * hv) * a));
            if (a > 0.2f) AddHot(rc, id);
        };
        const float my = stH * 0.5f;
        edgeArrow(RectF(16.f, my - 26.f, 56.f, my + 26.f), IC_CHEV_LEFT, H_V_PREV);
        edgeArrow(RectF(stW - 56.f, my - 26.f, stW - 16.f, my + 26.f), IC_CHEV_RIGHT, H_V_NEXT);
    }

    // 下部フローティングコントロール＆情報バー
    if (viewerVisIdx_ >= 0 && viewerVisIdx_ < static_cast<int>(visibleIndices_.size())) {
        const ImageEntry& e = allEntries_[visibleIndices_[viewerVisIdx_]];
        const float barH = 44.f;
        const float barW = std::min(stW - 28.f, 920.f);
        const D2D1_RECT_F bar = RectF((stW - barW) * 0.5f, stH - barH - 14.f, (stW + barW) * 0.5f, stH - 14.f);
        curDc_->FillRoundedRectangle(RoundedRect(bar, 13.f, 13.f), B(C(0x0D0F16, 0.84f * a)));
        curDc_->DrawRoundedRectangle(RoundedRect(Inflate(bar, -0.5f), 13.f, 13.f), B(C(0xFFFFFF, 0.12f * a)), 1.f);

        // 左側：操作ボタン（-N / 前 / 再生 / 次 / +N）
        float bx = bar.left + 8.f;
        auto ctlBtn = [&](const std::wstring& txtLabel, const wchar_t* glyph, int id, float bw, bool accentBtn = false) {
            const D2D1_RECT_F rc = RectF(bx, bar.top + 6.f, bx + bw, bar.bottom - 6.f);
            const float hv = Hov(id);
            if (accentBtn) FillAccent(RoundedRect(rc, 8.f, 8.f), (0.86f + 0.14f * hv) * a);
            else if (hv > 0.f) curDc_->FillRoundedRectangle(RoundedRect(rc, 8.f, 8.f), B(C(0xFFFFFF, 0.12f * hv * a)));
            if (glyph) Ico(glyph, rc, fIconS_.Get(), C(accentBtn ? 0xFFFFFF : Theme::kText, a));
            else Txt(txtLabel, rc, fTiny_.Get(), C(Theme::kText2, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            if (a > 0.2f) AddHot(rc, id);
            bx += bw + 4.f;
        };

        const std::wstring jPrev = L"-" + std::to_wstring(settings_.jumpStep);
        const std::wstring jNext = L"+" + std::to_wstring(settings_.jumpStep);
        ctlBtn(jPrev, nullptr, H_V_JUMP_PREV, 34.f);
        ctlBtn(L"", IC_CHEV_LEFT, H_V_PREV, 32.f);
        ctlBtn(L"", slideshowPlaying_ ? IC_PAUSE : IC_PLAY, H_V_PLAY, 36.f, slideshowPlaying_);
        ctlBtn(L"", IC_CHEV_RIGHT, H_V_NEXT, 32.f);
        ctlBtn(jNext, nullptr, H_V_JUMP_NEXT, 34.f);

        // 中央：ファイル名
        std::wstring meta = std::to_wstring(viewerVisIdx_ + 1) + L" / " + std::to_wstring(visibleIndices_.size());
        if (e.dimsKnown) meta += L"  ·  " + std::to_wstring(e.width) + L"×" + std::to_wstring(e.height);
        meta += L"  ·  " + FormatFileSize(e.fileSize);
        const float mw = TextW(meta, fSmall_.Get());

        Txt(e.name, RectF(bx + 8.f, bar.top, std::max(bx + 40.f, bar.right - mw - 20.f), bar.bottom),
            fBodyB_.Get(), C(Theme::kText, a));
        Txt(meta, RectF(bar.right - mw - 14.f, bar.top, bar.right - 12.f, bar.bottom),
            fSmall_.Get(), C(Theme::kText2, a), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

// ---------------------------------------------------------------------------
// EXIF / 詳細情報パネル（カタログ・同一窓ビューア共通）
// ---------------------------------------------------------------------------

void App::DrawExifPanel(const LayoutRects& L) {
    if (!exifOpen_ || L.exif.right <= L.exif.left) {
        exifPanelRc_ = RectF(0, 0, 0, 0);
        return;
    }
    RefreshExifIfNeeded();

    const D2D1_RECT_F panel = L.exif;
    exifPanelRc_ = panel;

    curDc_->FillRectangle(panel, B(C(Theme::kPanel)));
    curDc_->DrawLine(Point2F(panel.left + 0.5f, panel.top), Point2F(panel.left + 0.5f, panel.bottom),
                     B(C(0xFFFFFF, 0.09f)));
    AddHot(panel, H_EXIF_PANEL);

    const float hdrH = 42.f;
    const D2D1_RECT_F hdr = RectF(panel.left, panel.top, panel.right, panel.top + hdrH);
    curDc_->DrawLine(Point2F(hdr.left + 12.f, hdr.bottom), Point2F(hdr.right - 12.f, hdr.bottom), B(C(0xFFFFFF, 0.08f)));
    Ico(IC_INFO, RectF(hdr.left + 10.f, hdr.top, hdr.left + 32.f, hdr.bottom), fIconS_.Get(), C(Theme::kAccent2));
    Txt(L"EXIF / 詳細情報", RectF(hdr.left + 34.f, hdr.top, hdr.right - 96.f, hdr.bottom), fBodyB_.Get(), C(Theme::kText));

    const D2D1_RECT_F copyRc = RectF(hdr.right - 88.f, hdr.top + 9.f, hdr.right - 40.f, hdr.bottom - 9.f);
    const float hvCopy = Hov(H_EXIF_COPY);
    curDc_->FillRoundedRectangle(RoundedRect(copyRc, 6.f, 6.f), B(C(0xFFFFFF, 0.08f + 0.10f * hvCopy)));
    Txt(L"コピー", copyRc, fTiny_.Get(), C(Theme::kAccent2), DWRITE_TEXT_ALIGNMENT_CENTER);
    AddHot(copyRc, H_EXIF_COPY);

    const D2D1_RECT_F clsRc = RectF(hdr.right - 34.f, hdr.top + 9.f, hdr.right - 10.f, hdr.bottom - 9.f);
    const float hvCls = Hov(H_EXIF_CLOSE);
    if (hvCls > 0.f) curDc_->FillRoundedRectangle(RoundedRect(clsRc, 6.f, 6.f), B(C(0xFFFFFF, 0.10f * hvCls)));
    Ico(IC_CLOSE, clsRc, fIconS_.Get(), C(Theme::kText2));
    AddHot(clsRc, H_EXIF_CLOSE);

    const D2D1_RECT_F body = RectF(panel.left + 12.f, hdr.bottom + 6.f, panel.right - 12.f, panel.bottom - 10.f);
    exifViewH_ = std::max(1.f, body.bottom - body.top);
    exifScroll_ = std::clamp(exifScroll_, 0.f, std::max(0.f, exifContentH_ - exifViewH_));

    curDc_->PushAxisAlignedClip(body, D2D1_ANTIALIAS_MODE_ALIASED);
    float y = body.top + 4.f - exifScroll_;
    const float lblW = 94.f;
    const float rowH = 22.f;

    auto drawSection = [&](const std::wstring& title, const std::vector<ExifRow>& rows) {
        Txt(title, RectF(body.left, y, body.right, y + 18.f), fSmallB_.Get(), C(Theme::kAccent2));
        y += 22.f;
        for (const auto& r : rows) {
            Txt(r.label, RectF(body.left, y, body.left + lblW, y + rowH), fSmall_.Get(), C(Theme::kText3));
            Txt(r.value, RectF(body.left + lblW + 4.f, y, body.right - 6.f, y + rowH), fSmallB_.Get(), C(Theme::kText));
            y += rowH;
        }
        y += 10.f;
    };

    if (exifInfo_.fileRows.empty()) {
        Txt(L"画像を選択すると EXIF / 詳細情報を表示します",
            RectF(body.left, y + 12.f, body.right, y + 36.f), fSmall_.Get(), C(Theme::kText3));
        y += 44.f;
    } else {
        drawSection(L"ファイル情報", exifInfo_.fileRows);
        if (!exifInfo_.cameraRows.empty()) {
            drawSection(L"撮影情報 (EXIF)", exifInfo_.cameraRows);
        } else {
            Txt(L"撮影情報 (EXIF)", RectF(body.left, y, body.right, y + 18.f), fSmallB_.Get(), C(Theme::kAccent2));
            y += 24.f;
            Txt(L"この画像には EXIF 撮影情報がありません", RectF(body.left, y, body.right, y + 22.f), fSmall_.Get(), C(Theme::kText3));
            y += 26.f;
        }
    }

    exifContentH_ = (y + exifScroll_) - body.top + 6.f;
    if (exifContentH_ > exifViewH_ + 1.f) {
        const float th = std::max(24.f, exifViewH_ * (exifViewH_ / exifContentH_));
        const float ratio = exifScroll_ / std::max(1.f, exifContentH_ - exifViewH_);
        const float ty = body.top + ratio * (exifViewH_ - th);
        curDc_->FillRoundedRectangle(RoundedRect(RectF(body.right - 4.f, ty, body.right, ty + th), 2.f, 2.f),
                                     B(C(0xFFFFFF, 0.24f)));
    }
    curDc_->PopAxisAlignedClip();
}

// ---------------------------------------------------------------------------
// スライドイン設定ドロワー
// ---------------------------------------------------------------------------

void App::DrawSettingsDrawer(const LayoutRects& L) {
    if (settingsT_ <= 0.001f) return;
    const float e = EaseOut(settingsT_);
    const float top = (mode_ == ViewMode::Catalog) ? L.title.bottom : 0.f;
    const D2D1_RECT_F area = RectF(0, top, L.W, L.H);

    curDc_->FillRectangle(area, B(C(0x000000, 0.52f * e)));
    AddHot(area, H_SCRIM);

    const float pw = std::min(380.f, L.W - 48.f);
    const float px = L.W - pw * e;
    const D2D1_RECT_F panel = RectF(px, area.top, px + pw, area.bottom);
    settingsPanelRc_ = panel;

    curDc_->FillRectangle(panel, B(C(Theme::kPanel)));
    curDc_->DrawLine(Point2F(px + 0.5f, panel.top), Point2F(px + 0.5f, panel.bottom), B(C(0xFFFFFF, 0.10f)));
    AddHot(panel, H_PANEL);

    curDc_->PushAxisAlignedClip(panel, D2D1_ANTIALIAS_MODE_ALIASED);
    hotClip_ = panel;
    hotClipOn_ = true;
    settingsViewH_ = panel.bottom - panel.top;
    settingsScroll_ = std::clamp(settingsScroll_, 0.f, std::max(0.f, settingsContentH_ - settingsViewH_));

    const float x0 = px + 20.f, x1 = px + pw - 20.f;
    float y = panel.top + 18.f - settingsScroll_;

    auto header = [&](const std::wstring& s) {
        Txt(s, RectF(x0, y, x1, y + 20.f), fSmallB_.Get(), C(Theme::kAccent2));
        y += 26.f;
    };

    auto toggle = [&](const std::wstring& label, const std::wstring& sub, bool on, int id) {
        const float rowH = sub.empty() ? 36.f : 50.f;
        const D2D1_RECT_F r = RectF(x0 - 8.f, y, x1 + 8.f, y + rowH);
        const float hv = Hov(id);
        if (hv > 0.f) curDc_->FillRoundedRectangle(RoundedRect(r, 8.f, 8.f), B(C(0xFFFFFF, 0.05f * hv)));
        if (sub.empty()) {
            Txt(label, RectF(r.left + 8.f, r.top, r.right - 58.f, r.bottom), fBody_.Get(), C(Theme::kText));
        } else {
            Txt(label, RectF(r.left + 8.f, r.top + 5.f, r.right - 58.f, r.top + 26.f), fBody_.Get(), C(Theme::kText));
            Txt(sub, RectF(r.left + 8.f, r.top + 26.f, r.right - 58.f, r.top + 45.f), fSmall_.Get(), C(Theme::kText3));
        }
        const float t = Tog(id, on);
        const float cy = (r.top + r.bottom) * 0.5f;
        const D2D1_RECT_F track = RectF(r.right - 48.f, cy - 11.f, r.right - 8.f, cy + 11.f);
        curDc_->FillRoundedRectangle(RoundedRect(track, 11.f, 11.f), B(C(0xFFFFFF, 0.14f)));
        if (t > 0.f) FillAccent(RoundedRect(track, 11.f, 11.f), t);
        curDc_->FillEllipse(Ellipse(Point2F(track.left + 11.f + 18.f * EaseOut(t), cy), 7.5f, 7.5f), B(C(0xFFFFFF)));
        AddHot(r, id);
        y += rowH + 2.f;
    };

    auto stepper = [&](const std::wstring& label, const std::wstring& val, int decId, int incId) {
        const float rowH = 36.f;
        Txt(label, RectF(x0, y, x1 - 128.f, y + rowH), fBody_.Get(), C(Theme::kText));
        const float cy = y + rowH * 0.5f;
        auto sbtn = [&](float bx, const wchar_t* ch, int id) {
            const D2D1_RECT_F rc = RectF(bx, cy - 13.f, bx + 28.f, cy + 13.f);
            const float hv = Hov(id);
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(0xFFFFFF, 0.08f + 0.08f * hv)));
            Txt(ch, rc, fBodyB_.Get(), C(Theme::kText), DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHot(rc, id);
        };
        sbtn(x1 - 124.f, L"−", decId);
        Txt(val, RectF(x1 - 92.f, y, x1 - 32.f, y + rowH), fSmallB_.Get(), C(Theme::kText), DWRITE_TEXT_ALIGNMENT_CENTER);
        sbtn(x1 - 28.f, L"+", incId);
        y += rowH + 4.f;
    };

    // タイトル
    Txt(L"設定", RectF(x0, y, x1, y + 26.f), fBig_.Get(), C(Theme::kText));
    y += 36.f;

    // --- 1. 小さい画像の除外フィルタ ---
    header(L"小さい画像の除外フィルタ (ViX 継承)");
    toggle(L"小さい画像を除外する", L"ピクセルサイズ・ファイルサイズ未満を非表示", settings_.filterEnabled, H_S_FILTER_TOG);
    stepper(L"最小幅 (px)", settings_.minWidth > 0 ? std::to_wstring(settings_.minWidth) + L" px" : L"指定なし", H_S_MINW_DEC, H_S_MINW_INC);
    stepper(L"最小高さ (px)", settings_.minHeight > 0 ? std::to_wstring(settings_.minHeight) + L" px" : L"指定なし", H_S_MINH_DEC, H_S_MINH_INC);
    stepper(L"最小ファイルサイズ", settings_.minFileKB > 0 ? std::to_wstring(settings_.minFileKB) + L" KB" : L"指定なし", H_S_MINKB_DEC, H_S_MINKB_INC);
    y += 12.f;

    // --- 2. キー操作・ナビゲーション ---
    header(L"キー操作・ナビゲーション");
    {
        // ジャンプ件数 (-5 / -1 / 値 / +1 / +5)
        const float rowH = 36.f;
        const float cy = y + rowH * 0.5f;
        Txt(L"上下キーのジャンプ件数", RectF(x0, y, x1 - 172.f, y + rowH), fBody_.Get(), C(Theme::kText));
        auto jbtn = [&](float bx, float bw, const wchar_t* lbl, int id) {
            const D2D1_RECT_F rc = RectF(bx, cy - 13.f, bx + bw, cy + 13.f);
            const float hv = Hov(id);
            curDc_->FillRoundedRectangle(RoundedRect(rc, 7.f, 7.f), B(C(0xFFFFFF, 0.08f + 0.08f * hv)));
            Txt(lbl, rc, fTiny_.Get(), C(Theme::kText), DWRITE_TEXT_ALIGNMENT_CENTER);
            AddHot(rc, id);
        };
        jbtn(x1 - 170.f, 28.f, L"-5", H_S_JUMP_DEC5);
        jbtn(x1 - 138.f, 26.f, L"-1", H_S_JUMP_DEC1);
        Txt(std::to_wstring(settings_.jumpStep) + L" 件", RectF(x1 - 108.f, y, x1 - 60.f, y + rowH),
            fSmallB_.Get(), C(Theme::kAccent2), DWRITE_TEXT_ALIGNMENT_CENTER);
        jbtn(x1 - 58.f, 26.f, L"+1", H_S_JUMP_INC1);
        jbtn(x1 - 28.f, 28.f, L"+5", H_S_JUMP_INC5);
        y += rowH + 6.f;
    }
    {
        Txt(L"カタログでの ↑↓ キー", RectF(x0, y, x1 - 166.f, y + 32.f), fBody_.Get(), C(Theme::kText));
        DrawSegmented(RectF(x1 - 164.f, y + 1.f, x1, y + 31.f),
                      {{L"行移動", H_S_CAT_UD_ROW}, {L"±Nジャンプ", H_S_CAT_UD_JUMP}},
                      settings_.catalogUpDownJump ? H_S_CAT_UD_JUMP : H_S_CAT_UD_ROW);
        y += 40.f;
    }
    toggle(L"空フォルダをスキップ", L"PageUp/PageDown で画像のないフォルダを飛ばす", settings_.skipEmptyFolders, H_S_SKIP_EMPTY);
    toggle(L"サブフォルダも含める", L"選択フォルダ配下のサブフォルダ画像も一括表示", settings_.includeSubfolders, H_S_SUBFOLDERS);
    toggle(L"ホイールで画像めくり", L"ビューア表示時にホイール単体で前後の画像へ", settings_.wheelNavInViewer, H_S_WHEEL_NAV);
    y += 12.f;

    // --- 3. スライドショー・表示 ---
    header(L"スライドショー・表示");
    toggle(L"ビューアを別ウィンドウで開く", L"複数スライドショー対応・独立窓で開く (ViX 風)", settings_.viewerSeparateWindow, H_S_SEPARATE_WIN);
    {
        wchar_t ib[32];
        swprintf_s(ib, L"%.1f 秒", settings_.slideshowIntervalSec);
        stepper(L"スライドショー間隔", ib, H_S_SLIDE_DEC, H_S_SLIDE_INC);
    }
    toggle(L"ループ再生", L"末尾から先頭へ折り返す", settings_.slideshowLoop, H_S_SLIDE_LOOP);
    toggle(L"シャッフル再生", L"スライドショー再生時にランダム順で表示", settings_.slideshowShuffle, H_S_SLIDE_SHUFFLE);
    toggle(L"透過画像の市松模様背景", L"PNG / WebP / SVG の透明部分を分かりやすく表示", settings_.checkerboardBg, H_S_CHECKER);
    toggle(L"ゴミ箱削除時に確認する", L"Del キー押下時に確認ダイアログを出す", settings_.confirmDelete, H_S_CONFIRM_DEL);
    y += 12.f;

    // --- 4. 一時キャッシュ（恒久保存なし） ---
    header(L"サムネイル一時キャッシュ（恒久保存なし）");
    toggle(L"一時ファイル退避を許可", L"終了時に %TEMP% の一時ファイルを完全削除します", settings_.tempDiskCache, H_S_TEMP_DISK);
    {
        Txt(L"メモリ上限", RectF(x0, y, x1 - 196.f, y + 32.f), fBody_.Get(), C(Theme::kText));
        int selMem = H_S_MEM_256;
        if (settings_.memCacheMB <= 128) selMem = H_S_MEM_128;
        else if (settings_.memCacheMB >= 1024) selMem = H_S_MEM_1024;
        else if (settings_.memCacheMB >= 512) selMem = H_S_MEM_512;
        DrawSegmented(RectF(x1 - 194.f, y + 1.f, x1, y + 31.f),
                      {{L"128M", H_S_MEM_128}, {L"256M", H_S_MEM_256}, {L"512M", H_S_MEM_512}, {L"1G", H_S_MEM_1024}},
                      selMem);
        y += 40.f;
    }
    {
        wchar_t cb[128];
        swprintf_s(cb, L"使用中: RAM %.1f MB  /  一時ファイル %.1f MB",
                   thumbCache_.MemoryBytes() / (1024.0 * 1024.0),
                   thumbCache_.DiskBytes() / (1024.0 * 1024.0));
        Txt(cb, RectF(x0, y, x1, y + 20.f), fSmall_.Get(), C(Theme::kText3));
        y += 26.f;

        const D2D1_RECT_F clrRc = RectF(x0, y, x1, y + 34.f);
        const float hv = Hov(H_S_CLEAR_CACHE);
        curDc_->FillRoundedRectangle(RoundedRect(clrRc, 8.f, 8.f), B(C(0xFFFFFF, 0.07f + 0.07f * hv)));
        curDc_->DrawRoundedRectangle(RoundedRect(Inflate(clrRc, -0.5f), 8.f, 8.f), B(C(0xFFFFFF, 0.12f)), 1.f);
        Txt(L"一時キャッシュをクリア", clrRc, fSmallB_.Get(), C(Theme::kText), DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHot(clrRc, H_S_CLEAR_CACHE);
        y += 48.f;
    }

    // --- 5. Windows 標準アプリ連携（エクスプローラーのサムネイル維持） ---
    header(L"Windows 標準アプリ連携");
    {
        Txt(L"標準アプリ設定時もサムネイルを維持して既定アプリへ登録します",
            RectF(x0, y, x1, y + 20.f), fSmall_.Get(), C(Theme::kText3));
        y += 26.f;

        const float gap = 8.f;
        const float unregW = 88.f;
        const D2D1_RECT_F regRc = RectF(x0, y, x1 - unregW - gap, y + 34.f);
        const float hvReg = Hov(H_S_REG_ASSOC);
        FillAccent(RoundedRect(regRc, 8.f, 8.f), 0.84f + 0.16f * hvReg);
        Txt(L"標準アプリ登録（既定アプリを開く）", regRc, fSmallB_.Get(), C(0xFFFFFF), DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHot(regRc, H_S_REG_ASSOC);

        const D2D1_RECT_F unRc = RectF(x1 - unregW, y, x1, y + 34.f);
        const float hvUn = Hov(H_S_UNREG_ASSOC);
        curDc_->FillRoundedRectangle(RoundedRect(unRc, 8.f, 8.f), B(C(0xFFFFFF, 0.07f + 0.07f * hvUn)));
        curDc_->DrawRoundedRectangle(RoundedRect(Inflate(unRc, -0.5f), 8.f, 8.f), B(C(0xFFFFFF, 0.12f)), 1.f);
        Txt(L"登録解除", unRc, fSmallB_.Get(), C(Theme::kText2), DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHot(unRc, H_S_UNREG_ASSOC);
        y += 46.f;
    }

    settingsContentH_ = (y + settingsScroll_) - panel.top + 16.f;

    // 設定ドロワー用スクロールインジケータ
    if (settingsContentH_ > settingsViewH_ + 1.f) {
        const float trackTop = panel.top + 8.f;
        const float trackH = std::max(1.f, settingsViewH_ - 16.f);
        const float thumbH = std::max(28.f, trackH * (settingsViewH_ / settingsContentH_));
        const float ratio = settingsScroll_ / std::max(1.f, settingsContentH_ - settingsViewH_);
        const float ty = trackTop + ratio * (trackH - thumbH);
        curDc_->FillRoundedRectangle(RoundedRect(RectF(panel.right - 7.f, ty, panel.right - 3.f, ty + thumbH), 2.f, 2.f),
                                     B(C(0xFFFFFF, 0.22f)));
    }

    hotClipOn_ = false;
    curDc_->PopAxisAlignedClip();
}

// ---------------------------------------------------------------------------
// トースト通知
// ---------------------------------------------------------------------------

void App::DrawToast(const LayoutRects& L) {
    const float age = static_cast<float>(now_ - toastAt_);
    const float dur = 2.6f;
    if (age < 0.f || age > dur || toastMsg_.empty()) return;

    const float a = std::min(Clamp01(age / 0.16f), Clamp01((dur - age) / 0.30f));
    const float rise = (1.f - EaseOut(age / 0.22f)) * 8.f;
    const float tw = std::min(TextW(toastMsg_, fBody_.Get()), L.W - 120.f);
    const float w = tw + 56.f, h = 38.f;
    const float cx = L.W * 0.5f;
    const float y = L.H - 74.f - h + rise;
    const D2D1_RECT_F rc = RectF(cx - w * 0.5f, y, cx + w * 0.5f, y + h);
    const uint32_t col = (toastKind_ == 1) ? Theme::kGreen : (toastKind_ == 2 ? Theme::kAmber : Theme::kAccent2);

    curDc_->FillRoundedRectangle(RoundedRect(rc, 11.f, 11.f), B(C(0x1B1E2A, 0.96f * a)));
    curDc_->DrawRoundedRectangle(RoundedRect(Inflate(rc, -0.5f), 11.f, 11.f), B(C(col, 0.55f * a)), 1.f);
    Ico(toastKind_ == 1 ? IC_CHECK : (toastKind_ == 2 ? IC_WARNING : IC_INFO),
        RectF(rc.left + 10.f, rc.top, rc.left + 38.f, rc.bottom), fIconS_.Get(), C(col, a));
    Txt(toastMsg_, RectF(rc.left + 40.f, rc.top, rc.right - 12.f, rc.bottom), fBody_.Get(), C(Theme::kText, a));
}
